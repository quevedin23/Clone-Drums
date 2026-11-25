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
    juce::File exportOneShot (int type);   // escribe un .wav temporal para arrastrarlo al DAW
    juce::File exportMidi();               // escribe un .mid temporal para arrastrarlo al arrangement

    juce::MidiKeyboardState keyState;      // los pads de la UI disparan notas por aqui
    juce::File currentFile;
    std::atomic<float>  sensitivity { 0.5f };
    std::atomic<bool>   quantize { false }, busy { false };
    std::atomic<double> bpm { 120.0 };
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
    void startVoice (int note, float velocity);
    void renderVoices (juce::AudioBuffer<float>&, int start, int end);

    juce::AudioFormatManager formats;
    juce::SpinLock kitLock;
    std::shared_ptr<const dc::Kit> kit;       // protegido por kitLock
    int kitVersion = 0;                       // protegido por kitLock
    std::shared_ptr<const dc::Kit> audioKit;  // solo hilo de audio
    int audioKitVersion = 0;
    std::array<Voice, 32> voices;
    double hostSampleRate = 44100.0;
    std::atomic<int> generation { 0 };

    juce::ThreadPool pool { 1 };              // ultimo miembro: se destruye primero
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DrumClonerProcessor)
};
