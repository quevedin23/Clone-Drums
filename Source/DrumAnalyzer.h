#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <memory>
#include <vector>

namespace dc
{
enum DrumType { Kick = 0, Snare, Clap, Hat, OpenHat, Perc, NumTypes };

inline const char* drumName (int t)  { static const char* n[] = { "Kick", "Snare", "Clap", "Hat", "Open Hat", "Perc" }; return n[t]; }
inline const char* noteName (int t)  { static const char* n[] = { "C1", "D1", "D#1", "F#1", "A#1", "A1" }; return n[t]; }
inline int drumNote (int t)          { static const int n[] = { 36, 38, 39, 42, 46, 45 }; return n[t]; }
inline juce::Colour drumColour (int t)
{
    static const juce::uint32 c[] = { 0xffff6b35, 0xfff5b83d, 0xffff4fa3, 0xff2fd0e8, 0xff5b7cfa, 0xff4cd98a };
    return juce::Colour (c[t]);
}

struct Hit { double time = 0; int type = 0; float strength = 0; };

struct OneShot
{
    bool valid = false;
    juce::AudioBuffer<float> audio;
};

struct Kit
{
    double sampleRate = 44100.0, lengthSec = 0.0, bpm = 120.0;
    juce::String name;
    std::vector<float> thumb;            // pares min/max (1600 columnas) de la fuente
    std::vector<Hit> hits;               // todos los golpes detectados, ordenados por tiempo
    std::array<OneShot, NumTypes> shots; // un one-shot por elemento

    int count (int t) const { int n = 0; for (auto& h : hits) n += (h.type == t); return n; }
};

//==============================================================================
// Analiza un archivo de audio: separa la parte percusiva (HPSS), detecta golpes,
// los clasifica, estima el tempo y extrae un one-shot por elemento.
// Corre en un hilo de fondo. `cancelled` permite abortar si llega otra petición.
inline std::shared_ptr<Kit> analyse (const juce::File& file, juce::AudioFormatManager& fm, float sens,
                                     const std::function<bool()>& cancelled)
{
    std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (file));
    if (reader == nullptr || reader->lengthInSamples < 8192)
        return nullptr;

    auto kit = std::make_shared<Kit>();
    const double sr = reader->sampleRate;
    const int len = (int) std::min<juce::int64> (reader->lengthInSamples, (juce::int64) (sr * 90.0)); // max 90 s
    kit->sampleRate = sr;
    kit->lengthSec = len / sr;
    kit->name = file.getFileName();

    juce::AudioBuffer<float> audio (2, len);
    reader->read (&audio, 0, len, 0, true, true);
    if (reader->numChannels < 2)
        audio.copyFrom (1, 0, audio, 0, 0, len);

    std::vector<float> mono ((size_t) len);
    for (int i = 0; i < len; ++i)
        mono[(size_t) i] = 0.5f * (audio.getSample (0, i) + audio.getSample (1, i));

    // ---- miniatura de la onda de la fuente
    const int cols = 1600;
    kit->thumb.assign ((size_t) cols * 2, 0.0f);
    float peak = 1.0e-6f;
    for (int c = 0; c < cols; ++c)
    {
        const int s0 = (int) ((juce::int64) c * len / cols);
        const int s1 = std::max (s0 + 1, (int) ((juce::int64) (c + 1) * len / cols));
        float mn = 0, mx = 0;
        for (int i = s0; i < s1 && i < len; ++i) { mn = std::min (mn, mono[(size_t) i]); mx = std::max (mx, mono[(size_t) i]); }
        kit->thumb[(size_t) c * 2] = mn;
        kit->thumb[(size_t) c * 2 + 1] = mx;
        peak = std::max ({ peak, -mn, mx });
    }
    for (auto& v : kit->thumb) v /= peak;

    // ---- STFT (magnitud)
    constexpr int order = 10, N = 1 << order, hop = 256, B = N / 2 + 1;
    const int frames = (len - N) / hop + 1;
    auto at = [&] (int f, int k) { return (size_t) f * (size_t) B + (size_t) k; };

    juce::dsp::FFT fft (order);
    juce::dsp::WindowingFunction<float> window ((size_t) N, juce::dsp::WindowingFunction<float>::hann);
    std::vector<float> mag ((size_t) frames * (size_t) B), buf ((size_t) 2 * N);

    for (int f = 0; f < frames; ++f)
    {
        if (cancelled()) return nullptr;
        std::fill (buf.begin(), buf.end(), 0.0f);
        std::copy (mono.begin() + f * hop, mono.begin() + f * hop + N, buf.begin());
        window.multiplyWithWindowingTable (buf.data(), (size_t) N);
        fft.performFrequencyOnlyForwardTransform (buf.data());
        std::copy (buf.begin(), buf.begin() + B, mag.begin() + (std::ptrdiff_t) at (f, 0));
    }

    // ---- HPSS: mediana en frecuencia (percusivo) vs mediana en tiempo (armonico) -> mascara suave
    constexpr int W = 8;
    std::vector<float> S (mag.size()), tmp ((size_t) 2 * W + 1);
    auto median = [&] (int n) { std::nth_element (tmp.begin(), tmp.begin() + n / 2, tmp.begin() + n); return tmp[(size_t) (n / 2)]; };

    for (int f = 0; f < frames; ++f)
    {
        if (cancelled()) return nullptr;
        for (int k = 0; k < B; ++k)
        {
            int n = 0;
            for (int j = std::max (0, k - W); j <= std::min (B - 1, k + W); ++j) tmp[(size_t) n++] = mag[at (f, j)];
            const float mp = median (n);
            n = 0;
            for (int j = std::max (0, f - W); j <= std::min (frames - 1, f + W); ++j) tmp[(size_t) n++] = mag[at (j, k)];
            const float mh = median (n);
            const float p = mp * mp, h = mh * mh;
            S[at (f, k)] = mag[at (f, k)] * (p / (p + h + 1.0e-9f));
        }
    }

    // ---- funcion de onset (flujo espectral positivo sobre el espectro percusivo)
    std::vector<float> env ((size_t) frames, 0.0f);
    float envMax = 1.0e-9f;
    for (int f = 1; f < frames; ++f)
    {
        float sum = 0;
        for (int k = 0; k < B; ++k)
        {
            const float d = std::log1p (100.0f * S[at (f, k)]) - std::log1p (100.0f * S[at (f - 1, k)]);
            if (d > 0) sum += d;
        }
        env[(size_t) f] = sum;
        envMax = std::max (envMax, sum);
    }
    for (auto& v : env) v /= envMax;

    // ---- seleccion de picos con umbral adaptativo (sens: 0 = pocos golpes, 1 = muchos)
    std::vector<double> cs ((size_t) frames + 1, 0.0);
    for (int f = 0; f < frames; ++f) cs[(size_t) f + 1] = cs[(size_t) f] + env[(size_t) f];

    const int hw = 43;
    const float mult = 1.0f + (1.0f - sens) * 1.5f, offs = 0.03f + 0.12f * (1.0f - sens);
    const int minGap = (int) std::ceil (0.045 * sr / hop);
    std::vector<int> peaks;
    int last = -100000;
    for (int f = 2; f < frames - 2; ++f)
    {
        const int a = std::max (0, f - hw), b = std::min (frames, f + hw + 1);
        const float mean = (float) ((cs[(size_t) b] - cs[(size_t) a]) / (b - a));
        const float e = env[(size_t) f];
        if (e > mean * mult + offs && e >= env[(size_t) f - 1] && e > env[(size_t) f + 1])
        {
            if (f - last >= minGap)                         { peaks.push_back (f); last = f; }
            else if (e > env[(size_t) peaks.back()])        { peaks.back() = f; last = f; }
        }
    }

    // ---- clasificacion de cada golpe por bandas + planitud espectral + decaimiento
    const double binHz = sr / N;
    const int kL = (int) (150.0 / binHz), kM1 = (int) (500.0 / binHz), kM2 = (int) (5000.0 / binHz);
    const int kTop = std::min (B - 1, (int) (12000.0 / binHz));
    auto highEnergy = [&] (int t) { double e = 0; for (int k = kM2; k < B; ++k) { const double v = S[at (t, k)]; e += v * v; } return e; };

    for (int f : peaks)
    {
        if (cancelled()) return nullptr;

        // posicion precisa del ataque (maxima derivada en la ventana)
        const int s0 = std::max (1, f * hop), s1 = std::min (len - 1, f * hop + N);
        int best = s0; float bestD = 0;
        for (int i = s0; i <= s1; ++i)
        {
            const float d = std::abs (mono[(size_t) i] - mono[(size_t) i - 1]);
            if (d > bestD) { bestD = d; best = i; }
        }
        const int onset = std::max (0, best - (int) (0.003 * sr));

        double eL = 0, eM1 = 0, eM2 = 0, eH = 0, logSum = 0, lin = 0;
        int nf = 0;
        for (int t = f; t < std::min (frames, f + 4); ++t)
            for (int k = 1; k < B; ++k)
            {
                const double v = S[at (t, k)], e = v * v;
                if (k < kL) eL += e; else if (k < kM1) eM1 += e; else if (k < kM2) eM2 += e; else eH += e;
                if (k >= kM1 && k <= kTop) { logSum += std::log (e + 1.0e-12); lin += e; ++nf; }
            }
        const double tot = eL + eM1 + eM2 + eH + 1.0e-12;
        const double rL = eL / tot, rM1 = eM1 / tot, rM2 = eM2 / tot, rH = eH / tot;
        const double flat = nf > 0 ? std::exp (logSum / nf) / (lin / nf + 1.0e-12) : 0.0;

        int type = Perc;
        if (rL > 0.50)                           type = Kick;
        else if (rH > 0.45)
        {
            double pk = 0;
            for (int t = f; t < std::min (frames, f + 3); ++t) pk = std::max (pk, highEnergy (t));
            int n = 0;
            for (int t = f; t < std::min (frames, f + 40); ++t) { if (highEnergy (t) > 0.2 * pk) ++n; else break; }
            type = (n * hop * 1000.0 / sr > 110.0) ? OpenHat : Hat;
        }
        else if (rM2 > 0.55 && rM1 < 0.20)       type = Clap;
        else if (flat > 0.15)                    type = Snare;

        kit->hits.push_back ({ onset / sr, type, env[(size_t) f] });
    }
    std::sort (kit->hits.begin(), kit->hits.end(), [] (const Hit& a, const Hit& b) { return a.time < b.time; });

    // ---- tempo: autocorrelacion de la funcion de onset (60-200 BPM, plegado a 80-170)
    {
        const double fr = sr / hop;
        const int lagMin = std::max (1, (int) (fr * 60.0 / 200.0)), lagMax = std::min (frames - 1, (int) (fr * 60.0 / 60.0));
        int bestLag = 0; double bestAcc = 0;
        for (int lag = lagMin; lag < lagMax; ++lag)
        {
            double acc = 0;
            for (int i = lag; i < frames; ++i) acc += env[(size_t) i] * env[(size_t) (i - lag)];
            acc /= (frames - lag);
            if (acc > bestAcc) { bestAcc = acc; bestLag = lag; }
        }
        if (bestLag > 0)
        {
            double bpm = 60.0 * fr / bestLag;
            while (bpm < 80.0)  bpm *= 2.0;
            while (bpm > 170.0) bpm *= 0.5;
            kit->bpm = std::round (bpm * 10.0) / 10.0;
        }
    }

    // ---- un one-shot por elemento: el golpe mas fuerte y mas "aislado"
    static const double maxLenSec[] = { 0.5, 0.4, 0.4, 0.12, 0.5, 0.4 };
    for (int t = 0; t < NumTypes; ++t)
    {
        int bestIdx = -1; double bestScore = 0, bestGap = 0;
        for (size_t i = 0; i < kit->hits.size(); ++i)
        {
            if (kit->hits[i].type != t) continue;
            const double next = (i + 1 < kit->hits.size()) ? kit->hits[i + 1].time : kit->lengthSec;
            const double gap = next - kit->hits[i].time;
            const double score = kit->hits[i].strength * std::min (1.0, gap / 0.25);
            if (score > bestScore) { bestScore = score; bestIdx = (int) i; bestGap = gap; }
        }
        if (bestIdx < 0) continue;

        const int start = (int) (kit->hits[(size_t) bestIdx].time * sr);
        const double dur = std::min (maxLenSec[t], std::max (0.04, bestGap - 0.005));
        const int n = std::min ((int) (dur * sr), len - start);
        if (n < 64) continue;

        auto& os = kit->shots[(size_t) t];
        os.audio.setSize (2, n);
        for (int ch = 0; ch < 2; ++ch) os.audio.copyFrom (ch, 0, audio, ch, start, n);

        const int fi = std::min (n, 24), fo = std::min (n / 3, (int) (0.012 * sr));
        for (int i = 0; i < fi; ++i) os.audio.applyGain (i, 1, (float) i / fi);
        for (int i = 0; i < fo; ++i) os.audio.applyGain (n - fo + i, 1, 1.0f - (float) i / fo);
        const float mag0 = os.audio.getMagnitude (0, n);
        if (mag0 > 1.0e-6f) os.audio.applyGain (0.9f / mag0);
        os.valid = true;
    }
    return kit;
}
} // namespace dc
