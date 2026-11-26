#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include "DrumAnalyzer.h"

class DrumClonerProcessor : public juce::AudioProcessor
{
public:
    DrumClonerProcessor();
    ~DrumClonerProcessor() override = default;

    // --- API usada por el editor
    void loadFile (const juce::File& f);
    std::shared_ptr<const dc::Kit> getKit();

    // Exportacion: sin carpeta -> archivo temporal (para arrastrar al DAW); con carpeta -> guarda ahi.
    juce::File exportOneShot (int type, const juce::File& dir = {});
    juce::File exportMidi (const juce::File& dir = {});
    int exportAllOneShots (const juce::File& dir);

    // Preescucha del patron MIDI con los propios sonidos clonados
    void startPreview();
    void stopPreview() { seqPlaying = false; }
    bool isPreviewing() const { return seqPlaying.load(); }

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

    void startVoice (int note, float velocity);
    void renderVoices (juce::AudioBuffer<float>&, int start, int end);
    std::vector<SeqEvent> buildSequence (const dc::Kit&, double& loopSec) const;

    juce::AudioFormatManager formats;
    juce::SpinLock kitLock;
    std::shared_ptr<const dc::Kit> kit;       // protegido por kitLock
    int kitVersion = 0;                       // protegido por kitLock
    std::shared_ptr<const dc::Kit> audioKit;  // solo hilo de audio
    int audioKitVersion = 0;
    std::array<Voice, 32> voices;
    double hostSampleRate = 44100.0;
    std::atomic<int> generation { 0 };

    // secuenciador de preescucha
    juce::SpinLock seqLock;
    std::vector<SeqEvent> pendingSeq, seqEvents;   // pending: protegido por seqLock
    double pendingLoop = 1.0, seqLoop = 1.0, seqTime = 0.0;
    size_t seqIdx = 0;
    std::atomic<bool> seqPending { false }, seqPlaying { false };

    juce::ThreadPool pool { 1 };              // ultimo miembro: se destruye primero
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DrumClonerProcessor)
};
