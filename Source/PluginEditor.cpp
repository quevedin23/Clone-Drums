#include "PluginEditor.h"

using juce::Rectangle;

DrumClonerEditor::DrumClonerEditor (DrumClonerProcessor& p)
    : AudioProcessorEditor (&p), proc (p)
{
    setSize (1000, 700);

    for (auto* c : std::initializer_list<juce::Component*> { &browse, &reclone, &halve, &dbl, &sens, &quant })
        addAndMakeVisible (*c);

    browse.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser> ("Elige un track", juce::File(), "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg;*.m4a");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [this] (const juce::FileChooser& fc)
                              {
                                  auto f = fc.getResult();
                                  if (f.existsAsFile()) proc.loadFile (f);
                              });
    };
    reclone.onClick = [this] { if (proc.currentFile.existsAsFile()) proc.loadFile (proc.currentFile); };
    halve.onClick   = [this] { proc.bpm = proc.bpm.load() * 0.5; repaint(); };
    dbl.onClick     = [this] { proc.bpm = proc.bpm.load() * 2.0; repaint(); };

    sens.setSliderStyle (juce::Slider::LinearHorizontal);
    sens.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    sens.setRange (0.0, 1.0, 0.01);
    sens.setValue (proc.sensitivity.load(), juce::dontSendNotification);
    sens.onValueChange = [this] { proc.sensitivity = (float) sens.getValue(); };

    quant.setToggleState (proc.quantize.load(), juce::dontSendNotification);
    quant.onClick = [this] { proc.quantize = quant.getToggleState(); };

    startTimerHz (10);
}

void DrumClonerEditor::resized()
{
    browse.setBounds (240, 20, 80, 32);
    reclone.setBounds (328, 20, 80, 32);
    sens.setBounds (520, 20, 130, 32);
    halve.setBounds (665, 20, 70, 32);
    dbl.setBounds (740, 20, 70, 32);
    quant.setBounds (825, 20, 155, 32);

    srcR    = { 20, 72, 960, 170 };
    legendR = { 20, 248, 960, 20 };
    for (int t = 0; t < dc::NumTypes; ++t)
        padR[(size_t) t] = { 20 + (t % 3) * 160, 280 + (t / 3) * 130, 150, 120 };
    detailR = { 510, 280, 470, 250 };
    midiR   = { 20, 550, 960, 130 };
}

//==============================================================================
bool DrumClonerEditor::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (auto& f : files)
        if (juce::File (f).hasFileExtension ("wav;aif;aiff;flac;mp3;ogg;m4a")) return true;
    return false;
}

void DrumClonerEditor::filesDropped (const juce::StringArray& files, int, int)
{
    if (files.size() > 0) proc.loadFile (juce::File (files[0]));
}

void DrumClonerEditor::timerCallback()
{
    const int v = proc.uiVersion.load();
    if (v == lastVersion) return;
    lastVersion = v;
    if (auto k = proc.getKit())
        if (! k->shots[(size_t) selected].valid)
            for (int t = 0; t < dc::NumTypes; ++t)
                if (k->shots[(size_t) t].valid) { selected = t; break; }
    repaint();
}

//==============================================================================
void DrumClonerEditor::drawBuffer (juce::Graphics& g, const juce::AudioBuffer<float>& b, Rectangle<int> r, juce::Colour c)
{
    const int n = b.getNumSamples();
    if (n == 0 || r.getWidth() <= 0) return;
    const float* d = b.getReadPointer (0);
    const float cy = (float) r.getCentreY(), h = r.getHeight() * 0.5f;
    g.setColour (c);
    for (int x = 0; x < r.getWidth(); ++x)
    {
        const int s0 = (int) ((juce::int64) x * n / r.getWidth());
        const int s1 = std::max (s0 + 1, (int) ((juce::int64) (x + 1) * n / r.getWidth()));
        float mn = 0, mx = 0;
        for (int i = s0; i < s1 && i < n; ++i) { mn = std::min (mn, d[i]); mx = std::max (mx, d[i]); }
        g.drawVerticalLine (r.getX() + x, cy - mx * h, cy - mn * h + 1.0f);
    }
}

void DrumClonerEditor::paint (juce::Graphics& g)
{
    const auto panel = juce::Colour (0xff1c1f26);
    g.fillAll (juce::Colour (0xff14161b));

    // cabecera
    g.setColour (juce::Colours::white);
    g.setFont (juce::Font (juce::FontOptions (22.0f, juce::Font::bold)));
    g.drawText ("CLONE DRUMS", 20, 20, 210, 32, juce::Justification::centredLeft);
    g.setFont (11.0f);
    g.setColour (juce::Colours::grey);
    g.drawText ("SENSITIVITY", 430, 20, 90, 32, juce::Justification::centredRight);

    auto kit = proc.getKit();
    const bool busy = proc.busy.load();

    // ---- panel de la fuente
    g.setColour (panel);
    g.fillRoundedRectangle (srcR.toFloat(), 8.0f);

    if (kit == nullptr || busy)
    {
        g.setColour (juce::Colours::lightgrey);
        g.setFont (16.0f);
        g.drawText (busy ? "Analizando..." : "Arrastra aqui un loop, un sample o una cancion completa",
                    srcR, juce::Justification::centred);
    }
    else
    {
        const auto inner = srcR.reduced (10, 20);
        auto drawCols = [&] (int px0, int px1, juce::Colour c)
        {
            const float cy = (float) inner.getCentreY(), h = inner.getHeight() * 0.5f;
            g.setColour (c);
            for (int px = std::max (0, px0); px < std::min (inner.getWidth(), px1); ++px)
            {
                const int col = juce::jlimit (0, 1599, px * 1600 / inner.getWidth());
                g.drawVerticalLine (inner.getX() + px, cy - kit->thumb[(size_t) col * 2 + 1] * h,
                                    cy - kit->thumb[(size_t) col * 2] * h + 1.0f);
            }
        };
        drawCols (0, inner.getWidth(), juce::Colour (0xff4a4f5c));

        for (size_t i = 0; i < kit->hits.size(); ++i)
        {
            const auto& h = kit->hits[i];
            const double end = std::min (i + 1 < kit->hits.size() ? kit->hits[i + 1].time : kit->lengthSec, h.time + 0.12);
            const int x0 = (int) (h.time / kit->lengthSec * inner.getWidth());
            const int x1 = (int) (end / kit->lengthSec * inner.getWidth());
            drawCols (x0, std::max (x1, x0 + 2), dc::drumColour (h.type));
            g.setColour (dc::drumColour (h.type));
            g.fillRect (inner.getX() + x0, srcR.getY() + 6, 2, 8);
        }

        g.setColour (juce::Colours::lightgrey);
        g.setFont (11.0f);
        g.drawText (kit->name + "   " + juce::String (kit->lengthSec, 1) + " s   " + juce::String ((int) kit->hits.size()) + " hits",
                    srcR.reduced (12, 3), juce::Justification::bottomLeft);
    }

    // ---- leyenda
    {
        int x = legendR.getX();
        g.setFont (11.0f);
        for (int t = 0; t < dc::NumTypes; ++t)
        {
            g.setColour (dc::drumColour (t));
            g.fillEllipse ((float) x, (float) legendR.getY() + 6.0f, 8.0f, 8.0f);
            g.setColour (juce::Colours::lightgrey);
            const auto txt = juce::String (dc::drumName (t)).toUpperCase() + "  " + juce::String (kit ? kit->count (t) : 0);
            g.drawText (txt, x + 14, legendR.getY(), 110, 20, juce::Justification::centredLeft);
            x += 120;
        }
    }

    // ---- pads
    for (int t = 0; t < dc::NumTypes; ++t)
    {
        const auto r = padR[(size_t) t];
        const bool valid = kit && kit->shots[(size_t) t].valid;
        g.setColour (valid ? dc::drumColour (t).withAlpha (0.18f) : panel);
        g.fillRoundedRectangle (r.toFloat(), 8.0f);
        if (valid) drawBuffer (g, kit->shots[(size_t) t].audio, r.reduced (8, 30), dc::drumColour (t));
        else { g.setColour (juce::Colours::darkgrey); g.setFont (24.0f); g.drawText ("+", r, juce::Justification::centred); }

        g.setColour (t == selected ? dc::drumColour (t) : juce::Colour (0xff2c303a));
        g.drawRoundedRectangle (r.toFloat().reduced (0.5f), 8.0f, t == selected ? 2.0f : 1.0f);
        g.setColour (juce::Colours::white);
        g.setFont (12.0f);
        g.drawText (juce::String (dc::drumName (t)).toUpperCase(), r.reduced (10, 6), juce::Justification::topLeft);
        g.setColour (juce::Colours::grey);
        g.drawText (dc::noteName (t), r.reduced (10, 6), juce::Justification::topRight);
    }

    // ---- detalle del one-shot seleccionado
    g.setColour (panel);
    g.fillRoundedRectangle (detailR.toFloat(), 8.0f);
    g.setColour (dc::drumColour (selected));
    g.fillEllipse ((float) detailR.getX() + 16.0f, (float) detailR.getY() + 18.0f, 10.0f, 10.0f);
    g.setColour (juce::Colours::white);
    g.setFont (juce::Font (juce::FontOptions (18.0f, juce::Font::bold)));
    g.drawText (dc::drumName (selected), detailR.getX() + 34, detailR.getY() + 10, 200, 26, juce::Justification::centredLeft);

    if (kit && kit->shots[(size_t) selected].valid)
    {
        const auto& s = kit->shots[(size_t) selected].audio;
        drawBuffer (g, s, Rectangle<int> (detailR.getX() + 16, detailR.getY() + 50, detailR.getWidth() - 32, 140),
                    dc::drumColour (selected));
        g.setColour (juce::Colours::grey);
        g.setFont (12.0f);
        g.drawText (juce::String (juce::roundToInt (s.getNumSamples() * 1000.0 / kit->sampleRate)) + " ms   stereo   "
                    + dc::noteName (selected) + " / note " + juce::String (dc::drumNote (selected)),
                    detailR.getX() + 16, detailR.getY() + 196, 440, 20, juce::Justification::centredLeft);
        g.drawText ("Arrastra este panel o un pad a tu DAW para obtener el one-shot (.wav)",
                    detailR.getX() + 16, detailR.getY() + 218, 440, 20, juce::Justification::centredLeft);
    }

    // ---- mapa MIDI
    g.setColour (panel);
    g.fillRoundedRectangle (midiR.toFloat(), 8.0f);
    g.setColour (juce::Colours::lightgrey);
    g.setFont (12.0f);
    g.drawText ("MIDI MAP   " + juce::String (proc.bpm.load(), 1) + " BPM", midiR.getX() + 12, midiR.getY() + 4, 300, 20,
                juce::Justification::centredLeft);
    g.setColour (juce::Colours::grey);
    g.drawText ("Arrastra al arrangement de tu DAW", midiR.getRight() - 312, midiR.getY() + 4, 300, 20,
                juce::Justification::centredRight);

    const int x0 = midiR.getX() + 100, gw = midiR.getWidth() - 112, y0 = midiR.getY() + 26;
    const int laneH = (midiR.getHeight() - 32) / dc::NumTypes;
    for (int t = 0; t < dc::NumTypes; ++t)
    {
        g.setColour (juce::Colour (t % 2 ? 0xff20242c : 0xff1a1d24));
        g.fillRect (x0, y0 + t * laneH, gw, laneH);
        g.setColour (dc::drumColour (t));
        g.setFont (10.0f);
        g.drawText (juce::String (dc::drumName (t)).toUpperCase(), midiR.getX() + 12, y0 + t * laneH, 84, laneH,
                    juce::Justification::centredLeft);
    }
    if (kit != nullptr && ! busy)
    {
        const double beat = 60.0 / proc.bpm.load();
        int i = 0;
        for (double t = 0; t < kit->lengthSec; t += beat, ++i)
        {
            g.setColour (juce::Colours::white.withAlpha (i % 4 == 0 ? 0.14f : 0.05f));
            g.drawVerticalLine (x0 + (int) (t / kit->lengthSec * gw), (float) y0, (float) (y0 + laneH * dc::NumTypes));
        }
        for (const auto& h : kit->hits)
        {
            g.setColour (dc::drumColour (h.type));
            g.fillRoundedRectangle ((float) x0 + (float) (h.time / kit->lengthSec * gw), (float) (y0 + h.type * laneH + 2),
                                    std::max (3.0f, (float) (0.05 / kit->lengthSec * gw)), (float) (laneH - 4), 1.5f);
        }
    }
}

//==============================================================================
void DrumClonerEditor::mouseDown (const juce::MouseEvent& e)
{
    dragKind = DragKind::none;
    dragStarted = false;
    const auto p = e.getPosition();

    for (int t = 0; t < dc::NumTypes; ++t)
        if (padR[(size_t) t].contains (p))
        {
            selected = t;
            dragKind = DragKind::shot;
            dragType = t;
            previewNote = dc::drumNote (t);
            proc.keyState.noteOn (1, previewNote, 1.0f);   // preescucha
            repaint();
            return;
        }
    if (detailR.contains (p)) { dragKind = DragKind::shot; dragType = selected; }
    else if (midiR.contains (p)) dragKind = DragKind::midi;
}

void DrumClonerEditor::mouseDrag (const juce::MouseEvent& e)
{
    if (dragKind == DragKind::none || dragStarted || e.getDistanceFromDragStart() < 8) return;
    dragStarted = true;

    const auto f = (dragKind == DragKind::shot) ? proc.exportOneShot (dragType) : proc.exportMidi();
    if (f.existsAsFile())
        juce::DragAndDropContainer::performExternalDragDropOfFiles ({ f.getFullPathName() }, false, this);
}

void DrumClonerEditor::mouseUp (const juce::MouseEvent&)
{
    if (previewNote >= 0) { proc.keyState.noteOff (1, previewNote, 0.0f); previewNote = -1; }
    dragKind = DragKind::none;
}
