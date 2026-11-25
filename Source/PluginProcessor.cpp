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
    seqPlaying = false;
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
std::vector<DrumClonerProcessor::SeqEvent> DrumClonerProcessor::buildSequence (const dc::Kit& k, double& loopSec) const
{
    const double tempo = bpm.load();
    const bool q = quantize.load();
    std::vector<SeqEvent> ev;
    for (const auto& h : k.hits)
    {
        double sec = h.time;
        if (q) sec = std::round (h.time * tempo / 60.0 * 4.0) / 4.0 * 60.0 / tempo;   // rejilla 1/16
        ev.push_back ({ sec, dc::drumNote (h.type), 0.35f + 0.65f * h.strength });
    }
    std::sort (ev.begin(), ev.end(), [] (const SeqEvent& a, const SeqEvent& b) { return a.sec < b.sec; });
    loopSec = std::max (0.5, k.lengthSec);
    return ev;
}

void DrumClonerProcessor::startPreview()
{
    auto k = getKit();
    if (k == nullptr || k->hits.empty()) return;
    double loop = 1.0;
    auto ev = buildSequence (*k, loop);
    {
        const juce::SpinLock::ScopedLockType l (seqLock);
        pendingSeq = std::move (ev);
        pendingLoop = loop;
        seqPending = true;
    }
    seqPlaying = true;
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
    {
        const juce::SpinLock::ScopedTryLockType l (seqLock);
        if (l.isLocked() && seqPending.load())
        {
            seqEvents.swap (pendingSeq);
            seqLoop = pendingLoop;
            seqTime = 0.0;
            seqIdx = 0;
            seqPending = false;
        }
    }
    if (audioKit == nullptr) return;

    // preescucha del patron MIDI: genera las notas dentro del bloque
    if (seqPlaying.load() && ! seqEvents.empty())
    {
        const double dt = 1.0 / hostSampleRate;
        for (int i = 0; i < numSamples; ++i)
        {
            while (seqIdx < seqEvents.size() && seqEvents[seqIdx].sec <= seqTime)
            {
                midi.addEvent (juce::MidiMessage::noteOn (1, seqEvents[seqIdx].note, seqEvents[seqIdx].vel), i);
                ++seqIdx;
            }
            seqTime += dt;
            if (seqTime >= seqLoop) { seqTime -= seqLoop; seqIdx = 0; }
        }
        seqTimeUi = seqTime;
    }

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
    auto d = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("CloneDrums");
    d.createDirectory();
    return d;
}

juce::File DrumClonerProcessor::exportOneShot (int type, const juce::File& dir)
{
    auto k = getKit();
    if (k == nullptr || ! k->shots[(size_t) type].valid) return {};
    const auto& shot = k->shots[(size_t) type];

    auto folder = dir.isDirectory() ? dir : tempDir();
    auto f = folder.getChildFile (juce::String (dc::drumName (type)).removeCharacters (" ")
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

int DrumClonerProcessor::exportAllOneShots (const juce::File& dir)
{
    int n = 0;
    for (int t = 0; t < dc::NumTypes; ++t)
        if (exportOneShot (t, dir).existsAsFile()) ++n;
    return n;
}

juce::File DrumClonerProcessor::exportMidi (const juce::File& dir)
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

    auto folder = dir.isDirectory() ? dir : tempDir();
    auto f = folder.getChildFile ("DrumMap_" + k->name.upToLastOccurrenceOf (".", false, false) + ".mid");
    f.deleteFile();
    juce::FileOutputStream out (f);
    if (out.failedToOpen()) return {};
    mf.writeTo (out);
    return f;
}

//==============================================================================
void DrumClonerProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    juce::XmlElement xml ("CloneDrums");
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
