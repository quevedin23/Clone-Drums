#include "PluginEditor.h"
#include <BinaryData.h>

using juce::Rectangle;

namespace
{
const Rectangle<int> kSrc (20, 72, 960, 170), kLegend (20, 248, 960, 20), kDetail (510, 280, 470, 250), kMidi (20, 550, 960, 130);

Rectangle<int> padRect (int t) { return { 20 + (t % 3) * 160, 280 + (t / 3) * 130, 150, 120 }; }

Rectangle<int> midiGrid()
{
    const int laneH = (kMidi.getHeight() - 36) / dc::NumTypes;
    return { kMidi.getX() + 100, kMidi.getY() + 30, kMidi.getWidth() - 112, laneH * dc::NumTypes };
}

//==============================================================================
// Ondas elegantes: envolvente suave y simetrica, relleno translucido, borde claro,
// nucleo interior mas intenso y halo de brillo. Siempre con el color de cada elemento.
std::vector<float> smooth (std::vector<float> v, int passes)
{
    for (int p = 0; p < passes; ++p)
    {
        std::vector<float> o (v.size());
        const int n = (int) v.size();
        for (int i = 0; i < n; ++i)
            o[(size_t) i] = (v[(size_t) std::max (i - 1, 0)] + 2.0f * v[(size_t) i] + v[(size_t) std::min (i + 1, n - 1)]) * 0.25f;
        v = o;
    }
    return v;
}

juce::Path symmetricPath (const std::vector<float>& amp, Rectangle<float> r)
{
    juce::Path p;
    const int n = (int) amp.size();
    if (n < 2) return p;
    const float cy = r.getCentreY(), h = r.getHeight() * 0.5f, dx = r.getWidth() / (float) (n - 1);
    p.startNewSubPath (r.getX(), cy - amp[0] * h);
    for (int i = 1; i < n; ++i) p.lineTo (r.getX() + (float) i * dx, cy - amp[(size_t) i] * h);
    for (int i = n - 1; i >= 0; --i) p.lineTo (r.getX() + (float) i * dx, cy + amp[(size_t) i] * h);
    p.closeSubPath();
    return p;
}

void drawElegant (juce::Graphics& g, const std::vector<float>& amp, Rectangle<float> r, juce::Colour c, bool glow)
{
    const auto p = symmetricPath (amp, r);
    if (p.isEmpty()) return;
    if (glow)
    {
        g.setColour (c.withAlpha (0.10f));
        g.strokePath (p, juce::PathStrokeType (7.0f));
        g.setColour (c.withAlpha (0.18f));
        g.strokePath (p, juce::PathStrokeType (3.5f));
    }
    g.setColour (c.withAlpha (0.34f));
    g.fillPath (p);
    g.setColour (c.brighter (0.25f).withAlpha (0.95f));
    g.strokePath (p, juce::PathStrokeType (1.2f));
    g.setColour (c.withAlpha (0.95f));
    g.fillPath (p, juce::AffineTransform::scale (1.0f, 0.42f, 0.0f, r.getCentreY()));
}

std::vector<float> ampFromBuffer (const juce::AudioBuffer<float>& b, int px)
{
    std::vector<float> a ((size_t) std::max (px, 0), 0.0f);
    const int n = b.getNumSamples();
    if (n == 0 || px < 2) return a;
    const float* d0 = b.getReadPointer (0);
    const float* d1 = b.getNumChannels() > 1 ? b.getReadPointer (1) : d0;
    float mx = 1.0e-6f;
    for (int x = 0; x < px; ++x)
    {
        const int s0 = (int) ((juce::int64) x * n / px), s1 = std::max (s0 + 1, (int) ((juce::int64) (x + 1) * n / px));
        float m = 0.0f;
        for (int i = s0; i < s1 && i < n; ++i) m = std::max (m, std::max (std::abs (d0[i]), std::abs (d1[i])));
        a[(size_t) x] = m;
        mx = std::max (mx, m);
    }
    for (auto& v : a) v = std::pow (v / mx, 0.6f);
    return smooth (a, 2);
}

float thumbAmp (const dc::Kit& k, int px, int pxTotal)
{
    const int c0 = juce::jlimit (0, 1599, (int) ((juce::int64) px * 1600 / std::max (1, pxTotal)));
    const int c1 = juce::jlimit (c0, 1599, (int) ((juce::int64) (px + 1) * 1600 / std::max (1, pxTotal)));
    float m = 0.0f;
    for (int c = c0; c <= c1; ++c) m = std::max (m, std::max (std::abs (k.thumb[(size_t) c * 2]), std::abs (k.thumb[(size_t) c * 2 + 1])));
    return m;
}
} // namespace

//==============================================================================
// Fondo: negro con los tres discos de cristal flotando cada uno a su ritmo + destello de reflejos
class DrumClonerEditor::Backdrop : public juce::Component
{
public:
    Backdrop()
    {
        setInterceptsMouseClicks (false, false);
        img = juce::ImageFileFormat::loadFrom (BinaryData::crystals_jpg, (size_t) BinaryData::crystals_jpgSize);
        if (img.isValid())
        {
            mask = juce::Image (juce::Image::ARGB, img.getWidth(), img.getHeight(), true);
            juce::Image::BitmapData src (img, juce::Image::BitmapData::readOnly);
            juce::Image::BitmapData dst (mask, juce::Image::BitmapData::writeOnly);
            for (int y = 0; y < img.getHeight(); ++y)
                for (int x = 0; x < img.getWidth(); ++x)
                    dst.setPixelColour (x, y, juce::Colours::white.withAlpha (src.getPixelColour (x, y).getBrightness()));
        }
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colours::black);
        if (! img.isValid()) return;

        struct Band { int y0, h; float period, phase, dx, dy, rot; };
        static const Band bands[] = { { 0, 336, 9.0f, 0.0f, 14.0f, -16.0f, 3.0f },
                                      { 336, 277, 11.0f, 2.1f, -18.0f, 10.0f, -3.0f },
                                      { 613, 307, 13.0f, 4.2f, 10.0f, 14.0f, 2.0f } };

        const double t = juce::Time::getMillisecondCounterHiRes() * 0.001;
        const float s = 660.0f / (float) img.getWidth();
        const float sweepX = (float) std::fmod (t * 110.0, 1500.0) - 250.0f;

        for (const auto& b : bands)
        {
            const float k = std::sin ((float) (juce::MathConstants<double>::twoPi * t / b.period) + b.phase);
            const Rectangle<int> area (0, b.y0, img.getWidth(), b.h);
            const float cx = 170.0f + (float) img.getWidth() * 0.5f * s, cy = -60.0f + ((float) b.y0 + (float) b.h * 0.5f) * s;
            const auto tr = juce::AffineTransform::scale (s)
                                .translated (170.0f, -60.0f + (float) b.y0 * s)
                                .rotated (juce::degreesToRadians (b.rot * k), cx, cy)
                                .translated (b.dx * k, b.dy * k);

            g.setOpacity (0.95f);
            g.drawImageTransformed (img.getClippedImage (area), tr, false);

            // destello que recorre el cristal (solo sobre las zonas brillantes)
            g.saveState();
            g.reduceClipRegion (mask.getClippedImage (area), tr);
            juce::ColourGradient grad (juce::Colours::white.withAlpha (0.0f), sweepX - 110.0f, 0.0f,
                                       juce::Colours::white.withAlpha (0.0f), sweepX + 110.0f, 160.0f, false);
            grad.addColour (0.5, juce::Colours::white.withAlpha (0.42f));
            g.setGradientFill (grad);
            g.fillRect (getLocalBounds());
            g.restoreState();
        }
    }

private:
    juce::Image img, mask;
};

//==============================================================================
class DrumClonerEditor::Playhead : public juce::Component
{
public:
    explicit Playhead (DrumClonerProcessor& p) : proc (p) { setInterceptsMouseClicks (false, false); }

    void paint (juce::Graphics& g) override
    {
        if (! proc.isPreviewing()) return;
        auto k = proc.getKit();
        if (k == nullptr || k->lengthSec <= 0.0) return;
        const float x = (float) (proc.seqTimeUi.load() / std::max (0.5, k->lengthSec)) * (float) getWidth();
        g.setColour (juce::Colours::white.withAlpha (0.15f));
        g.fillRect (x - 3.0f, 0.0f, 7.0f, (float) getHeight());
        g.setColour (juce::Colours::white.withAlpha (0.95f));
        g.fillRect (x - 0.75f, 0.0f, 1.5f, (float) getHeight());
    }

private:
    DrumClonerProcessor& proc;
};

//==============================================================================
class DrumClonerEditor::Panels : public juce::Component
{
public:
    explicit Panels (DrumClonerProcessor& p) : proc (p)
    {
        setOpaque (false);
        setBufferedToImage (true);
    }

    int selected = 0;

    void paint (juce::Graphics& g) override
    {
        auto kit = proc.getKit();
        const bool busy = proc.busy.load();
        const bool ready = kit != nullptr && ! busy;

        auto panel = [&] (Rectangle<int> r)
        {
            g.setColour (juce::Colour (5, 5, 7).withAlpha (0.62f));
            g.fillRoundedRectangle (r.toFloat(), 12.0f);
            g.setColour (juce::Colours::white.withAlpha (0.12f));
            g.drawRoundedRectangle (r.toFloat().reduced (0.5f), 12.0f, 1.0f);
        };

        // cabecera
        g.setColour (juce::Colours::white);
        g.setFont (juce::Font (juce::FontOptions (24.0f, juce::Font::bold)));
        g.drawText ("CLONE DRUMS", 20, 20, 210, 32, juce::Justification::centredLeft);
        g.setFont (11.0f);
        g.setColour (juce::Colours::lightgrey);
        g.drawText ("SENSITIVITY", 430, 20, 90, 32, juce::Justification::centredRight);

        // ---- panel de la fuente
        panel (kSrc);
        if (! ready)
        {
            g.setColour (juce::Colours::white);
            g.setFont (juce::Font (juce::FontOptions (18.0f, juce::Font::bold)));
            g.drawText (busy ? "Analizando el track..." : "Arrastra aqui un loop, un sample o una cancion completa",
                        kSrc.withTrimmedBottom (20), juce::Justification::centred);
            g.setFont (12.0f);
            g.setColour (juce::Colours::lightgrey);
            g.drawText ("Clone Drums copiara cada elemento de la bateria", kSrc.withTrimmedTop (30), juce::Justification::centred);
        }
        else
        {
            const auto inner = kSrc.reduced (10, 24);
            const int w = inner.getWidth();

            std::vector<float> base ((size_t) w);
            for (int p = 0; p < w; ++p) base[(size_t) p] = std::pow (thumbAmp (*kit, p, w), 0.85f);
            base = smooth (base, 1);
            const auto bp = symmetricPath (base, inner.toFloat());
            g.setColour (juce::Colours::white.withAlpha (0.10f));
            g.fillPath (bp);
            g.setColour (juce::Colours::white.withAlpha (0.18f));
            g.strokePath (bp, juce::PathStrokeType (0.8f));

            static const int order[] = { dc::Hat, dc::OpenHat, dc::Perc, dc::Clap, dc::Snare, dc::Kick };
            static const double spanSec[] = { 0.18, 0.12, 0.14, 0.12, 0.10, 0.10 };   // por tipo
            for (int t : order)
                for (const auto& h : kit->hits)
                {
                    if (h.type != t) continue;
                    const int x0 = (int) (h.time / kit->lengthSec * w);
                    const int segW = std::max (4, std::min (w - x0, (int) (spanSec[t] / kit->lengthSec * w)));
                    if (segW < 3) continue;
                    std::vector<float> a ((size_t) segW);
                    for (int p = 0; p < segW; ++p) a[(size_t) p] = std::pow (thumbAmp (*kit, x0 + p, w), 0.85f);
                    drawElegant (g, smooth (a, 1), Rectangle<float> ((float) (inner.getX() + x0), (float) inner.getY(), (float) segW, (float) inner.getHeight()),
                                 dc::drumColour (t), false);
                    g.setColour (dc::drumColour (t));
                    g.fillRect (inner.getX() + x0, kSrc.getY() + 8, 2, 8);
                }

            g.setColour (juce::Colours::lightgrey);
            g.setFont (12.0f);
            g.drawText (kit->name + "   |   " + juce::String (kit->lengthSec, 1) + " s   |   " + juce::String ((int) kit->hits.size()) + " hits",
                        kSrc.reduced (12, 5), juce::Justification::bottomLeft);
        }

        // ---- leyenda
        if (ready)
        {
            int x = kLegend.getX();
            g.setFont (11.0f);
            for (int t = 0; t < dc::NumTypes; ++t)
            {
                g.setColour (dc::drumColour (t));
                g.fillEllipse ((float) x, (float) kLegend.getY() + 6.0f, 8.0f, 8.0f);
                g.setColour (juce::Colours::lightgrey);
                g.drawText (juce::String (dc::drumName (t)).toUpperCase() + "  " + juce::String (kit->count (t)), x + 14, kLegend.getY(), 110, 20,
                            juce::Justification::centredLeft);
                x += 120;
            }
        }
        else
        {
            g.setFont (11.0f);
            g.setColour (juce::Colours::lightgrey);
            g.drawText ("LOS ELEMENTOS DE LA BATERIA APARECEN AQUI TRAS EL ANALISIS", kLegend, juce::Justification::centredLeft);
        }

        // ---- pads (solo existen tras el analisis)
        for (int t = 0; t < dc::NumTypes; ++t)
        {
            const auto r = padRect (t);
            const bool valid = ready && kit->shots[(size_t) t].valid;
            if (valid)
            {
                const auto c = dc::drumColour (t);
                g.setColour (c.withAlpha (0.20f));
                g.fillRoundedRectangle (r.toFloat(), 12.0f);
                g.setColour (t == selected ? c : juce::Colours::white.withAlpha (0.14f));
                g.drawRoundedRectangle (r.toFloat().reduced (1.0f), 12.0f, t == selected ? 2.0f : 1.0f);
                const auto wr = r.reduced (10, 32);
                drawElegant (g, ampFromBuffer (kit->shots[(size_t) t].audio, wr.getWidth()), wr.toFloat(), c, true);
                g.setColour (juce::Colours::white);
                g.setFont (12.0f);
                g.drawText (juce::String (dc::drumName (t)).toUpperCase(), r.reduced (12, 8), juce::Justification::topLeft);
                g.setColour (juce::Colours::lightgrey);
                g.drawText (dc::noteName (t), r.reduced (12, 8), juce::Justification::topRight);
            }
            else
            {
                g.setColour (juce::Colour (5, 5, 7).withAlpha (0.40f));
                g.fillRoundedRectangle (r.toFloat(), 12.0f);
                g.setColour (juce::Colours::white.withAlpha (0.14f));
                g.drawRoundedRectangle (r.toFloat().reduced (0.5f), 12.0f, 1.0f);
                if (ready)
                {
                    g.setColour (juce::Colours::grey);
                    g.setFont (11.0f);
                    g.drawText (juce::String (dc::drumName (t)).toUpperCase() + " - no detectado", r, juce::Justification::centred);
                }
            }
        }

        // ---- detalle del one-shot seleccionado
        panel (kDetail);
        if (ready && kit->shots[(size_t) selected].valid)
        {
            const auto& s = kit->shots[(size_t) selected].audio;
            const auto c = dc::drumColour (selected);
            g.setColour (c);
            g.fillEllipse ((float) kDetail.getX() + 16.0f, (float) kDetail.getY() + 18.0f, 10.0f, 10.0f);
            g.setColour (juce::Colours::white);
            g.setFont (juce::Font (juce::FontOptions (20.0f, juce::Font::bold)));
            g.drawText (dc::drumName (selected), kDetail.getX() + 34, kDetail.getY() + 10, 240, 26, juce::Justification::centredLeft);

            const Rectangle<int> wr (kDetail.getX() + 16, kDetail.getY() + 46, kDetail.getWidth() - 32, 124);
            drawElegant (g, ampFromBuffer (s, wr.getWidth()), wr.toFloat(), c, true);

            g.setColour (juce::Colours::lightgrey);
            g.setFont (12.0f);
            g.drawText (juce::String (juce::roundToInt (s.getNumSamples() * 1000.0 / kit->sampleRate)) + " ms   |   stereo   |   "
                        + dc::noteName (selected) + " / nota " + juce::String (dc::drumNote (selected))
                        + "   |   " + juce::String ((int) kit->count (selected)) + " golpes",
                        kDetail.getX() + 16, kDetail.getY() + 174, 440, 18, juce::Justification::centredLeft);
            g.drawText ("Arrastra este panel o un pad a tu DAW para obtener el one-shot (.wav)",
                        kDetail.getX() + 16, kDetail.getY() + 192, 440, 18, juce::Justification::centredLeft);
        }
        else
        {
            g.setColour (juce::Colours::lightgrey);
            g.setFont (13.0f);
            g.drawText ("Aqui aparece la onda de cada one-shot", kDetail, juce::Justification::centred);
        }

        // ---- mapa MIDI
        panel (kMidi);
        g.setColour (juce::Colours::white);
        g.setFont (juce::Font (juce::FontOptions (12.0f, juce::Font::bold)));
        g.drawText ("MIDI MAP   " + (ready ? juce::String (proc.bpm.load(), 1) + " BPM" : juce::String()),
                    kMidi.getX() + 14, kMidi.getY() + 4, 220, 22, juce::Justification::centredLeft);
        g.setColour (juce::Colours::lightgrey);
        g.setFont (11.0f);
        g.drawText (ready ? "Pulsa Play para escucharlo y arrastralo al arrangement" : "El mapa MIDI aparece aqui tras el analisis",
                    kMidi.getRight() - 440, kMidi.getY() + 4, 428, 22, juce::Justification::centredRight);

        const auto grid = midiGrid();
        const int laneH = grid.getHeight() / dc::NumTypes;
        for (int t = 0; t < dc::NumTypes; ++t)
        {
            g.setColour (juce::Colours::white.withAlpha (t % 2 ? 0.05f : 0.02f));
            g.fillRect (grid.getX(), grid.getY() + t * laneH, grid.getWidth(), laneH);
            g.setColour (ready ? dc::drumColour (t).brighter (0.2f) : juce::Colours::grey);
            g.setFont (10.0f);
            g.drawText (juce::String (dc::drumName (t)).toUpperCase(), kMidi.getX() + 14, grid.getY() + t * laneH, 84, laneH, juce::Justification::centredLeft);
        }
        if (ready)
        {
            const double beat = 60.0 / std::max (30.0, proc.bpm.load());
            int i = 0;
            for (double tt = 0; tt < kit->lengthSec && i < 600; tt += beat, ++i)
            {
                g.setColour (juce::Colours::white.withAlpha (i % 4 == 0 ? 0.14f : 0.05f));
                g.drawVerticalLine (grid.getX() + (int) (tt / kit->lengthSec * grid.getWidth()), (float) grid.getY(), (float) grid.getBottom());
            }
            for (const auto& h : kit->hits)
            {
                g.setColour (dc::drumColour (h.type).withAlpha (0.92f));
                g.fillRoundedRectangle ((float) grid.getX() + (float) (h.time / kit->lengthSec * grid.getWidth()),
                                        (float) (grid.getY() + h.type * laneH + 2),
                                        std::max (3.0f, (float) (0.045 / kit->lengthSec * grid.getWidth())), (float) (laneH - 4), 2.0f);
            }
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        dragKind = DragKind::none;
        dragStarted = false;
        const auto p = e.getPosition();
        auto kit = proc.getKit();

        for (int t = 0; t < dc::NumTypes; ++t)
            if (padRect (t).contains (p) && kit != nullptr && kit->shots[(size_t) t].valid)
            {
                selected = t;
                dragKind = DragKind::shot;
                dragType = t;
                previewNote = dc::drumNote (t);
                proc.keyState.noteOn (1, previewNote, 1.0f);   // preescucha del pad
                repaint();
                return;
            }
        if (kDetail.contains (p) && kit != nullptr && kit->shots[(size_t) selected].valid) { dragKind = DragKind::shot; dragType = selected; }
        else if (kMidi.contains (p) && kit != nullptr && ! kit->hits.empty())              dragKind = DragKind::midi;
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (dragKind == DragKind::none || dragStarted || e.getDistanceFromDragStart() < 8) return;
        dragStarted = true;
        const auto f = (dragKind == DragKind::shot) ? proc.exportOneShot (dragType) : proc.exportMidi();
        if (f.existsAsFile())
            juce::DragAndDropContainer::performExternalDragDropOfFiles ({ f.getFullPathName() }, false, this);
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        if (previewNote >= 0) { proc.keyState.noteOff (1, previewNote, 0.0f); previewNote = -1; }
        dragKind = DragKind::none;
    }

private:
    DrumClonerProcessor& proc;
    enum class DragKind { none, shot, midi } dragKind = DragKind::none;
    int previewNote = -1, dragType = 0;
    bool dragStarted = false;
};

//==============================================================================
DrumClonerEditor::DrumClonerEditor (DrumClonerProcessor& p)
    : AudioProcessorEditor (&p), proc (p)
{
    backdrop = std::make_unique<Backdrop>();
    panels = std::make_unique<Panels> (proc);
    playhead = std::make_unique<Playhead> (proc);
    addAndMakeVisible (*backdrop);
    addAndMakeVisible (*panels);
    addAndMakeVisible (*playhead);

    for (auto* c : std::initializer_list<juce::Component*> { &browse, &reclone, &halve, &dbl, &sens, &quant, &play, &exportMidi, &exportWav, &exportAll })
        addAndMakeVisible (*c);

    for (auto* b : { &browse, &reclone, &halve, &dbl, &play, &exportMidi, &exportWav, &exportAll })
    {
        b->setColour (juce::TextButton::buttonColourId, juce::Colours::white.withAlpha (0.10f));
        b->setColour (juce::TextButton::textColourOffId, juce::Colours::white);
    }
    browse.setColour (juce::TextButton::buttonColourId, juce::Colours::white.withAlpha (0.88f));
    browse.setColour (juce::TextButton::textColourOffId, juce::Colours::black);
    quant.setColour (juce::ToggleButton::textColourId, juce::Colours::white);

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
    halve.onClick   = [this] { proc.bpm = proc.bpm.load() * 0.5; panels->repaint(); };
    dbl.onClick     = [this] { proc.bpm = proc.bpm.load() * 2.0; panels->repaint(); };

    sens.setSliderStyle (juce::Slider::LinearHorizontal);
    sens.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    sens.setRange (0.0, 1.0, 0.01);
    sens.setValue (proc.sensitivity.load(), juce::dontSendNotification);
    sens.onValueChange = [this] { proc.sensitivity = (float) sens.getValue(); };

    quant.setToggleState (proc.quantize.load(), juce::dontSendNotification);
    quant.onClick = [this] { proc.quantize = quant.getToggleState(); if (proc.isPreviewing()) proc.startPreview(); };

    play.onClick = [this]
    {
        if (proc.isPreviewing()) proc.stopPreview(); else proc.startPreview();
        lastPlaying = ! proc.isPreviewing();   // fuerza refresco del texto en el siguiente tick
    };

    exportMidi.onClick = [this]
    {
        if (proc.getKit() == nullptr) return;
        chooser = std::make_unique<juce::FileChooser> ("Guardar mapa MIDI",
                      juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("DrumMap.mid"), "*.mid");
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                                  | juce::FileBrowserComponent::warnAboutOverwriting,
                              [this] (const juce::FileChooser& fc)
                              {
                                  const auto dest = fc.getResult();
                                  if (dest == juce::File()) return;
                                  const auto tmp = proc.exportMidi();
                                  if (tmp.existsAsFile()) { dest.deleteFile(); tmp.copyFileTo (dest); }
                              });
    };
    exportWav.onClick = [this]
    {
        auto k = proc.getKit();
        const int t = panels->selected;
        if (k == nullptr || ! k->shots[(size_t) t].valid) return;
        chooser = std::make_unique<juce::FileChooser> ("Guardar one-shot",
                      juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile (juce::String (dc::drumName (t)).removeCharacters (" ") + ".wav"), "*.wav");
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                                  | juce::FileBrowserComponent::warnAboutOverwriting,
                              [this, t] (const juce::FileChooser& fc)
                              {
                                  const auto dest = fc.getResult();
                                  if (dest == juce::File()) return;
                                  const auto tmp = proc.exportOneShot (t);
                                  if (tmp.existsAsFile()) { dest.deleteFile(); tmp.copyFileTo (dest); }
                              });
    };
    exportAll.onClick = [this]
    {
        if (proc.getKit() == nullptr) return;
        chooser = std::make_unique<juce::FileChooser> ("Elige la carpeta para los one-shots",
                      juce::File::getSpecialLocation (juce::File::userDocumentsDirectory));
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                              [this] (const juce::FileChooser& fc)
                              {
                                  const auto d = fc.getResult();
                                  if (d.isDirectory()) proc.exportAllOneShots (d);
                              });
    };

    setSize (1000, 700);
    startTimerHz (30);
}

DrumClonerEditor::~DrumClonerEditor() { stopTimer(); }

void DrumClonerEditor::resized()
{
    backdrop->setBounds (getLocalBounds());
    panels->setBounds (getLocalBounds());
    playhead->setBounds (midiGrid());

    browse.setBounds (240, 20, 80, 32);
    reclone.setBounds (328, 20, 80, 32);
    sens.setBounds (520, 20, 130, 32);
    halve.setBounds (665, 20, 70, 32);
    dbl.setBounds (740, 20, 70, 32);
    quant.setBounds (825, 20, 155, 32);

    play.setBounds (kMidi.getX() + 150, kMidi.getY() + 4, 64, 22);
    exportMidi.setBounds (kMidi.getX() + 222, kMidi.getY() + 4, 100, 22);
    exportWav.setBounds (kDetail.getX() + 16, kDetail.getBottom() - 34, 100, 24);
    exportAll.setBounds (kDetail.getX() + 124, kDetail.getBottom() - 34, 100, 24);
}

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
    if (v != lastVersion)
    {
        lastVersion = v;
        if (auto k = proc.getKit())
            if (! k->shots[(size_t) panels->selected].valid)
                for (int t = 0; t < dc::NumTypes; ++t)
                    if (k->shots[(size_t) t].valid) { panels->selected = t; break; }
        panels->repaint();
    }

    const bool playing = proc.isPreviewing();
    if (playing != lastPlaying)
    {
        lastPlaying = playing;
        play.setButtonText (playing ? "Stop" : "Play");
        playhead->repaint();
    }
    if (playing) playhead->repaint();

    if (isShowing()) backdrop->repaint();
}
