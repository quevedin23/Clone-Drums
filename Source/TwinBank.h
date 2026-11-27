#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <numeric>
#include <vector>
#include "DrumTypes.h"
#include "Config.h"

// =============================================================================
//  BANCO DE SONIDOS "GEMELOS"
//  1) describe(): huella timbrica de un sonido (altura, caida de tono, duracion, brillo,
//     pegada, ruido y energia por bandas) convertida en un vector (embedding) normalizado.
//  2) buildBank(): a partir de la huella de los sonidos del track fabrica candidatos
//     limpios con sintesis (kicks, snares, claps, hats, congas, bongos), los puntua por
//     parecido (coseno) con el original y se queda con los 40 mejores.
//  Es sintesis por analisis-resintesis (DSP): no usa modelos de IA entrenados.
// =============================================================================
namespace dc
{
enum Cat { CatKick = 0, CatSnare, CatClap, CatHat, CatConga, CatBongo, NumCats };
inline const char* catName (int c) { static const char* n[] = { "Kick", "Snare", "Clap", "Hat", "Conga", "Bongo" }; return n[c]; }

struct Timbre
{
    bool valid = false;
    float pitchEnd = 60.0f, pitchStart = 150.0f, decayMs = 200.0f, centroid = 2500.0f, flatness = 0.3f, punch = 0.4f, bright = 0.2f;
    std::vector<float> emb;   // vector unitario
};

struct Preset
{
    int cat = 0;
    bool open = false;        // hat abierto
    juce::String name;
    juce::AudioBuffer<float> audio;
    Timbre timbre;
    float sim = 0.0f;         // parecido con el sonido del track de su categoria
};

inline float cosine (const std::vector<float>& a, const std::vector<float>& b)
{
    float s = 0.0f;
    const size_t n = std::min (a.size(), b.size());
    for (size_t i = 0; i < n; ++i) s += a[i] * b[i];
    return s;
}

namespace tb
{
inline std::vector<float> spectrum (const std::vector<float>& x, int start, int len, int order)
{
    const int N = 1 << order;
    juce::dsp::FFT fft (order);
    juce::dsp::WindowingFunction<float> win ((size_t) N, juce::dsp::WindowingFunction<float>::hann);
    std::vector<float> buf ((size_t) 2 * N, 0.0f);
    const int n = (int) x.size();
    for (int i = 0; i < std::min (len, N); ++i)
    {
        const int s = start + i;
        if (s >= 0 && s < n) buf[(size_t) i] = x[(size_t) s];
    }
    win.multiplyWithWindowingTable (buf.data(), (size_t) N);
    fft.performFrequencyOnlyForwardTransform (buf.data());
    buf.resize ((size_t) N / 2 + 1);
    return buf;
}
} // namespace tb

// Huella timbrica de un sonido
inline Timbre describe (const juce::AudioBuffer<float>& b, double sr)
{
    Timbre t;
    const int n = b.getNumSamples();
    if (n < 256) return t;

    std::vector<float> x ((size_t) n);
    const int c1 = b.getNumChannels() > 1 ? 1 : 0;
    for (int i = 0; i < n; ++i) x[(size_t) i] = 0.5f * (b.getSample (0, i) + b.getSample (c1, i));

    // envolvente (bloques de 2 ms) y tiempo de caida hasta -30 dB
    const int blk = std::max (8, (int) (0.002 * sr));
    std::vector<float> env;
    for (int s = 0; s + blk <= n; s += blk)
    {
        double e = 0;
        for (int i = 0; i < blk; ++i) e += (double) x[(size_t) (s + i)] * x[(size_t) (s + i)];
        env.push_back ((float) std::sqrt (e / blk));
    }
    if (env.size() < 4) return t;
    size_t pk = 0;
    for (size_t i = 1; i < env.size(); ++i) if (env[i] > env[pk]) pk = i;
    size_t d = pk;
    while (d < env.size() && env[d] > 0.03f * env[pk]) ++d;
    t.decayMs = std::max (5.0f, (float) (d - pk) * (float) blk * 1000.0f / (float) sr);

    // pegada: energia de los primeros 10 ms sobre la total
    const int n10 = std::min (n, (int) (0.010 * sr));
    double e10 = 0, eAll = 1.0e-12;
    for (int i = 0; i < n; ++i) { const double v = (double) x[(size_t) i] * x[(size_t) i]; eAll += v; if (i < n10) e10 += v; }
    t.punch = (float) (e10 / eAll);

    // espectro global: bandas, centroide, planitud
    const auto sp = tb::spectrum (x, 0, 4096, 12);
    const double binHz = sr / 4096.0;
    static const double edges[] = { 40, 120, 300, 700, 1500, 3000, 6000, 10000, 18000 };
    std::array<double, 8> bands {};
    double tot = 1.0e-12, cen = 0, lg = 0, am = 0;
    int cnt = 0;
    for (size_t k = 1; k < sp.size(); ++k)
    {
        const double f = (double) k * binHz, e = (double) sp[k] * sp[k];
        tot += e;
        cen += f * e;
        if (f >= 100.0 && f <= 16000.0) { lg += std::log (e + 1.0e-12); am += e; ++cnt; }
        for (int q = 0; q < 8; ++q) if (f >= edges[q] && f < edges[q + 1]) bands[(size_t) q] += e;
    }
    t.centroid = (float) (cen / tot);
    t.flatness = cnt > 0 ? (float) juce::jlimit (0.0, 1.0, std::exp (lg / cnt) / (am / cnt + 1.0e-12)) : 0.0f;
    double hi = 0;
    for (int q = 5; q < 8; ++q) hi += bands[(size_t) q];
    t.bright = (float) (hi / tot);

    // altura final (40-140 ms) e inicial (primeros 25 ms)
    auto peakHz = [&] (int start, int len, int order, double lo, double hiHz)
    {
        const auto s = tb::spectrum (x, start, len, order);
        const double bh = sr / (double) (1 << order);
        int best = -1;
        float bv = 0.0f;
        for (size_t k = 1; k < s.size(); ++k)
        {
            const double f = (double) k * bh;
            if (f >= lo && f <= hiHz && s[k] > bv) { bv = s[k]; best = (int) k; }
        }
        return best < 0 ? 0.0 : (double) best * bh;
    };
    const double pe = peakHz ((int) (0.040 * sr), (int) (0.100 * sr), 12, 30.0, 400.0);
    const double ps = peakHz (0, (int) (0.025 * sr), 11, 30.0, 600.0);
    t.pitchEnd = pe > 0.0 ? (float) pe : 80.0f;
    t.pitchStart = ps > pe ? (float) ps : t.pitchEnd * 1.5f;

    // embedding: 8 bandas + 5 descriptores, normalizado
    t.emb.clear();
    for (int q = 0; q < 8; ++q) t.emb.push_back (std::log1p (60.0f * (float) (bands[(size_t) q] / tot)));
    t.emb.push_back (std::min (1.0f, t.centroid / 8000.0f));
    t.emb.push_back (t.flatness);
    t.emb.push_back (1.0f - std::exp (-t.decayMs / 200.0f));
    t.emb.push_back (std::min (1.0f, t.punch * 2.0f));
    t.emb.push_back (std::min (1.0f, t.pitchEnd / 200.0f));
    double nrm = 0;
    for (float v : t.emb) nrm += (double) v * v;
    nrm = std::sqrt (nrm);
    if (nrm > 1.0e-9) for (auto& v : t.emb) v = (float) (v / nrm);
    t.valid = true;
    return t;
}

namespace tb
{
// Sintetizador de percusion (cada metodo devuelve una muestra mono sin normalizar)
struct Synth
{
    Synth (double sampleRate, int seed) : sr (sampleRate), rnd (seed) {}

    double sr;
    juce::Random rnd;

    float noise() { return rnd.nextFloat() * 2.0f - 1.0f; }
    float rr (float a, float b) { return a + (b - a) * rnd.nextFloat(); }

    void hp (std::vector<float>& x, double fc, int passes = 1) const
    {
        for (int p = 0; p < passes; ++p)
        {
            juce::IIRFilter f;
            f.setCoefficients (juce::IIRCoefficients::makeHighPass (sr, fc));
            f.processSamples (x.data(), (int) x.size());
        }
    }
    void lp (std::vector<float>& x, double fc, int passes = 1) const
    {
        for (int p = 0; p < passes; ++p)
        {
            juce::IIRFilter f;
            f.setCoefficients (juce::IIRCoefficients::makeLowPass (sr, fc));
            f.processSamples (x.data(), (int) x.size());
        }
    }

    // normaliza a 0.9, entrada y salida suaves, estereo
    juce::AudioBuffer<float> finish (std::vector<float>& y) const
    {
        const int n = (int) y.size();
        const int fi = std::max (8, (int) (0.002 * sr)), fo = std::min (n / 3, (int) (0.006 * sr));
        for (int i = 0; i < std::min (fi, n); ++i) y[(size_t) i] *= (float) i / (float) fi;
        for (int i = 0; i < fo; ++i) y[(size_t) (n - 1 - i)] *= (float) i / (float) std::max (1, fo);
        float pk = 1.0e-9f;
        for (float v : y) pk = std::max (pk, std::abs (v));
        juce::AudioBuffer<float> b (2, n);
        for (int i = 0; i < n; ++i)
        {
            const float v = y[(size_t) i] * 0.9f / pk;
            b.setSample (0, i, v);
            b.setSample (1, i, v);
        }
        return b;
    }

    std::vector<float> kick (float fEnd, float fStart, float decayMs, float click, float drive)
    {
        const int n = (int) (sr * std::clamp (decayMs * 3.0f, 150.0f, 700.0f) / 1000.0);
        std::vector<float> y ((size_t) n);
        const double tauA = (double) decayMs / 3000.0, tauP = 0.010 + 0.008 * (double) (fStart / fEnd);
        double ph = 0.0;
        for (int i = 0; i < n; ++i)
        {
            const double t = (double) i / sr;
            const double f = (double) fEnd + (double) (fStart - fEnd) * std::exp (-t / tauP);
            ph += 2.0 * juce::MathConstants<double>::pi * f / sr;
            y[(size_t) i] = (float) (std::sin (ph) * std::exp (-t / tauA));
        }
        if (drive > 0.0f) for (auto& v : y) v = std::tanh (v * (1.0f + 4.0f * drive));
        const int nc = std::max (8, (int) (0.004 * sr));
        std::vector<float> c ((size_t) nc);
        for (int i = 0; i < nc; ++i) { const float e = 1.0f - (float) i / (float) nc; c[(size_t) i] = noise() * e * e; }
        hp (c, 1500.0);
        for (int i = 0; i < nc && i < n; ++i) y[(size_t) i] += click * c[(size_t) i];
        return y;
    }

    std::vector<float> snare (float tone, float toneDecayMs, float noiseDecayMs, float noiseMix, float hpHz, float lpHz)
    {
        const int n = (int) (sr * std::clamp (std::max (toneDecayMs, noiseDecayMs) * 3.0f, 150.0f, 500.0f) / 1000.0);
        std::vector<float> body ((size_t) n), nz ((size_t) n), y ((size_t) n);
        const double pi2 = 2.0 * juce::MathConstants<double>::pi;
        double p1 = 0.0, p2 = 0.0;
        for (int i = 0; i < n; ++i)
        {
            const double t = (double) i / sr, f = (double) tone * (1.0 + 0.25 * std::exp (-t / 0.010));
            p1 += pi2 * f / sr;
            p2 += pi2 * f * 1.62 / sr;
            body[(size_t) i] = (float) ((std::sin (p1) + 0.4 * std::sin (p2)) * std::exp (-t / ((double) toneDecayMs / 3000.0)));
            nz[(size_t) i] = noise() * (float) std::exp (-t / ((double) noiseDecayMs / 3000.0));
        }
        hp (nz, hpHz);
        lp (nz, lpHz);
        for (int i = 0; i < n; ++i) y[(size_t) i] = body[(size_t) i] * (1.0f - noiseMix) + nz[(size_t) i] * noiseMix * 1.8f;
        return y;
    }

    std::vector<float> clap (float lo, float hi, float tailMs)
    {
        const int n = (int) (sr * std::clamp (tailMs * 3.0f + 60.0f, 150.0f, 500.0f) / 1000.0);
        std::vector<float> y ((size_t) n);
        static const double burst[] = { 0.0, 0.0105, 0.0215 };
        const double tailStart = 0.034;
        for (int i = 0; i < n; ++i)
        {
            const double t = (double) i / sr;
            double env = 0.0;
            for (double bt : burst) if (t >= bt) env += std::exp (-(t - bt) / 0.0035);
            if (t >= tailStart) env += 0.9 * std::exp (-(t - tailStart) / ((double) tailMs / 3000.0));
            y[(size_t) i] = noise() * (float) std::min (1.0, env);
        }
        hp (y, lo, 2);
        lp (y, hi, 2);
        return y;
    }

    std::vector<float> hat (float decayMs, float hpHz, float noiseMix)
    {
        const int n = (int) (sr * std::clamp (decayMs * 4.0f, 60.0f, 600.0f) / 1000.0);
        static const double fs[] = { 205.3, 304.4, 369.6, 522.7, 540.0, 800.0 };
        const double mult = (double) rr (1.0f, 1.6f);
        std::vector<float> y ((size_t) n);
        for (int i = 0; i < n; ++i)
        {
            const double t = (double) i / sr;
            double m = 0.0;
            for (double f : fs) m += std::fmod (t * f * mult, 1.0) < 0.5 ? 1.0 : -1.0;
            m /= 6.0;
            y[(size_t) i] = (float) ((m * (1.0 - (double) noiseMix) + (double) noise() * (double) noiseMix)
                                     * std::exp (-t / ((double) decayMs / 3000.0)));
        }
        hp (y, hpHz, 2);
        return y;
    }

    // conga / bongo: tono con caida de altura + golpe seco (slap)
    std::vector<float> tone (float f0, float decayMs, float slap, float drop, float harm)
    {
        const int n = (int) (sr * std::clamp (decayMs * 3.0f, 100.0f, 600.0f) / 1000.0);
        std::vector<float> y ((size_t) n);
        const double pi2 = 2.0 * juce::MathConstants<double>::pi;
        double p1 = 0.0, p2 = 0.0;
        for (int i = 0; i < n; ++i)
        {
            const double t = (double) i / sr, f = (double) f0 * (1.0 + (double) drop * std::exp (-t / 0.012));
            p1 += pi2 * f / sr;
            p2 += pi2 * f * 2.3 / sr;
            y[(size_t) i] = (float) ((std::sin (p1) + (double) harm * std::sin (p2)) * std::exp (-t / ((double) decayMs / 3000.0)));
        }
        const int ns = std::max (8, (int) (0.006 * sr));
        std::vector<float> s ((size_t) ns);
        for (int i = 0; i < ns; ++i) { const float e = 1.0f - (float) i / (float) ns; s[(size_t) i] = noise() * e * e; }
        hp (s, 1200.0);
        lp (s, 4500.0);
        for (int i = 0; i < ns && i < n; ++i) y[(size_t) i] += slap * s[(size_t) i];
        return y;
    }

    // un candidato de la categoria pedida, con parametros sorteados alrededor de la huella del track
    juce::AudioBuffer<float> make (int cat, bool open, const Timbre& tg)
    {
        const bool v = tg.valid;
        const float k = v ? std::clamp (tg.centroid / 1500.0f, 0.8f, 1.3f) : 1.0f;
        std::vector<float> y;
        switch (cat)
        {
            case CatKick:
            {
                const float fEnd = std::clamp ((v ? tg.pitchEnd : 55.0f) * rr (0.85f, 1.2f), 36.0f, 95.0f);
                const float ratio = std::clamp ((v ? tg.pitchStart / std::max (1.0f, tg.pitchEnd) : 2.6f) * rr (0.8f, 1.25f), 1.4f, 5.0f);
                const float decay = std::clamp ((v ? tg.decayMs : 260.0f) * rr (0.7f, 1.3f), 120.0f, 650.0f);
                const float click = std::min (1.0f, rr (0.0f, 0.8f) * (0.3f + (v ? tg.bright * 3.0f : 0.4f)));
                y = kick (fEnd, fEnd * ratio, decay, click, rr (0.0f, 0.9f));
                break;
            }
            case CatSnare:
            {
                const float nd = std::clamp ((v ? tg.decayMs : 180.0f) * rr (0.6f, 1.2f), 90.0f, 320.0f);
                const float mix = std::clamp (0.35f + (v ? tg.bright * 0.8f : 0.2f) + rr (-0.15f, 0.15f), 0.3f, 0.9f);
                y = snare (rr (165.0f, 250.0f), rr (50.0f, 110.0f), nd, mix, rr (250.0f, 900.0f),
                           std::clamp ((v ? tg.centroid : 3000.0f) * rr (1.6f, 2.8f), 5000.0f, 14000.0f));
                break;
            }
            case CatClap:
            {
                const float c = v ? tg.centroid : 2200.0f;
                y = clap (std::clamp (c * rr (0.35f, 0.6f), 500.0f, 1800.0f), std::clamp (c * rr (1.5f, 2.6f), 3000.0f, 9000.0f),
                          std::clamp ((v ? tg.decayMs : 200.0f) * rr (0.6f, 1.2f), 90.0f, 320.0f));
                break;
            }
            case CatHat:
            {
                const float dec = open ? std::clamp ((v ? tg.decayMs : 300.0f) * rr (0.7f, 1.3f), 140.0f, 450.0f)
                                       : std::clamp ((v ? tg.decayMs : 40.0f) * rr (0.7f, 1.3f), 18.0f, 90.0f);
                y = hat (dec, std::clamp ((v ? tg.centroid : 9000.0f) * rr (0.5f, 0.9f), 5000.0f, 9500.0f), rr (0.25f, 0.7f));
                break;
            }
            case CatConga:
                y = tone (rr (280.0f, 380.0f) * k, rr (120.0f, 260.0f), rr (0.1f, 0.7f), rr (0.05f, 0.2f), rr (0.05f, 0.3f));
                break;
            default:
                y = tone (rr (380.0f, 620.0f) * k, rr (70.0f, 150.0f), rr (0.1f, 0.7f), rr (0.05f, 0.2f), rr (0.05f, 0.3f));
                break;
        }
        return finish (y);
    }
};
} // namespace tb

// Fabrica los candidatos, los puntua por parecido con el sonido del track y se queda con los mejores.
// `track` se indexa por DrumType (huella de cada elemento detectado; si no hay, se usan valores genericos).
inline std::vector<Preset> buildBank (const std::array<Timbre, NumTypes>& track, double sr, const Config& cfg,
                                      const std::function<bool()>& cancelled)
{
    std::vector<Preset> out;
    int seed = 1000;

    auto make = [&] (int cat, bool open, const Timbre& target, int quota)
    {
        if (quota <= 0) return;
        std::vector<Preset> pool;
        const int total = quota * std::max (1, cfg.poolFactor);
        for (int i = 0; i < total; ++i)
        {
            if (cancelled()) return;
            tb::Synth s (sr, seed++);
            Preset p;
            p.cat = cat;
            p.open = open;
            p.audio = s.make (cat, open, target);
            p.timbre = describe (p.audio, sr);
            p.sim = target.valid ? cosine (p.timbre.emb, target.emb) : 0.0f;
            pool.push_back (std::move (p));
        }
        std::vector<size_t> order (pool.size());
        std::iota (order.begin(), order.end(), (size_t) 0);
        std::stable_sort (order.begin(), order.end(), [&] (size_t a, size_t b) { return pool[a].sim > pool[b].sim; });

        std::vector<size_t> chosen;
        for (size_t idx : order)
        {
            bool dup = false;
            for (size_t c : chosen) if (cosine (pool[idx].timbre.emb, pool[c].timbre.emb) > 0.9995f) { dup = true; break; }
            if (! dup) chosen.push_back (idx);
            if ((int) chosen.size() >= quota) break;
        }
        int n = 1;
        for (size_t idx : chosen)
        {
            pool[idx].name = juce::String (catName (cat)) + (open ? " Open " : " ") + juce::String (n++).paddedLeft ('0', 2);
            out.push_back (std::move (pool[idx]));
        }
    };

    make (CatKick,  false, track[Kick],  cfg.quotaKick);
    make (CatSnare, false, track[Snare], cfg.quotaSnare);
    make (CatClap,  false, track[Clap],  cfg.quotaClap);
    make (CatHat,   false, track[Hat],   cfg.quotaHat - cfg.quotaHatOpen);
    make (CatHat,   true,  track[OpenHat].valid ? track[OpenHat] : track[Hat], cfg.quotaHatOpen);
    make (CatConga, false, track[Perc],  cfg.quotaConga);
    make (CatBongo, false, track[Perc],  cfg.quotaBongo);
    return out;
}
} // namespace dc
