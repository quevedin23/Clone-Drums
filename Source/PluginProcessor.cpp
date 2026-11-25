#include "PluginProcessor.h"
#include "PluginEditor.h"

DrumClonerProcessor::DrumClonerProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true))
{
    formats.registerBasicFormats();
}

void DrumClonerProcessor::prepareToPlay (double sampleRate, int)
{
    hostSampleRate = sampleRate;
    for (auto& v : voices) v.active = false;
}

bool DrumClonerProcessor::isBusesLayoutSupported (const BusesLayout& l) const
{
    return l.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

//==============================================================================
std::shared_ptr<const dc::Kit> DrumClonerProcessor::getKit()
{
    const juce::SpinLock::ScopedLockType l (kitLock);
    return kit;
}

void DrumClonerProcessor::loadFile (const juce::File& f)
{
    currentFile = f;
    const int gen = ++generation;
    const float sens = sensitivity.load();
    busy = true;
    ++uiVersion;

    pool.addJob ([this, f, gen, sens]
    {
        auto k = dc::analyse (f, formats, sens, [this, gen] { return gen != generation.load(); });
        if (gen != generation.load()) return;   // llego una peticion mas nueva
        if (k != nullptr)
        {
            { const juce::SpinLock::ScopedLockType l (kitLock); kit = k; ++kitVersion; }
            bpm = k->bpm;
        }
        busy = false;
        ++uiVersion;
    });
}

//==============================================================================
void DrumClonerProcessor::startVoice (int note, float velocity)
{
    int type = -1;
    for (int t = 0; t < dc::NumTypes; ++t) if (dc::drumNote (t) == note) type = t;
    if (type < 0 || ! audioKit->shots[(size_t) type].valid) return;

    if (type == dc::Hat)   // el hat cerrado corta al abierto
        for (auto& v : voices) if (v.active && v.type == dc::OpenHat) v.active = false;

    for (auto& v : voices)
        if (! v.active)
        {
            v.active = true; v.type = type; v.pos = 0.0;
            v.step = audioKit->sampleRate / hostSampleRate;
            v.gain = 0.3f + 0.7f * velocity;
            return;
        }
}

void DrumClonerProcessor::renderVoices (juce::AudioBuffer<float>& out, int start, int end)
{
    if (end <= start) return;
    auto* L = out.getWritePointer (0);
    auto* R = out.getWritePointer (1);

    for (auto& v : voices)
    {
        if (! v.active) continue;
        const auto& src = audioKit->shots[(size_t) v.type].audio;
        const int n = src.getNumSamples();
        const float* a = src.getReadPointer (0);
        const float* b = src.getReadPointer (1);

        for (int i = start; i < end; ++i)
        {
            const int idx = (int) v.pos;
            if (idx + 1 >= n) { v.active = false; break; }
            const float fr = (float) (v.pos - idx);
            L[i] += v.gain * (a[idx] + fr * (a[idx + 1] - a[idx]));
            R[i] += v.gain * (b[idx] + fr * (b[idx + 1] - b[idx]));
            v.pos += v.step;
        }
    }
}

void DrumClonerProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    buffer.clear();
    const int numSamples = buffer.getNumSamples();
    keyState.processNextMidiBuffer (midi, 0, numSamples, true);

    {
        const juce::SpinLock::ScopedTryLockType l (kitLock);
        if (l.isLocked() && audioKitVersion != kitVersion)
        {
            audioKit = kit;
            audioKitVersion = kitVersion;
            for (auto& v : voices) v.active = false;
        }
    }
    if (audioKit == nullptr) return;

    int pos = 0;
    for (const auto meta : midi)
    {
        renderVoices (buffer, pos, meta.samplePosition);
        pos = meta.samplePosition;
        const auto m = meta.getMessage();
        if (m.isNoteOn()) startVoice (m.getNoteNumber(), m.getFloatVelocity());
    }
    renderVoices (buffer, pos, numSamples);
}

//==============================================================================
static juce::File tempDir()
{
    auto d = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("DrumCloner");
    d.createDirectory();
    return d;
}

juce::File DrumClonerProcessor::exportOneShot (int type)
{
    auto k = getKit();
    if (k == nullptr || ! k->shots[(size_t) type].valid) return {};
    const auto& shot = k->shots[(size_t) type];

    auto f = tempDir().getChildFile (juce::String (dc::drumName (type)).removeCharacters (" ")
                                     + "_" + k->name.upToLastOccurrenceOf (".", false, false) + ".wav");
    f.deleteFile();

    std::unique_ptr<juce::FileOutputStream> stream (f.createOutputStream());
    if (stream == nullptr) return {};

    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> writer (wav.createWriterFor (stream.get(), k->sampleRate, 2, 24, {}, 0));
    if (writer == nullptr) return {};
    stream.release();   // el writer ya es dueño del stream
    writer->writeFromAudioSampleBuffer (shot.audio, 0, shot.audio.getNumSamples());
    writer.reset();     // cierra y vuelca el archivo
    return f;
}

juce::File DrumClonerProcessor::exportMidi()
{
    auto k = getKit();
    if (k == nullptr || k->hits.empty()) return {};

    constexpr int ppq = 960;
    const double tempo = bpm.load();
    const bool q = quantize.load();

    juce::MidiMessageSequence seq;
    auto tm = juce::MidiMessage::tempoMetaEvent ((int) (60000000.0 / tempo));
    tm.setTimeStamp (0);
    seq.addEvent (tm);
    auto ts = juce::MidiMessage::timeSignatureMetaEvent (4, 4);
    ts.setTimeStamp (0);
    seq.addEvent (ts);

    for (const auto& h : k->hits)
    {
        double beats = h.time * tempo / 60.0;
        if (q) beats = std::round (beats * 4.0) / 4.0;     // rejilla 1/16
        const double tick = beats * ppq;
        const auto vel = (juce::uint8) juce::jlimit (30, 127, (int) (50 + 77 * h.strength));

        auto on = juce::MidiMessage::noteOn (1, dc::drumNote (h.type), vel);
        on.setTimeStamp (tick);
        seq.addEvent (on);
        auto off = juce::MidiMessage::noteOff (1, dc::drumNote (h.type));
        off.setTimeStamp (tick + ppq / 4);
        seq.addEvent (off);
    }
    seq.updateMatchedPairs();

    juce::MidiFile mf;
    mf.setTicksPerQuarterNote (ppq);
    mf.addTrack (seq);

    auto f = tempDir().getChildFile ("DrumMap_" + k->name.upToLastOccurrenceOf (".", false, false) + ".mid");
    f.deleteFile();
    juce::FileOutputStream out (f);
    if (out.failedToOpen()) return {};
    mf.writeTo (out);
    return f;
}

//==============================================================================
void DrumClonerProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    juce::XmlElement xml ("DrumCloner");
    xml.setAttribute ("file", currentFile.getFullPathName());
    xml.setAttribute ("sens", (double) sensitivity.load());
    copyXmlToBinary (xml, dest);
}

void DrumClonerProcessor::setStateInformation (const void* data, int size)
{
    if (auto xml = getXmlFromBinary (data, size))
    {
        sensitivity = (float) xml->getDoubleAttribute ("sens", 0.5);
        juce::File f (xml->getStringAttribute ("file"));
        if (f.existsAsFile()) loadFile (f);
    }
}

juce::AudioProcessorEditor* DrumClonerProcessor::createEditor() { return new DrumClonerEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new DrumClonerProcessor(); }
