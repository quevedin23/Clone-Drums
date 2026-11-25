#pragma once
#include "PluginProcessor.h"

class DrumClonerEditor : public juce::AudioProcessorEditor,
                         public juce::FileDragAndDropTarget,
                         private juce::Timer
{
public:
    explicit DrumClonerEditor (DrumClonerProcessor&);
    ~DrumClonerEditor() override;

    void paint (juce::Graphics&) override {}
    void resized() override;

    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void filesDropped (const juce::StringArray& files, int, int) override;

private:
    class Backdrop;   // fondo negro con los discos de cristal animados
    class Panels;     // paneles, pads, ondas y mapa MIDI (se dibuja una vez y se cachea)
    class Playhead;   // cursor de la preescucha del mapa MIDI

    void timerCallback() override;

    DrumClonerProcessor& proc;
    std::unique_ptr<Backdrop> backdrop;
    std::unique_ptr<Panels> panels;
    std::unique_ptr<Playhead> playhead;

    juce::TextButton browse { "Browse" }, reclone { "Re-clone" }, halve { "BPM /2" }, dbl { "BPM x2" },
                     play { "Play" }, exportMidi { "Export MIDI" }, exportWav { "Export WAV" }, exportAll { "Export all" };
    juce::Slider sens;
    juce::ToggleButton quant { "Quantize 1/16" };
    std::unique_ptr<juce::FileChooser> chooser;

    int lastVersion = -1;
    bool lastPlaying = false;
};
