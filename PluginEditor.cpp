#include "PluginEditor.h"
#include <BinaryData.h>

using juce::Rectangle;

namespace
{
constexpr double kViewBeats = 8.0;   // el mapa MIDI muestra 2 compases (8 pulsos)

const Rectangle<int> kSrc (20, 72, 960, 150), kLegend (20, 234, 960, 20), kDetail (510, 266, 470, 290), kMidi (20, 568, 960, 108);

Rectangle<int> slotRect (int row, int col) { return { 62 + col * 108, 266 + row * 74, 102, 68 }; }
Rectangle<int> bankRect (int i)            { return { 20, 266 + i * 74, 34, 68 }; }          // 0 = D (arriba) ... 3 = A (abajo)
Rectangle<int> midiGrid()                  { return { kMidi.getX() + 40, kMidi.getY() + 38, kMidi.getWidth() - 80, 66 }; }
Rectangle<int> knobRect (int i)            { return { kDetail.getX() + 16 + (int) ((float) i * 54.75f) + 4, kDetail.getY() + 170, 46, 46 }; }

int typeForNote (int note)
{
    for (int t = 0; t < dc::NumTypes; ++t) if (dc::drumNote (t) == note) return t;
    return -1;
}

juce::String noteLabel (int note)
{
    static const char* n[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    return juce::String (n[note % 12]) + juce::String (note / 12 - 2);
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
void KnobLookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos,
                                        float startAngle, float endAngle, juce::Slider& s)
{
    const auto b = Rectangle<float> ((float) x, (float) y, (float) w, (float) h).reduced (3.0f);
    const float r = std::min (b.getWidth(), b.getHeight()) * 0.5f, cx = b.getCentreX(), cy = b.getCentreY();
    const float ang = startAngle + pos * (endAngle - startAngle);
    const auto c = s.findColour (juce::Slider::rotarySliderFillColourId);
    const bool bipolar = (bool) s.getProperties().getWithDefault ("bipolar", false);
    const float a0 = bipolar ? (startAngle + endAngle) * 0.5f : startAngle;

    juce::Path track;
    track.addCentredArc (cx, cy, r, r, 0.0f, startAngle, endAngle, true);
    g.setColour (juce::Colours::white.withAlpha (0.14f));
    g.strokePath (track, juce::PathStrokeType (3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    juce::Path val;
    val.addCentredArc (cx, cy, r, r, 0.0f, std::min (a0, ang), std::max (a0, ang), true);
    g.setColour (c.withAlpha (0.25f));
    g.strokePath (val, juce::PathStrokeType (6.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour (c);
    g.strokePath (val, juce::PathStrokeType (3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    const float br = r - 6.0f;
    g.setGradientFill (juce::ColourGradient (juce::Colour (0xff3a3f4a), cx, cy - br, juce::Colour (0xff15171c), cx, cy + br, false));
    g.fillEllipse (cx - br, cy - br, br * 2.0f, br * 2.0f);
    g.setColour (juce::Colours::white.withAlpha (0.18f));
    g.drawEllipse (cx - br, cy - br, br * 2.0f, br * 2.0f, 1.0f);

    g.setColour (juce::Colours::white);
    g.drawLine (cx + std::sin (ang) * br * 0.3f, cy - std::cos (ang) * br * 0.3f,
                cx + std::sin (ang) * (br - 3.0f), cy - std::cos (ang) * (br - 3.0f), 2.0f);
}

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
class DrumClonerEditor::Panels : public juce::Component
{
public:
    explicit Panels (DrumClonerProcessor& p) : proc (p)
    {
        setOpaque (false);
        setBufferedToImage (true);
    }

    int selected = 0, bank = 0;
    bool editMode = false;
    double viewStartBeat = 0.0, startSec = 0.0;   // ventana del mapa MIDI (pulsos) y punto de inicio del play (segundos)
    std::function<void()> onSelect;

    void select (int t)
    {
        selected = t;
        if (onSelect) onSelect();
        repaint();
    }

    // vuelve a la vista inicial (boton Clear)
    void reset() { selected = 0; bank = 0; editMode = false; viewStartBeat = 0.0; startSec = 0.0; repaint(); }

    void paint (juce::Graphics& g) override
    {
        auto kit = proc.getKit();
        const bool busy = proc.busy.load();
        const bool ready = kit != nullptr && ! busy;
        const auto pat = proc.getPattern();
        const double bpm = std::max (30.0, proc.bpm.load());

        auto panel = [&] (Rectangle<int> r)
        {
            g.setColour (juce::Colour (5, 5, 7).withAlpha (0.62f));
            g.fillRoundedRectangle (r.toFloat(), 12.0f);
            g.setColour (juce::Colours::white.withAlpha (0.12f));
            g.drawRoundedRectangle (r.toFloat().reduced (0.5f), 12.0f, 1.0f);
        };

        // version (para saber siempre cual esta instalada)
        g.setColour (juce::Colours::grey);
        g.setFont (10.0f);
        g.drawText ("v0.4.1", 880, 682, 100, 14, juce::Justification::centredRight);

        // ---- cabecera: logo + nombre (mas pequeno) + OUT
        {
            const float lx = 22.0f, ly = 22.0f;
            g.setColour (juce::Colours::white.withAlpha (0.9f));
            g.drawEllipse (lx, ly + 2.0f, 26.0f, 26.0f, 2.2f);               // parche
            g.setColour (dc::drumColour (dc::Kick).withAlpha (0.95f));
            g.drawEllipse (lx + 10.0f, ly + 6.0f, 26.0f, 26.0f, 2.2f);       // su clon
            static const float hgt[] = { 6.0f, 12.0f, 18.0f, 11.0f, 5.0f };
            static const int col[] = { dc::Hat, dc::Clap, dc::Snare, dc::OpenHat, dc::Perc };
            for (int i = 0; i < 5; ++i)                                       // onda en el centro
            {
                g.setColour (dc::drumColour (col[i]));
                g.fillRoundedRectangle (lx + 13.0f + (float) i * 4.5f, ly + 17.0f - hgt[i] * 0.5f, 2.4f, hgt[i], 1.2f);
            }
            g.setColour (juce::Colours::white);
            g.setFont (juce::Font (juce::FontOptions (17.0f, juce::Font::bold)).withExtraKerningFactor (0.18f));
            g.drawText ("CLONE DRUMS", 70, 20, 170, 40, juce::Justification::centredLeft);
            g.setFont (10.5f);
            g.setColour (juce::Colours::lightgrey);
            g.drawText ("OUT", 612, 16, 84, 22, juce::Justification::centredRight);
            g.drawText ("SENSITIVITY", 612, 40, 84, 22, juce::Justification::centredRight);
        }

        // ---- panel de la fuente
        panel (kSrc);

        if (! ready)
        {
            g.setColour (juce::Colours::white);
            g.setFont (juce::Font (juce::FontOptions (18.0f, juce::Font::bold)));
            g.drawText (busy ? "Analizando el track..." : "Arrastra aqui un loop, un sample o una cancion completa",
                        kSrc.withTrimmedBottom (10), juce::Justification::centred);
            g.setFont (12.0f);
            g.setColour (juce::Colours::lightgrey);
            g.drawText ("Clone Drums copiara cada elemento de la bateria", kSrc.withTrimmedTop (36), juce::Justification::centred);
        }
        else
        {
            const auto inner = kSrc.reduced (10, 28);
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
            static const double spanSec[] = { 0.18, 0.12, 0.14, 0.12, 0.10, 0.10 };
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
                    g.fillRect (inner.getX() + x0, kSrc.getY() + 22, 2, 5);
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
                int cnt = 0;
                for (const auto& h : pat) cnt += (h.type == t);
                g.setColour (dc::drumColour (t));
                g.fillEllipse ((float) x, (float) kLegend.getY() + 6.0f, 8.0f, 8.0f);
                g.setColour (juce::Colours::lightgrey);
                g.drawText (juce::String (dc::drumName (t)).toUpperCase() + "  " + juce::String (cnt), x + 14, kLegend.getY(), 110, 20,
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

        // ---- bancos A-D
        static const char* bankNames[] = { "D", "C", "B", "A" };
        for (int i = 0; i < 4; ++i)
        {
            const auto r = bankRect (i);
            const bool on = (3 - i) == bank;
            g.setColour (juce::Colour (5, 5, 7).withAlpha (0.58f));
            g.fillRoundedRectangle (r.toFloat(), 10.0f);
            g.setColour (on ? juce::Colours::white : juce::Colours::white.withAlpha (0.14f));
            g.drawRoundedRectangle (r.toFloat().reduced (1.0f), 10.0f, on ? 2.0f : 1.0f);
            g.setColour (juce::Colours::white);
            g.setFont (juce::Font (juce::FontOptions (12.0f, juce::Font::bold)));
            g.drawText (bankNames[i], r.withHeight (26), juce::Justification::centred);
            for (int rr = 0; rr < 4; ++rr)                                     // mini mapa del banco
                for (int cc = 0; cc < 4; ++cc)
                {
                    const int t = typeForNote (36 + (3 - i) * 16 + (3 - rr) * 4 + cc);
                    g.setColour (ready && t >= 0 ? dc::drumColour (t) : juce::Colour (0xff2c303a));
                    g.fillRoundedRectangle ((float) (r.getX() + 6 + cc * 6), (float) (r.getY() + 28 + rr * 6), 4.5f, 4.5f, 1.0f);
                }
        }

        // ---- pads 4x4 (los elementos solo existen tras el analisis)
        for (int row = 0; row < 4; ++row)
            for (int col = 0; col < 4; ++col)
            {
                const int note = 36 + bank * 16 + (3 - row) * 4 + col;
                const int t = typeForNote (note);
                const auto r = slotRect (row, col);
                const auto buf = (ready && t >= 0) ? proc.getRendered (t) : nullptr;
                if (buf != nullptr)
                {
                    const auto c = dc::drumColour (t);
                    g.setColour (c.withAlpha (0.20f));
                    g.fillRoundedRectangle (r.toFloat(), 10.0f);
                    g.setColour (t == selected ? c : juce::Colours::white.withAlpha (0.14f));
                    g.drawRoundedRectangle (r.toFloat().reduced (1.0f), 10.0f, t == selected ? 2.0f : 1.0f);
                    const auto wr = r.reduced (9, 22).withTrimmedTop (-2);
                    drawElegant (g, ampFromBuffer (*buf, wr.getWidth()), wr.toFloat(), c, true);
                    g.setColour (juce::Colours::white);
                    g.setFont (juce::Font (juce::FontOptions (11.0f, juce::Font::bold)));
                    g.drawText (juce::String (dc::drumName (t)).toUpperCase(), r.reduced (9, 6), juce::Justification::topLeft);
                    g.setColour (juce::Colours::lightgrey);
                    g.setFont (10.0f);
                    g.drawText (noteLabel (note), r.reduced (9, 6), juce::Justification::topRight);
                }
                else
                {
                    g.setColour (juce::Colour (5, 5, 7).withAlpha (0.40f));
                    g.fillRoundedRectangle (r.toFloat(), 10.0f);
                    g.setColour (juce::Colours::white.withAlpha (0.12f));
                    g.drawRoundedRectangle (r.toFloat().reduced (0.5f), 10.0f, 1.0f);
                    g.setColour (juce::Colours::lightgrey);
                    g.setFont (10.0f);
                    g.drawText (noteLabel (note), r.reduced (9, 6), juce::Justification::topRight);
                    g.setColour (juce::Colour (0xff8d95a5));
                    g.setFont (18.0f);
                    g.drawText (ready && t >= 0 ? "-" : "+", r, juce::Justification::centred);
                }
            }

        // ---- panel de detalle: onda grande, rotulos de perillas
        panel (kDetail);
        const auto sel = ready ? proc.getRendered (selected) : nullptr;
        if (sel != nullptr)
        {
            const auto c = dc::drumColour (selected);
            g.setColour (c);
            g.fillEllipse ((float) kDetail.getX() + 16.0f, (float) kDetail.getY() + 16.0f, 10.0f, 10.0f);
            g.setColour (juce::Colours::white);
            g.setFont (juce::Font (juce::FontOptions (16.0f, juce::Font::bold)));
            g.drawText (dc::drumName (selected), kDetail.getX() + 32, kDetail.getY() + 9, 72, 24, juce::Justification::centredLeft);

            const Rectangle<int> wr (kDetail.getX() + 16, kDetail.getY() + 42, kDetail.getWidth() - 32, 78);
            g.setColour (juce::Colour (0xff0b0c10).withAlpha (0.7f));
            g.fillRoundedRectangle (wr.toFloat().expanded (4.0f, 3.0f), 8.0f);
            drawElegant (g, ampFromBuffer (*sel, wr.getWidth()), wr.toFloat(), c, true);

            g.setColour (juce::Colours::lightgrey);
            g.setFont (12.0f);
            static const char* purity[] = { "AISLADO", "PARCIAL", "MEZCLADO" };
            const auto& shotRef = kit->shots[(size_t) selected];
            g.drawText (juce::String (juce::roundToInt (sel->getNumSamples() * 1000.0 / kit->sampleRate)) + " ms   |   stereo   |   "
                        + dc::noteName (selected) + " / nota " + juce::String (dc::drumNote (selected)) + "   |   "
                        + (shotRef.valid ? juce::String (purity[juce::jlimit (0, 2, shotRef.purity)]) + " " + juce::String (juce::roundToInt (shotRef.isolation * 100.0f)) + " %"
                                         : juce::String ("SIN DETECTAR")),
                        kDetail.getX() + 16, kDetail.getY() + 126, 440, 18, juce::Justification::centredLeft);

            // selector de sonidos recomendados: los controles estan arriba, junto a M y S
            {
                const Rectangle<int> pr (kDetail.getX() + 127, kDetail.getY() + 9, 70, 24);
                g.setColour (juce::Colours::white.withAlpha (0.08f));
                g.fillRoundedRectangle (pr.toFloat(), 6.0f);
                const int aud = proc.getAudition (selected), app = proc.getApplied (selected), pi = aud >= 0 ? aud : app;
                juce::String name = "Original", sub = "del track";
                if (pi >= 0 && pi < (int) kit->presets.size())
                {
                    const auto& pre = kit->presets[(size_t) pi];
                    const auto& tg = kit->timbre[(size_t) selected];
                    const float sim = tg.valid ? dc::cosine (pre.timbre.emb, tg.emb) : pre.sim;
                    name = pre.name;
                    sub = juce::String (juce::roundToInt (sim * 100.0f)) + " %" + (aud >= 0 ? "  *" : "");
                }
                g.setColour (juce::Colours::white);
                g.setFont (juce::Font (juce::FontOptions (11.0f, juce::Font::bold)));
                g.drawText (name, pr.withHeight (13).translated (0, 1), juce::Justification::centred);
                g.setColour (juce::Colours::lightgrey);
                g.setFont (9.5f);
                g.drawText (sub, pr.withTrimmedTop (12), juce::Justification::centred);
            }

            static const char* names[] = { "CLEAN", "GAIN", "PAN", "TUNE", "ATTACK", "FADE", "HP", "LP" };
            g.setFont (juce::Font (juce::FontOptions (10.0f, juce::Font::bold)).withExtraKerningFactor (0.1f));
            for (int i = 0; i < 8; ++i)
            {
                const auto kr = knobRect (i);
                g.drawText (names[i], kr.getCentreX() - 25, kr.getBottom() + 6, 50, 14, juce::Justification::centred);
            }
            g.setFont (11.0f);
            g.drawText ("Arrastra el panel o un pad al DAW", kDetail.getX() + 236, kDetail.getBottom() - 34, 218, 24, juce::Justification::centredRight);
        }
        else
        {
            g.setColour (juce::Colours::lightgrey);
            g.setFont (12.0f);
            g.drawText ("Aqui aparecen la onda y las perillas de cada one-shot",
                        Rectangle<int> (kDetail.getX() + 16, kDetail.getY() + 42, kDetail.getWidth() - 32, 78), juce::Justification::centred);
        }

        // ---- mapa MIDI compacto
        panel (kMidi);
        const double totalBeats = ready ? kit->lengthSec * bpm / 60.0 : 0.0;
        const int nPatterns = std::max (1, (int) std::ceil (totalBeats / kViewBeats));
        const int curPattern = juce::jlimit (1, nPatterns, (int) std::floor (viewStartBeat / kViewBeats) + 1);

        g.setColour (juce::Colours::white.withAlpha (0.10f));
        g.fillRoundedRectangle ((float) kMidi.getX() + 130.0f, (float) kMidi.getY() + 6.0f, 92.0f, 24.0f, 7.0f);
        g.setColour (juce::Colours::white);
        g.setFont (juce::Font (juce::FontOptions (12.0f, juce::Font::bold)));
        g.drawText (ready ? juce::String (bpm, 1) + " BPM" : juce::String ("-- BPM"), kMidi.getX() + 130, kMidi.getY() + 6, 92, 24, juce::Justification::centred);
        g.drawText (ready ? "Pattern " + juce::String (curPattern) + " de " + juce::String (nPatterns) + "   2 compases" : juce::String ("Pattern -"),
                    kMidi.getX() + 372, kMidi.getY() + 6, 190, 24, juce::Justification::centred);
        g.setColour (juce::Colours::lightgrey);
        g.setFont (11.0f);
        g.drawText (ready ? (editMode ? "Modo edicion: clic = poner/quitar nota" : "Clic = punto de inicio   |   arrastra al arrangement") : "El mapa MIDI aparece aqui tras el analisis",
                    kMidi.getX() + 746, kMidi.getY() + 6, 204, 24, juce::Justification::centredRight);

        const auto grid = midiGrid();
        const int laneH = grid.getHeight() / dc::NumTypes;
        g.setColour (juce::Colour (0xff0b0c10).withAlpha (0.55f));
        g.fillRoundedRectangle (grid.toFloat().expanded (2.0f), 8.0f);
        for (int t = 0; t < dc::NumTypes; ++t)
        {
            g.setColour (juce::Colours::white.withAlpha (t % 2 ? 0.045f : 0.015f));
            g.fillRect (grid.getX(), grid.getY() + t * laneH, grid.getWidth(), laneH);
        }
        if (ready)
        {
            for (int b = 0; b <= (int) kViewBeats; ++b)
            {
                g.setColour (juce::Colours::white.withAlpha (b % 4 == 0 ? 0.24f : 0.08f));
                g.drawVerticalLine (grid.getX() + (int) ((double) b / kViewBeats * grid.getWidth()), (float) grid.getY(), (float) grid.getBottom());
            }
            const bool q = proc.quantize.load();
            for (const auto& h : pat)
            {
                double beat = h.time * bpm / 60.0;
                if (q) beat = std::round (beat / dc::config().quantGrid) * dc::config().quantGrid;
                if (beat < viewStartBeat || beat >= viewStartBeat + kViewBeats) continue;
                g.setColour (dc::drumColour (h.type).withAlpha (0.55f + 0.45f * h.strength));
                g.fillRoundedRectangle ((float) grid.getX() + (float) ((beat - viewStartBeat) / kViewBeats * grid.getWidth()),
                                        (float) (grid.getY() + h.type * laneH + 2),
                                        (float) grid.getWidth() / 32.0f * 0.7f, (float) (laneH - 4), 2.0f);
            }
            const double sb = startSec * bpm / 60.0;     // marcador del punto de inicio
            if (sb >= viewStartBeat && sb < viewStartBeat + kViewBeats)
            {
                const float sx = (float) grid.getX() + (float) ((sb - viewStartBeat) / kViewBeats * grid.getWidth());
                g.setColour (juce::Colours::white.withAlpha (0.85f));
                g.drawVerticalLine ((int) sx, (float) grid.getY(), (float) grid.getBottom());
                juce::Path tri;
                tri.addTriangle (sx - 4.0f, (float) grid.getY() - 6.0f, sx + 4.0f, (float) grid.getY() - 6.0f, sx, (float) grid.getY());
                g.fillPath (tri);
            }
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        dragKind = DragKind::none;
        dragStarted = false;
        const auto p = e.getPosition();
        auto kit = proc.getKit();

        for (int i = 0; i < 4; ++i)
            if (bankRect (i).contains (p)) { bank = 3 - i; repaint(); return; }

        for (int row = 0; row < 4; ++row)
            for (int col = 0; col < 4; ++col)
            {
                const int t = typeForNote (36 + bank * 16 + (3 - row) * 4 + col);
                if (slotRect (row, col).contains (p) && t >= 0 && kit != nullptr && proc.getRendered (t) != nullptr)
                {
                    select (t);
                    dragKind = DragKind::shot;
                    dragType = t;
                    previewNote = dc::drumNote (t);
                    proc.keyState.noteOn (1, previewNote, 1.0f);   // preescucha del pad
                    return;
                }
            }
        if (kDetail.contains (p) && kit != nullptr && proc.getRendered (selected) != nullptr) { dragKind = DragKind::shot; dragType = selected; }
        else if (midiGrid().contains (p) && kit != nullptr)                                     dragKind = DragKind::midi;
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (dragKind == DragKind::none || dragStarted || e.getDistanceFromDragStart() < 8) return;
        if (dragKind == DragKind::midi && editMode) return;   // en modo edicion no se arrastra
        dragStarted = true;
        const auto f = (dragKind == DragKind::shot) ? proc.exportOneShot (dragType) : proc.exportMidi();
        if (f.existsAsFile())
            juce::DragAndDropContainer::performExternalDragDropOfFiles ({ f.getFullPathName() }, false, this);
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (previewNote >= 0) { proc.keyState.noteOff (1, previewNote, 0.0f); previewNote = -1; }
        if (dragKind == DragKind::midi && ! dragStarted && midiGrid().contains (e.getPosition())) gridClick (e.getPosition());
        dragKind = DragKind::none;
    }

private:
    // clic en el mapa MIDI: fija el punto de inicio del play o (modo edicion) pone/quita una nota
    void gridClick (juce::Point<int> p)
    {
        const auto g = midiGrid();
        const double bpm = std::max (30.0, proc.bpm.load());
        double beat = viewStartBeat + (double) (p.x - g.getX()) / (double) g.getWidth() * kViewBeats;
        beat = std::max (0.0, std::round (beat / dc::config().quantGrid) * dc::config().quantGrid);     // se ajusta a la rejilla (Config.h)
        const double sec = beat * 60.0 / bpm;

        if (editMode)
        {
            const int laneH = g.getHeight() / dc::NumTypes;
            const int lane = juce::jlimit (0, dc::NumTypes - 1, (p.y - g.getY()) / laneH);
            if (! proc.removeHitNear (lane, sec, 0.2 * 60.0 / bpm)) proc.addHit (lane, sec, 0.8f);
        }
        else
            startSec = sec;

        if (proc.isPreviewing()) proc.startPreview (startSec);
        repaint();
    }

    DrumClonerProcessor& proc;
    enum class DragKind { none, shot, midi } dragKind = DragKind::none;
    int previewNote = -1, dragType = 0;
    bool dragStarted = false;
};

//==============================================================================
class DrumClonerEditor::Playhead : public juce::Component
{
public:
    Playhead (DrumClonerProcessor& p, Panels& pn) : proc (p), panels (pn) { setInterceptsMouseClicks (false, false); }

    void paint (juce::Graphics& g) override
    {
        if (! proc.isPreviewing()) return;
        const double beat = proc.seqTimeUi.load() * std::max (30.0, proc.bpm.load()) / 60.0;
        if (beat < panels.viewStartBeat || beat >= panels.viewStartBeat + kViewBeats) return;
        const float x = (float) ((beat - panels.viewStartBeat) / kViewBeats) * (float) getWidth();
        g.setColour (juce::Colours::white.withAlpha (0.15f));
        g.fillRect (x - 3.0f, 0.0f, 7.0f, (float) getHeight());
        g.setColour (juce::Colours::white.withAlpha (0.95f));
        g.fillRect (x - 0.75f, 0.0f, 1.5f, (float) getHeight());
    }

private:
    DrumClonerProcessor& proc;
    Panels& panels;
};

//==============================================================================
DrumClonerEditor::DrumClonerEditor (DrumClonerProcessor& p)
    : AudioProcessorEditor (&p), proc (p)
{
    backdrop = std::make_unique<Backdrop>();
    panels = std::make_unique<Panels> (proc);
    playhead = std::make_unique<Playhead> (proc, *panels);
    addAndMakeVisible (*backdrop);
    addAndMakeVisible (*panels);
    addAndMakeVisible (*playhead);
    panels->onSelect = [this] { syncKnobs(); };

    for (auto* c : std::initializer_list<juce::Component*> { &browse, &reclone, &pencil, &play, &halve, &dbl, &prevPat, &nextPat,
                                                             &leftArrow, &rightArrow, &exportMidi, &midBtn, &sideBtn, &exportWav,
                                                             &exportAll, &sens, &outSlider, &quant,
                                                             &clearBtn, &prevPreset, &nextPreset, &origBtn, &applyBtn, &catBox })
        addAndMakeVisible (*c);

    for (auto* b : { &browse, &reclone, &pencil, &play, &halve, &dbl, &prevPat, &nextPat, &leftArrow, &rightArrow,
                     &exportMidi, &midBtn, &sideBtn, &exportWav, &exportAll,
                     &clearBtn, &prevPreset, &nextPreset, &origBtn, &applyBtn })
    {
        b->setColour (juce::TextButton::buttonColourId, juce::Colours::white.withAlpha (0.10f));
        b->setColour (juce::TextButton::buttonOnColourId, juce::Colours::white.withAlpha (0.55f));
        b->setColour (juce::TextButton::textColourOffId, juce::Colours::white);
        b->setColour (juce::TextButton::textColourOnId, juce::Colours::black);
    }
    browse.setColour (juce::TextButton::buttonColourId, juce::Colours::white.withAlpha (0.88f));
    browse.setColour (juce::TextButton::textColourOffId, juce::Colours::black);
    quant.setColour (juce::ToggleButton::textColourId, juce::Colours::white);
    for (auto* b : { &pencil, &midBtn, &sideBtn }) b->setClickingTogglesState (true);

    // ---- archivo
    browse.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser> ("Elige un track", juce::File(), "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg;*.m4a");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [this] (const juce::FileChooser& fc)
                              {
                                  auto f = fc.getResult();
                                  if (f.existsAsFile()) { panels->startSec = 0.0; panels->viewStartBeat = 0.0; proc.loadFile (f); }
                              });
    };
    reclone.onClick = [this] { if (proc.currentFile.existsAsFile()) proc.loadFile (proc.currentFile); };

    // ---- sensibilidad (ahora dentro del panel de la fuente)
    sens.setSliderStyle (juce::Slider::LinearHorizontal);
    sens.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    sens.setRange (0.0, 1.0, 0.01);
    sens.setValue (proc.sensitivity.load(), juce::dontSendNotification);
    sens.onValueChange = [this] { proc.sensitivity = (float) sens.getValue(); };

    // ---- OUT: volumen general del plugin
    outSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    outSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 64, 22);
    outSlider.setRange (-48.0, 6.0, 0.1);
    outSlider.setTextValueSuffix (" dB");
    outSlider.setDoubleClickReturnValue (true, 0.0);
    outSlider.setColour (juce::Slider::textBoxTextColourId, juce::Colours::white);
    outSlider.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    outSlider.setValue (juce::Decibels::gainToDecibels (proc.outGain.load(), -48.0f), juce::dontSendNotification);
    outSlider.onValueChange = [this]
    {
        const double db = outSlider.getValue();
        proc.outGain = db <= -47.9 ? 0.0f : juce::Decibels::decibelsToGain ((float) db);
    };

    quant.setToggleState (proc.quantize.load(), juce::dontSendNotification);
    quant.onClick = [this] { proc.quantize = quant.getToggleState(); restartPreviewIfPlaying(); panels->repaint(); };

    // ---- perillas por elemento
    struct KD { const char* suffix; double lo, hi, def, step, mid; bool bipolar; };
    static const KD kd[8] = { { "", 0.0, 1.0, 1.0, 0.01, 0.0, false },          // CLEAN
                              { " dB", -24.0, 12.0, 0.0, 0.1, 0.0, false },     // GAIN
                              { "", -1.0, 1.0, 0.0, 0.01, 0.0, true },          // PAN
                              { " st", -12.0, 12.0, 0.0, 0.1, 0.0, true },      // TUNE
                              { " ms", 0.0, 30.0, 0.0, 0.1, 0.0, false },       // ATTACK
                              { "", 0.0, 1.0, 0.0, 0.01, 0.0, false },          // FADE
                              { " Hz", 20.0, 2000.0, 20.0, 1.0, 200.0, false }, // HP
                              { " Hz", 2000.0, 20000.0, 20000.0, 10.0, 8000.0, false } };   // LP
    for (int i = 0; i < 8; ++i)
    {
        auto& k = knobs[(size_t) i];
        addAndMakeVisible (k);
        k.setLookAndFeel (&knobLnf);
        k.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        k.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        k.setRange (kd[i].lo, kd[i].hi, kd[i].step);
        if (kd[i].mid > 0.0) k.setSkewFactorFromMidPoint (kd[i].mid);
        k.setRotaryParameters (juce::MathConstants<float>::pi * 1.25f, juce::MathConstants<float>::pi * 2.75f, true);
        k.setDoubleClickReturnValue (true, kd[i].def);
        k.setTextValueSuffix (kd[i].suffix);
        k.setPopupDisplayEnabled (true, true, this);
        k.getProperties().set ("bipolar", kd[i].bipolar);
        k.onValueChange = [this, i] { onKnob (i); };
    }

    // ---- Mid / Side por separado (se pueden activar uno u otro; ambos apagados = estereo)
    midBtn.onClick = [this]
    {
        if (midBtn.getToggleState()) sideBtn.setToggleState (false, juce::dontSendNotification);
        const int t = panels->selected;
        proc.pads[(size_t) t].mode = midBtn.getToggleState() ? 1 : 0;
        proc.renderPad (t);
    };
    sideBtn.onClick = [this]
    {
        if (sideBtn.getToggleState()) midBtn.setToggleState (false, juce::dontSendNotification);
        const int t = panels->selected;
        proc.pads[(size_t) t].mode = sideBtn.getToggleState() ? 2 : 0;
        proc.renderPad (t);
    };

    // ---- mapa MIDI: edicion, play desde el punto elegido, BPM, patrones, desplazamiento
    pencil.onClick = [this] { panels->editMode = pencil.getToggleState(); panels->repaint(); };
    play.onClick = [this]
    {
        if (proc.isPreviewing()) proc.stopPreview(); else proc.startPreview (panels->startSec);
        lastPlaying = ! proc.isPreviewing();   // fuerza el refresco del texto en el siguiente tick
    };
    halve.onClick = [this] { proc.bpm = proc.bpm.load() * 0.5; panels->viewStartBeat = 0.0; restartPreviewIfPlaying(); panels->repaint(); };
    dbl.onClick   = [this] { proc.bpm = proc.bpm.load() * 2.0; panels->viewStartBeat = 0.0; restartPreviewIfPlaying(); panels->repaint(); };

    auto scroll = [this] (double deltaBeats)
    {
        auto k = proc.getKit();
        const double total = k != nullptr ? k->lengthSec * proc.bpm.load() / 60.0 : 0.0;
        panels->viewStartBeat = juce::jlimit (0.0, std::max (0.0, total - 1.0), panels->viewStartBeat + deltaBeats);
        panels->repaint();
    };
    prevPat.onClick    = [scroll] { scroll (-8.0); };
    nextPat.onClick    = [scroll] { scroll (8.0); };
    leftArrow.onClick  = [scroll] { scroll (-4.0); };
    rightArrow.onClick = [scroll] { scroll (4.0); };

    // ---- exportar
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
        const int t = panels->selected;
        if (proc.getRendered (t) == nullptr) return;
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

    // ---- Clear + botones de cabecera mas pequenos y equilibrados
    for (auto* b : { &browse, &reclone, &clearBtn }) b->setLookAndFeel (&smallLnf);
    clearBtn.onClick = [this]
    {
        proc.clear();                 // cancela el analisis y borra track, one-shots, banco, MIDI y selecciones
        panels->reset();
        pencil.setToggleState (false, juce::dontSendNotification);
        play.setButtonText ("Play");
        lastPlaying = false;
        lastVersion = -1;
        syncKnobs();
        panels->repaint();
    };

    // ---- selector del banco de 40 sonidos (dentro de la ventana del one-shot)
    catBox.addItem ("Todos", 1);
    catBox.addItem ("Kick", 2);
    catBox.addItem ("Snare", 3);
    catBox.addItem ("Clap", 4);
    catBox.addItem ("Hat", 5);
    catBox.addItem ("Conga", 6);
    catBox.addItem ("Bongo", 7);
    catBox.setSelectedId (2, juce::dontSendNotification);
    catBox.onChange = [this] { panels->repaint(); };
    prevPreset.onClick = [this] { stepPreset (-1); };
    nextPreset.onClick = [this] { stepPreset (1); };
    origBtn.onClick    = [this] { proc.clearPreset (panels->selected); panels->repaint(); };
    applyBtn.onClick   = [this] { proc.applyAudition (panels->selected); panels->repaint(); };
    for (auto* b : { &prevPreset, &nextPreset, &origBtn, &applyBtn }) b->setLookAndFeel (&tinyLnf);
    catBox.setLookAndFeel (&tinyLnf);

    setSize (1000, 700);
    syncKnobs();
    startTimerHz (30);
}

DrumClonerEditor::~DrumClonerEditor()
{
    stopTimer();
    for (auto& k : knobs) k.setLookAndFeel (nullptr);
    for (auto* b : { &browse, &reclone, &clearBtn }) b->setLookAndFeel (nullptr);
    for (auto* b : { &prevPreset, &nextPreset, &origBtn, &applyBtn }) b->setLookAndFeel (nullptr);
    catBox.setLookAndFeel (nullptr);
}

void DrumClonerEditor::resized()
{
    backdrop->setBounds (getLocalBounds());
    panels->setBounds (getLocalBounds());
    playhead->setBounds (midiGrid());

    // cabecera
    browse.setBounds (250, 24, 64, 28);      // los tres botones: mismo tamano y separacion de 6 px
    reclone.setBounds (320, 24, 64, 28);
    clearBtn.setBounds (390, 24, 64, 28);
    quant.setBounds (470, 22, 140, 32);
    outSlider.setBounds (702, 16, 206, 22);      // OUT arriba...

    // fuente
    sens.setBounds (702, 40, 154, 22);           // ...y SENSITIVITY justo debajo

    // detalle
    midBtn.setBounds (kDetail.getRight() - 76, kDetail.getY() + 9, 28, 24);
    sideBtn.setBounds (kDetail.getRight() - 44, kDetail.getY() + 9, 28, 24);
    for (int i = 0; i < 8; ++i) knobs[(size_t) i].setBounds (knobRect (i));
    exportWav.setBounds (kDetail.getX() + 16, kDetail.getBottom() - 36, 100, 24);
    exportAll.setBounds (kDetail.getX() + 124, kDetail.getBottom() - 36, 100, 24);

    // selector de presets (banco de 40 sonidos)
    // selector de sonidos recomendados: esquina superior derecha, a la izquierda de M y S
    prevPreset.setBounds (kDetail.getX() + 106, kDetail.getY() + 9, 18, 24);
    nextPreset.setBounds (kDetail.getX() + 200, kDetail.getY() + 9, 18, 24);
    catBox.setBounds (kDetail.getX() + 221, kDetail.getY() + 9, 70, 24);
    origBtn.setBounds (kDetail.getX() + 294, kDetail.getY() + 9, 50, 24);
    applyBtn.setBounds (kDetail.getX() + 347, kDetail.getY() + 9, 38, 24);

    // mapa MIDI
    pencil.setBounds (kMidi.getX() + 10, kMidi.getY() + 6, 52, 24);
    play.setBounds (kMidi.getX() + 68, kMidi.getY() + 6, 56, 24);
    halve.setBounds (kMidi.getX() + 230, kMidi.getY() + 6, 36, 24);
    dbl.setBounds (kMidi.getX() + 270, kMidi.getY() + 6, 36, 24);
    prevPat.setBounds (kMidi.getX() + 338, kMidi.getY() + 6, 28, 24);
    nextPat.setBounds (kMidi.getX() + 568, kMidi.getY() + 6, 28, 24);
    exportMidi.setBounds (kMidi.getX() + 636, kMidi.getY() + 6, 100, 24);
    leftArrow.setBounds (kMidi.getX() + 8, kMidi.getY() + 38, 26, 66);
    rightArrow.setBounds (kMidi.getRight() - 34, kMidi.getY() + 38, 26, 66);
}

bool DrumClonerEditor::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (auto& f : files)
        if (juce::File (f).hasFileExtension ("wav;aif;aiff;flac;mp3;ogg;m4a")) return true;
    return false;
}

void DrumClonerEditor::filesDropped (const juce::StringArray& files, int, int)
{
    if (files.size() > 0) { panels->startSec = 0.0; panels->viewStartBeat = 0.0; proc.loadFile (juce::File (files[0])); }
}

void DrumClonerEditor::restartPreviewIfPlaying()
{
    if (proc.isPreviewing()) proc.startPreview (panels->startSec);
}

// Lleva las perillas y los botones M/S a los valores del elemento seleccionado
void DrumClonerEditor::syncKnobs()
{
    const int t = panels->selected;
    const auto& p = proc.pads[(size_t) t];
    const auto c = dc::drumColour (t);
    const double v[8] = { (double) p.clean.load(), (double) p.gain.load(), (double) p.pan.load(), (double) p.tune.load(),
                          (double) p.attack.load(), (double) p.fade.load(), (double) p.hp.load(), (double) p.lp.load() };
    for (int i = 0; i < 8; ++i)
    {
        knobs[(size_t) i].setValue (v[i], juce::dontSendNotification);
        knobs[(size_t) i].setColour (juce::Slider::rotarySliderFillColourId, c);
        knobs[(size_t) i].repaint();
    }
    midBtn.setToggleState (p.mode.load() == 1, juce::dontSendNotification);
    sideBtn.setToggleState (p.mode.load() == 2, juce::dontSendNotification);
    static const int catId[] = { 2, 3, 4, 5, 5, 6 };       // Kick, Snare, Clap, Hat, Open Hat, Perc
    catBox.setSelectedId (catId[t], juce::dontSendNotification);
}

void DrumClonerEditor::onKnob (int i)
{
    const int t = panels->selected;
    auto& p = proc.pads[(size_t) t];
    const float v = (float) knobs[(size_t) i].getValue();
    switch (i)
    {
        case 0: p.clean = v; break;
        case 1: p.gain = v; break;
        case 2: p.pan = v; break;
        case 3: p.tune = v; break;
        case 4: p.attack = v; break;
        case 5: p.fade = v; break;
        case 6: p.hp = v; break;
        default: p.lp = v; break;
    }
    proc.renderPad (t);
}

void DrumClonerEditor::timerCallback()
{
    const int v = proc.uiVersion.load();
    if (v != lastVersion)
    {
        lastVersion = v;
        if (auto k = proc.getKit())
            if (proc.getRendered (panels->selected) == nullptr)
                for (int t = 0; t < dc::NumTypes; ++t)
                    if (proc.getRendered (t) != nullptr) { panels->select (t); break; }
        panels->repaint();
    }

    const bool playing = proc.isPreviewing();
    if (playing != lastPlaying)
    {
        lastPlaying = playing;
        play.setButtonText (playing ? "Stop" : "Play");
        playhead->repaint();
    }
    if (playing)
    {
        // la ventana del mapa MIDI sigue al cursor
        const double beat = proc.seqTimeUi.load() * std::max (30.0, proc.bpm.load()) / 60.0;
        const double vs = std::floor (beat / kViewBeats) * kViewBeats;
        if (std::abs (vs - panels->viewStartBeat) > 0.01) { panels->viewStartBeat = vs; panels->repaint(); }
        playhead->repaint();
    }

    if (isShowing()) backdrop->repaint();
}

// Lista de presets del banco, filtrada por categoria y ordenada de mas a menos parecido al sonido del pad
std::vector<int> DrumClonerEditor::presetList()
{
    std::vector<int> list;
    auto k = proc.getKit();
    if (k == nullptr) return list;
    const int id = catBox.getSelectedId();                  // 1 = todos, 2.. = categoria
    const auto& target = k->timbre[(size_t) panels->selected];
    std::vector<float> sim (k->presets.size(), 0.0f);
    for (int i = 0; i < (int) k->presets.size(); ++i)
    {
        const auto& p = k->presets[(size_t) i];
        if (id >= 2 && p.cat != id - 2) continue;
        sim[(size_t) i] = target.valid ? dc::cosine (p.timbre.emb, target.emb) : p.sim;
        list.push_back (i);
    }
    std::stable_sort (list.begin(), list.end(), [&] (int a, int b) { return sim[(size_t) a] > sim[(size_t) b]; });
    return list;
}

// Anterior / siguiente: cambia la onda al instante y lo reproduce para compararlo con el original
void DrumClonerEditor::stepPreset (int dir)
{
    const auto list = presetList();
    if (list.empty()) return;
    const int t = panels->selected;
    int cur = proc.getAudition (t);
    if (cur < 0) cur = proc.getApplied (t);
    int pos = -1;
    for (int i = 0; i < (int) list.size(); ++i) if (list[(size_t) i] == cur) pos = i;
    const int n = (int) list.size();
    pos = pos < 0 ? (dir > 0 ? 0 : n - 1) : (pos + dir + n) % n;
    proc.setAudition (t, list[(size_t) pos]);

    const int note = dc::drumNote (t);
    proc.keyState.noteOn (1, note, 1.0f);
    auto* p = &proc;
    juce::Timer::callAfterDelay (400, [p, note] { p->keyState.noteOff (1, note, 0.0f); });
    panels->repaint();
}
