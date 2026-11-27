#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include "DrumAnalyzer.h"

class DrumClonerProcessor : public juce::AudioProcessor
{
public:
    using BufPtr = std::shared_ptr<const juce::AudioBuffer<float>>;

    // Perillas de cada elemento (se aplican al one-shot: lo que oyes es lo que exportas)
    struct PadParams
    {
        std::atomic<float> clean { 1.0f }, gain { 0.0f }, pan { 0.0f }, tune { 0.0f },
                           attack { 0.0f }, fade { 0.0f }, hp { 20.0f }, lp { 20000.0f };
        std::atomic<int> mode { 0 };   // 0 estereo, 1 solo Mid, 2 solo Side
    };

    DrumClonerProcessor();
    ~DrumClonerProcessor() override = default;

    // --- API usada por el editor
    void loadFile (const juce::File& f);
    std::shared_ptr<const dc::Kit> getKit();
    BufPtr getRendered (int type);          // one-shot ya procesado con las perillas
    void renderPad (int type);
    void renderAll();
    void resetParams();
    void resetPresets();
    void clear();                                   // vuelve al estado original (como antes de cargar un track)
    void setAudition (int type, int presetIdx);     // preescucha de un sonido del banco de 40
    void applyAudition (int type);                  // confirma el sonido elegido
    void clearPreset (int type);                    // vuelve al one-shot extraido del track
    int getAudition (int type) const { return auditionIdx[(size_t) type].load(); }
    int getApplied (int type) const  { return appliedIdx[(size_t) type].load(); }

    // patron MIDI editable (empieza como copia de los golpes detectados)
    std::vector<dc::Hit> getPattern();
    void addHit (int type, double sec, float vel);
    bool removeHitNear (int type, double sec, double tol);

    // Exportacion: sin carpeta -> archivo temporal (para arrastrar al DAW); con carpeta -> guarda ahi.
    juce::File exportOneShot (int type, const juce::File& dir = {});
    juce::File exportMidi (const juce::File& dir = {});
    int exportAllOneShots (const juce::File& dir);

    // Preescucha del patron MIDI desde un punto elegido (segundos)
    void startPreview (double fromSec = 0.0);
    void stopPreview() { seqPlaying = false; }
    bool isPreviewing() const { return seqPlaying.load(); }

    std::array<PadParams, dc::NumTypes> pads;
    std::atomic<float>  outGain { 1.0f };  // volumen general (OUT)
    juce::MidiKeyboardState keyState;      // los pads de la UI disparan notas por aqui
    juce::File currentFile;
    std::atomic<float>  sensitivity { 0.5f };
    std::atomic<bool>   quantize { false }, busy { false };
    std::atomic<double> bpm { 120.0 };
    std::atomic<double> seqTimeUi { 0.0 }; // posicion de la preescucha (segundos), para el cursor
    std::atomic<int>    uiVersion { 0 };

    // --- AudioProcessor
    const juce::String getName() const override { return "Clone Drums"; }
    void prepareToPlay (double sampleRate, int) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.5; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

private:
    struct Voice { bool active = false; int type = 0; double pos = 0, step = 1; float gain = 1; };
    struct SeqEvent { double sec = 0; int note = 36; float vel = 1; };

    std::atomic<float>& param (int pad, int index);
    void startVoice (int note, float velocity);
    void renderVoices (juce::AudioBuffer<float>&, int start, int end);
    std::vector<SeqEvent> buildSequence (const dc::Kit&, double& loopSec);
    size_t firstEventFrom (double sec) const;

    juce::AudioFormatManager formats;
    juce::SpinLock kitLock;
    std::shared_ptr<const dc::Kit> kit;       // protegido por kitLock
    int kitVersion = 0;                       // protegido por kitLock
    std::shared_ptr<const dc::Kit> audioKit;  // solo hilo de audio
    int audioKitVersion = 0;

    juce::SpinLock renderLock;
    std::array<BufPtr, dc::NumTypes> rendered, audioRendered;   // rendered: renderLock | audioRendered: hilo de audio
    int renderVersion = 0, audioRenderVersion = 0;

    juce::SpinLock patternLock;
    std::vector<dc::Hit> pattern;             // protegido por patternLock
    std::array<std::atomic<int>, dc::NumTypes> auditionIdx, appliedIdx;   // sonido del banco elegido por pad (-1 = original)

    std::array<Voice, 32> voices;
    double hostSampleRate = 44100.0;
    std::atomic<int> generation { 0 };

    // secuenciador de preescucha
    juce::SpinLock seqLock;
    std::vector<SeqEvent> pendingSeq, seqEvents;   // pending: protegido por seqLock
    double pendingLoop = 1.0, pendingStart = 0.0, seqLoop = 1.0, seqLoopStart = 0.0, seqTime = 0.0;
    size_t seqIdx = 0;
    std::atomic<bool> seqPending { false }, seqPlaying { false };

    juce::ThreadPool pool { 1 };              // ultimo miembro: se destruye primero
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DrumClonerProcessor)
};
