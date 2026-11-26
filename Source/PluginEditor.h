#pragma once
#include "PluginProcessor.h"

// Perillas con arco de color (el color es el del elemento seleccionado)
class KnobLookAndFeel : public juce::LookAndFeel_V4
{
public:
    void drawRotarySlider (juce::Graphics&, int x, int y, int width, int height, float sliderPos,
                           float startAngle, float endAngle, juce::Slider&) override;
};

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
    class Panels;     // paneles, pads, ondas, perillas (rotulos) y mapa MIDI (cacheado)
    class Playhead;   // cursor de la preescucha del mapa MIDI

    void timerCallback() override;
    void syncKnobs();
    void onKnob (int index);
    void restartPreviewIfPlaying();

    DrumClonerProcessor& proc;
    KnobLookAndFeel knobLnf;   // declarado antes que las perillas: se destruye despues
    std::unique_ptr<Backdrop> backdrop;
    std::unique_ptr<Panels> panels;
    std::unique_ptr<Playhead> playhead;

    juce::TextButton browse { "Browse" }, reclone { "Re-clone" },
                     pencil { "Edit" }, play { "Play" }, halve { "/2" }, dbl { "x2" },
                     prevPat { "<" }, nextPat { ">" }, leftArrow { "<" }, rightArrow { ">" }, exportMidi { "Export MIDI" },
                     midBtn { "M" }, sideBtn { "S" }, exportWav { "Export WAV" }, exportAll { "Export all" };
    std::array<juce::Slider, 8> knobs;
    juce::Slider sens, outSlider;
    juce::ToggleButton quant { "Quantize 1/16" };
    std::unique_ptr<juce::FileChooser> chooser;

    int lastVersion = -1;
    bool lastPlaying = false;
};
