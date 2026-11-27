#include "PluginProcessor.h"
#include "PluginEditor.h"

namespace
{
const char* kParamNames[] = { "clean", "gain", "pan", "tune", "attack", "fade", "hp", "lp" };

juce::File tempDir()
{
    auto d = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("CloneDrums");
    d.createDirectory();
    return d;
}
}

DrumClonerProcessor::DrumClonerProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true))
{
    formats.registerBasicFormats();
    resetPresets();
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

DrumClonerProcessor::BufPtr DrumClonerProcessor::getRendered (int type)
{
    const juce::SpinLock::ScopedLockType l (renderLock);
    return rendered[(size_t) type];
}

std::vector<dc::Hit> DrumClonerProcessor::getPattern()
{
    const juce::SpinLock::ScopedLockType l (patternLock);
    return pattern;
}

void DrumClonerProcessor::addHit (int type, double sec, float vel)
{
    {
        const juce::SpinLock::ScopedLockType l (patternLock);
        pattern.push_back ({ std::max (0.0, sec), type, vel });
        std::sort (pattern.begin(), pattern.end(), [] (const dc::Hit& a, const dc::Hit& b) { return a.time < b.time; });
    }
    ++uiVersion;
}

bool DrumClonerProcessor::removeHitNear (int type, double sec, double tol)
{
    bool removed = false;
    {
        const juce::SpinLock::ScopedLockType l (patternLock);
        int best = -1;
        double bestD = tol;
        for (int i = 0; i < (int) pattern.size(); ++i)
        {
            const double d = std::abs (pattern[(size_t) i].time - sec);
            if (pattern[(size_t) i].type == type && d <= bestD) { bestD = d; best = i; }
        }
        if (best >= 0) { pattern.erase (pattern.begin() + best); removed = true; }
    }
    if (removed) ++uiVersion;
    return removed;
}

std::atomic<float>& DrumClonerProcessor::param (int pad, int index)
{
    auto& p = pads[(size_t) pad];
    switch (index)
    {
        case 0: return p.clean;
        case 1: return p.gain;
        case 2: return p.pan;
        case 3: return p.tune;
        case 4: return p.attack;
        case 5: return p.fade;
        case 6: return p.hp;
        default: return p.lp;
    }
}

void DrumClonerProcessor::resetParams()
{
    for (auto& p : pads)
    {
        p.clean = 1.0f; p.gain = 0.0f; p.pan = 0.0f; p.tune = 0.0f;
        p.attack = 0.0f; p.fade = 0.0f; p.hp = 20.0f; p.lp = 20000.0f; p.mode = 0;
    }
}

//==============================================================================
// Aplica las perillas al one-shot limpio y publica el resultado (para tocar, mostrar y exportar)
void DrumClonerProcessor::renderPad (int type)
{
    BufPtr result;
    auto k = getKit();
    const int pi = auditionIdx[(size_t) type].load() >= 0 ? auditionIdx[(size_t) type].load() : appliedIdx[(size_t) type].load();
    const bool usePreset = k != nullptr && pi >= 0 && pi < (int) k->presets.size();
    if (k != nullptr && (usePreset || k->shots[(size_t) type].valid))
    {
        const auto& shot = k->shots[(size_t) type];
        const juce::AudioBuffer<float>& cleanSrc = usePreset ? k->presets[(size_t) pi].audio : shot.audio;
        const juce::AudioBuffer<float>& rawSrc = usePreset ? k->presets[(size_t) pi].audio : shot.raw;
        const auto& p = pads[(size_t) type];
        const double sr = k->sampleRate;
        const int n0 = cleanSrc.getNumSamples();
        juce::AudioBuffer<float> b (2, n0);

        // CLEAN: mezcla entre la aparicion original (0) y el resultado limpio (1)
        const float c = p.clean.load();
        const bool hasRaw = rawSrc.getNumSamples() == n0;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < n0; ++i)
                b.setSample (ch, i, hasRaw ? rawSrc.getSample (ch, i) * (1.0f - c) + cleanSrc.getSample (ch, i) * c
                                           : cleanSrc.getSample (ch, i));

        // MID / SIDE por separado
        const int mode = p.mode.load();
        if (mode != 0)
            for (int i = 0; i < n0; ++i)
            {
                const float l = b.getSample (0, i), r = b.getSample (1, i);
                const float v = mode == 1 ? 0.5f * (l + r) : 0.5f * (l - r);
                b.setSample (0, i, v);
                b.setSample (1, i, v);
            }

        // TUNE (semitonos, remuestreo lineal)
        const float semis = p.tune.load();
        if (std::abs (semis) > 0.01f)
        {
            const double ratio = std::pow (2.0, (double) semis / 12.0);
            const int nn = std::max (64, (int) ((double) n0 / ratio));
            juce::AudioBuffer<float> t (2, nn);
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < nn; ++i)
                {
                    const double pos = (double) i * ratio;
                    const int i0 = std::min (n0 - 1, (int) pos), i1 = std::min (n0 - 1, i0 + 1);
                    const float fr = (float) (pos - (double) i0);
                    t.setSample (ch, i, b.getSample (ch, i0) * (1.0f - fr) + b.getSample (ch, i1) * fr);
                }
            b = std::move (t);
        }
        const int n = b.getNumSamples();

        // ATTACK (entrada suave) y FADE (cola mas corta)
        const int fi = (int) ((double) p.attack.load() * 0.001 * sr);
        for (int i = 0; i < std::min (fi, n); ++i) b.applyGain (i, 1, (float) i / (float) fi);
        const int fs = (int) ((1.0f - p.fade.load()) * (float) n);
        for (int i = fs; i < n; ++i) b.applyGain (i, 1, 1.0f - (float) (i - fs) / (float) std::max (1, n - fs));
        for (int i = 0; i < std::min (64, n); ++i) b.applyGain (n - 1 - i, 1, (float) i / 64.0f);   // sin clic al final

        // HP / LP (12 dB x 2 = 24 dB/oct)
        auto filt = [&] (bool hp, double fc)
        {
            for (int ch = 0; ch < 2; ++ch)
                for (int pass = 0; pass < 2; ++pass)
                {
                    juce::IIRFilter f;
                    f.setCoefficients (hp ? juce::IIRCoefficients::makeHighPass (sr, fc) : juce::IIRCoefficients::makeLowPass (sr, fc));
                    f.processSamples (b.getWritePointer (ch), n);
                }
        };
        if (p.hp.load() > 25.0f)    filt (true, (double) p.hp.load());
        if (p.lp.load() < 19500.0f) filt (false, (double) p.lp.load());

        // GAIN y PAN (ley de potencia constante)
        const float g = juce::Decibels::decibelsToGain (p.gain.load());
        const float ang = (p.pan.load() + 1.0f) * juce::MathConstants<float>::pi * 0.25f;
        b.applyGain (0, 0, n, g * 1.41421356f * std::cos (ang));
        b.applyGain (1, 0, n, g * 1.41421356f * std::sin (ang));

        result = std::make_shared<juce::AudioBuffer<float>> (std::move (b));
    }
    {
        const juce::SpinLock::ScopedLockType l (renderLock);
        rendered[(size_t) type] = result;
        ++renderVersion;
    }
    ++uiVersion;
}

void DrumClonerProcessor::renderAll()
{
    for (int t = 0; t < dc::NumTypes; ++t) renderPad (t);
}

//==============================================================================
void DrumClonerProcessor::loadFile (const juce::File& f)
{
    currentFile = f;
    seqPlaying = false;
    resetParams();
    resetPresets();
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
            { const juce::SpinLock::ScopedLockType l (patternLock); pattern = k->hits; }
            bpm = k->bpm;
            renderAll();
        }
        busy = false;
        ++uiVersion;
    });
}

//==============================================================================
std::vector<DrumClonerProcessor::SeqEvent> DrumClonerProcessor::buildSequence (const dc::Kit& k, double& loopSec)
{
    const double tempo = bpm.load();
    const bool q = quantize.load();
    std::vector<SeqEvent> ev;
    for (const auto& h : getPattern())
    {
        double sec = h.time;
        if (q) { const double g = dc::config().quantGrid; sec = std::round (h.time * tempo / 60.0 / g) * g * 60.0 / tempo; }   // rejilla (Config.h)
        ev.push_back ({ sec, dc::drumNote (h.type), 0.35f + 0.65f * h.strength });
    }
    std::sort (ev.begin(), ev.end(), [] (const SeqEvent& a, const SeqEvent& b) { return a.sec < b.sec; });
    loopSec = std::max (0.5, k.lengthSec);
    return ev;
}

size_t DrumClonerProcessor::firstEventFrom (double sec) const
{
    return (size_t) (std::lower_bound (seqEvents.begin(), seqEvents.end(), sec,
                                       [] (const SeqEvent& e, double v) { return e.sec < v; }) - seqEvents.begin());
}

void DrumClonerProcessor::startPreview (double fromSec)
{
    auto k = getKit();
    if (k == nullptr) return;
    double loop = 1.0;
    auto ev = buildSequence (*k, loop);
    if (ev.empty()) return;
    {
        const juce::SpinLock::ScopedLockType l (seqLock);
        pendingSeq = std::move (ev);
        pendingLoop = loop;
        pendingStart = juce::jlimit (0.0, std::max (0.0, loop - 0.05), fromSec);
        seqPending = true;
    }
    seqPlaying = true;
}

//==============================================================================
void DrumClonerProcessor::startVoice (int note, float velocity)
{
    int type = -1;
    for (int t = 0; t < dc::NumTypes; ++t) if (dc::drumNote (t) == note) type = t;
    if (type < 0 || audioRendered[(size_t) type] == nullptr) return;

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
        if (audioRendered[(size_t) v.type] == nullptr) { v.active = false; continue; }
        const auto& src = *audioRendered[(size_t) v.type];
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
        const juce::SpinLock::ScopedTryLockType l (renderLock);
        if (l.isLocked() && audioRenderVersion != renderVersion)
        {
            audioRendered = rendered;
            audioRenderVersion = renderVersion;
            for (auto& v : voices) v.active = false;
        }
    }
    {
        const juce::SpinLock::ScopedTryLockType l (seqLock);
        if (l.isLocked() && seqPending.load())
        {
            seqEvents.swap (pendingSeq);
            seqLoop = pendingLoop;
            seqLoopStart = pendingStart;
            seqTime = pendingStart;
            seqIdx = firstEventFrom (seqTime);
            seqPending = false;
        }
    }
    if (audioKit == nullptr) return;

    // preescucha del patron MIDI desde el punto elegido (en bucle hasta el final)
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
            if (seqTime >= seqLoop) { seqTime = seqLoopStart; seqIdx = firstEventFrom (seqTime); }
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
    buffer.applyGain (outGain.load());   // OUT: volumen general
}

//==============================================================================
juce::File DrumClonerProcessor::exportOneShot (int type, const juce::File& dir)
{
    auto k = getKit();
    auto buf = getRendered (type);
    if (k == nullptr || buf == nullptr) return {};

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
    writer->writeFromAudioSampleBuffer (*buf, 0, buf->getNumSamples());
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
    auto pat = getPattern();
    if (k == nullptr || pat.empty()) return {};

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

    for (const auto& h : pat)
    {
        double beats = h.time * tempo / 60.0;
        if (q) beats = std::round (beats / dc::config().quantGrid) * dc::config().quantGrid;   // rejilla (Config.h)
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
    xml.setAttribute ("out", (double) outGain.load());
    for (int t = 0; t < dc::NumTypes; ++t)
    {
        for (int j = 0; j < 8; ++j)
            xml.setAttribute (juce::String ("p") + juce::String (t) + "_" + kParamNames[j], (double) param (t, j).load());
        xml.setAttribute (juce::String ("m") + juce::String (t), pads[(size_t) t].mode.load());
    }
    copyXmlToBinary (xml, dest);
}

void DrumClonerProcessor::setStateInformation (const void* data, int size)
{
    if (auto xml = getXmlFromBinary (data, size))
    {
        sensitivity = (float) xml->getDoubleAttribute ("sens", 0.5);
        outGain = (float) xml->getDoubleAttribute ("out", 1.0);
        juce::File f (xml->getStringAttribute ("file"));
        if (f.existsAsFile()) loadFile (f);   // loadFile reinicia las perillas: se restauran justo despues

        for (int t = 0; t < dc::NumTypes; ++t)
        {
            for (int j = 0; j < 8; ++j)
            {
                auto& a = param (t, j);
                a = (float) xml->getDoubleAttribute (juce::String ("p") + juce::String (t) + "_" + kParamNames[j], (double) a.load());
            }
            pads[(size_t) t].mode = xml->getIntAttribute (juce::String ("m") + juce::String (t), 0);
        }
    }
}

void DrumClonerProcessor::resetPresets()
{
    for (auto& a : auditionIdx) a = -1;
    for (auto& a : appliedIdx) a = -1;
}

void DrumClonerProcessor::setAudition (int type, int presetIdx)
{
    auditionIdx[(size_t) type] = presetIdx;
    renderPad (type);
}

void DrumClonerProcessor::applyAudition (int type)
{
    if (auditionIdx[(size_t) type].load() >= 0) appliedIdx[(size_t) type] = auditionIdx[(size_t) type].load();
    auditionIdx[(size_t) type] = -1;
    renderPad (type);
}

void DrumClonerProcessor::clearPreset (int type)
{
    auditionIdx[(size_t) type] = -1;
    appliedIdx[(size_t) type] = -1;
    renderPad (type);
}

// Restablece el plugin a su estado original (como antes de cargar un track)
void DrumClonerProcessor::clear()
{
    ++generation;                 // cancela cualquier analisis en curso
    seqPlaying = false;
    busy = false;
    { const juce::SpinLock::ScopedLockType l (kitLock); kit = nullptr; ++kitVersion; }
    { const juce::SpinLock::ScopedLockType l (patternLock); pattern.clear(); }
    { const juce::SpinLock::ScopedLockType l (renderLock); for (auto& r : rendered) r = nullptr; ++renderVersion; }
    resetParams();
    resetPresets();
    currentFile = juce::File();
    bpm = 120.0;
    ++uiVersion;
}

juce::AudioProcessorEditor* DrumClonerProcessor::createEditor() { return new DrumClonerEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new DrumClonerProcessor(); }
