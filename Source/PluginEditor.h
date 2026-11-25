#pragma once
#include "PluginProcessor.h"

class DrumClonerEditor : public juce::AudioProcessorEditor,
                         public juce::FileDragAndDropTarget,
                         private juce::Timer
{
public:
    explicit DrumClonerEditor (DrumClonerProcessor&);
    ~DrumClonerEditor() override { stopTimer(); }

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void filesDropped (const juce::StringArray& files, int, int) override;

private:
    void timerCallback() override;
    static void drawBuffer (juce::Graphics&, const juce::AudioBuffer<float>&, juce::Rectangle<int>, juce::Colour);

    DrumClonerProcessor& proc;
    juce::TextButton browse { "Browse" }, reclone { "Re-clone" }, halve { "BPM /2" }, dbl { "BPM x2" };
    juce::Slider sens;
    juce::ToggleButton quant { "Quantize 1/16" };
    std::unique_ptr<juce::FileChooser> chooser;

    juce::Rectangle<int> srcR, legendR, detailR, midiR;
    std::array<juce::Rectangle<int>, dc::NumTypes> padR;

    int selected = 0, previewNote = -1, lastVersion = -1, dragType = 0;
    enum class DragKind { none, shot, midi } dragKind = DragKind::none;
    bool dragStarted = false;
};
