#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <memory>
#include <numeric>
#include <vector>

#include "DrumTypes.h"
#include "Config.h"
#include "TwinBank.h"

namespace dc
{
struct Hit
{
    double time = 0;
    int type = 0;
    float strength = 0;   // velocidad proporcional a la energia real (0.2 a 1)
    float iso = 1.0f;     // indice de aislamiento (bleed score): 1 = solo, 0 = totalmente tapado por otros
    float energy = 0;     // energia absoluta del golpe
};

struct OneShot
{
    bool valid = false;
    juce::AudioBuffer<float> audio;   // limpio (consenso + filtros)
    juce::AudioBuffer<float> raw;     // la aparicion original sin limpiar (para el knob CLEAN)
    int purity = 2;                   // 0 aislado, 1 parcial, 2 mezclado
    float isolation = 0.0f;           // indice de aislamiento medio de las apariciones usadas (0 a 1)
};

struct Kit
{
    double sampleRate = 44100.0, lengthSec = 0.0, bpm = 120.0;
    juce::String name;
    std::vector<float> thumb;            // pares min/max (1600 columnas) de la fuente
    std::vector<Hit> hits;               // golpes de cada elemento, ordenados por tiempo
    std::array<OneShot, NumTypes> shots; // un one-shot limpio por elemento
    std::array<Timbre, NumTypes> timbre; // huella timbrica de cada one-shot
    std::vector<Preset> presets;         // banco de sonidos generados (40)

    int count (int t) const { int n = 0; for (auto& h : hits) n += (h.type == t); return n; }
};

namespace detail
{
constexpr int kOrder = 10, kN = 1 << kOrder, kHop = 256, kB = kN / 2 + 1;
constexpr int kBands = 20, kFrames = 24, kDim = kBands * kFrames;

// cuanto contamina cada elemento (columna) al que se esta extrayendo (fila)
constexpr float kConf[NumTypes][NumTypes] = {
    /* Kick    */ { 0.0f, 1.0f, 1.0f, 0.3f, 0.3f, 0.6f },
    /* Snare   */ { 0.5f, 0.0f, 1.0f, 0.5f, 0.5f, 0.6f },
    /* Clap    */ { 0.5f, 1.0f, 0.0f, 0.5f, 0.5f, 0.6f },
    /* Hat     */ { 0.3f, 1.0f, 1.0f, 0.0f, 1.0f, 0.6f },
    /* OpenHat */ { 0.3f, 1.0f, 1.0f, 1.0f, 0.0f, 0.6f },
    /* Perc    */ { 0.5f, 1.0f, 1.0f, 0.6f, 0.6f, 0.0f } };

struct Cand
{
    int sample = 0;                 // posicion del ataque (muestras)
    float strength = 0.0f;
    int group = 0;                  // 0 grave, 1 medio, 2 agudo
    float lowmid = 0.0f, openness = 0.0f, energy = 0.0f;   // energy: aumento lineal de magnitud en los primeros ~35 ms
    std::vector<float> feat;        // huella espectro-temporal normalizada
};

struct Cluster
{
    std::vector<int> members;
    int centroid = -1;
    float lowmid = 0.0f;
};

//==============================================================================
// Huella de cada golpe: energia que APARECE (respecto a justo antes) en 20 bandas
// logaritmicas durante ~140 ms. Dos golpes del mismo sonido tienen huellas casi iguales.
class Features
{
public:
    explicit Features (double sampleRate)
    {
        const double binHz = sampleRate / kN;
        for (int i = 0; i <= kBands; ++i)
            edge[(size_t) i] = juce::jlimit (1, kB - 1, (int) (40.0 * std::pow (400.0, (double) i / kBands) / binHz));
    }

    void compute (const std::vector<float>& x, Cand& c)
    {
        float base[kBands], cur[kBands];
        bandMags (x, c.sample - 256 - kN, base);

        std::vector<float> f ((size_t) kDim, 0.0f);
        double lm = 0, tot = 0, en = 0;
        std::array<double, kFrames> hi {};
        for (int j = 0; j < kFrames; ++j)
        {
            bandMags (x, c.sample - 256 + j * 256, cur);
            for (int b = 0; b < kBands; ++b)
            {
                const float d = std::sqrt (std::max (0.0f, cur[b] - base[b]));
                f[(size_t) (b * kFrames + j)] = d;
                if (j < 6) en += (double) d * d;
                if (j >= 1 && j <= 3) { if (b >= 4 && b <= 7) lm += d; if (b >= 4 && b <= 16) tot += d; }
                if (b >= 14) hi[(size_t) j] += d;
            }
        }
        c.lowmid = tot > 0 ? (float) (lm / tot) : 0.0f;
        c.energy = (float) en;
        const double pk = std::max (hi[1], hi[2]);
        c.openness = pk > 0 ? (float) (hi[17] / pk) : 0.0f;

        double nrm = 0;
        for (float v : f) nrm += (double) v * v;
        nrm = std::sqrt (nrm);
        if (nrm > 1.0e-9) for (auto& v : f) v = (float) (v / nrm);
        c.feat = std::move (f);
    }

private:
    void bandMags (const std::vector<float>& x, int start, float* out)
    {
        std::fill (buf.begin(), buf.end(), 0.0f);
        const int n = (int) x.size();
        for (int i = 0; i < kN; ++i)
        {
            const int s = start + i;
            if (s >= 0 && s < n) buf[(size_t) i] = x[(size_t) s];
        }
        window.multiplyWithWindowingTable (buf.data(), (size_t) kN);
        fft.performFrequencyOnlyForwardTransform (buf.data());
        for (int b = 0; b < kBands; ++b)
        {
            const int lo = edge[(size_t) b], hi = std::min (kB, std::max (lo + 1, edge[(size_t) b + 1]));
            float sum = 0.0f;
            for (int k = lo; k < hi; ++k) sum += buf[(size_t) k];
            out[b] = sum / (float) (hi - lo);
        }
    }

    juce::dsp::FFT fft { kOrder };
    juce::dsp::WindowingFunction<float> window { (size_t) kN, juce::dsp::WindowingFunction<float>::hann };
    std::vector<float> buf = std::vector<float> ((size_t) 2 * kN);
    std::array<int, kBands + 1> edge {};
};

inline float dotf (const std::vector<float>& a, const std::vector<float>& b)
{
    float s = 0.0f;
    const size_t n = std::min (a.size(), b.size());
    for (size_t i = 0; i < n; ++i) s += a[i] * b[i];
    return s;
}

// Agrupa golpes por parecido: el sonido que mas se repite forma el grupo mas grande.
inline std::vector<Cluster> clusterize (const std::vector<Cand>& c, const std::vector<int>& idx, float thr,
                                        int minMembers, int maxClusters, const std::function<bool()>& cancelled)
{
    std::vector<Cluster> out;
    const int n = (int) idx.size();
    if (n < minMembers) return out;

    std::vector<float> sim ((size_t) n * (size_t) n, 0.0f);
    for (int i = 0; i < n; ++i)
    {
        if (cancelled()) return out;
        for (int j = i; j < n; ++j)
        {
            const float s = dotf (c[(size_t) idx[(size_t) i]].feat, c[(size_t) idx[(size_t) j]].feat);
            sim[(size_t) i * (size_t) n + (size_t) j] = s;
            sim[(size_t) j * (size_t) n + (size_t) i] = s;
        }
    }

    std::vector<char> used ((size_t) n, 0);
    for (int round = 0; round < maxClusters; ++round)
    {
        int bestI = -1, bestCount = 0;
        for (int i = 0; i < n; ++i)
        {
            if (used[(size_t) i]) continue;
            int cnt = 0;
            for (int j = 0; j < n; ++j)
                if (! used[(size_t) j] && sim[(size_t) i * (size_t) n + (size_t) j] >= thr) ++cnt;
            if (cnt > bestCount) { bestCount = cnt; bestI = i; }
        }
        if (bestI < 0 || bestCount < minMembers) break;

        std::vector<int> loc;
        for (int j = 0; j < n; ++j)
            if (! used[(size_t) j] && sim[(size_t) bestI * (size_t) n + (size_t) j] >= thr) loc.push_back (j);

        Cluster cl;
        float bestSum = -1.0f;
        double lm = 0;
        for (int a : loc)
        {
            float s = 0.0f;
            for (int b : loc) s += sim[(size_t) a * (size_t) n + (size_t) b];
            if (s > bestSum) { bestSum = s; cl.centroid = idx[(size_t) a]; }
            cl.members.push_back (idx[(size_t) a]);
            lm += c[(size_t) idx[(size_t) a]].lowmid;
            used[(size_t) a] = 1;
        }
        cl.lowmid = (float) (lm / (double) loc.size());
        out.push_back (std::move (cl));
    }
    return out;
}

//==============================================================================
// Limpieza por consenso: lo que se repite en TODAS las apariciones del golpe es el sample;
// lo que cambia (bajos, sintes, voces, otros drums) se atenua. Se aplica como mascara
// espectral sobre la mejor aparicion.
class Cleaner
{
public:
    static constexpr int W = 512, H = 128, Bn = W / 2 + 1;
    bool ok = false;

    Cleaner()
    {
        win.resize ((size_t) W);
        for (int n = 0; n < W; ++n)
            win[(size_t) n] = std::sqrt (0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) n / (float) W));
        calibrate();
    }

    std::vector<float> clean (const float* data, int dataLen, const std::vector<int>& starts, int L,
                              const std::vector<float>& gains)
    {
        const int K = (int) starts.size(), pad = W, segLen = L + 2 * pad, frames = (segLen - W) / H + 1;
        std::vector<float> seg ((size_t) segLen), spec ((size_t) 2 * W);
        std::vector<float> mags ((size_t) K * (size_t) frames * (size_t) Bn);
        std::vector<float> refSpec ((size_t) frames * (size_t) Bn * 2);

        for (int i = 0; i < K; ++i)
        {
            for (int n = 0; n < segLen; ++n)
            {
                const int s = starts[(size_t) i] - pad + n;
                seg[(size_t) n] = (s >= 0 && s < dataLen) ? data[s] : 0.0f;
            }
            for (int t = 0; t < frames; ++t)
            {
                forward (seg, t, spec);
                for (int k = 0; k < Bn; ++k)
                {
                    const float re = spec[(size_t) 2 * k], im = spec[(size_t) 2 * k + 1];
                    mags[((size_t) i * (size_t) frames + (size_t) t) * Bn + (size_t) k] = gains[(size_t) i] * std::sqrt (re * re + im * im);
                    if (i == 0)
                    {
                        refSpec[((size_t) t * Bn + (size_t) k) * 2]     = re;
                        refSpec[((size_t) t * Bn + (size_t) k) * 2 + 1] = im;
                    }
                }
            }
        }

        std::vector<float> acc ((size_t) segLen, 0.0f), vals ((size_t) K), maskRow ((size_t) Bn), maskSm ((size_t) Bn);
        // Con >= 5 apariciones se exige que cada bin este presente en el 80 % de ellas (percentil 20);
        // con menos, se usa el minimo.
        const int iLo = K >= 5 ? (int) (0.2f * (float) (K - 1)) : 0;
        const int iHi = K >= 5 ? (int) std::ceil (0.8f * (float) (K - 1)) : K - 1;

        for (int t = 0; t < frames; ++t)
        {
            for (int k = 0; k < Bn; ++k)
            {
                for (int i = 0; i < K; ++i)
                    vals[(size_t) i] = mags[((size_t) i * (size_t) frames + (size_t) t) * Bn + (size_t) k];
                const float m0 = vals[0];                       // aparicion de referencia
                std::sort (vals.begin(), vals.end());
                const float p20 = vals[(size_t) iLo], p80 = vals[(size_t) iHi];
                float mk = std::min (1.0f, p20 / (m0 + 1.0e-9f));
                const float spread = p80 / (p20 + 1.0e-9f);     // variacion entre golpes
                if (spread > 3.0f) mk *= (3.0f / spread) * (3.0f / spread);   // no constante -> casi cero
                maskRow[(size_t) k] = mk;
            }
            for (int k = 0; k < Bn; ++k)   // suavizado ligero en frecuencia (evita "ruido musical")
                maskSm[(size_t) k] = 0.25f * (maskRow[(size_t) std::max (k - 1, 0)] + 2.0f * maskRow[(size_t) k]
                                              + maskRow[(size_t) std::min (k + 1, Bn - 1)]);

            std::fill (spec.begin(), spec.end(), 0.0f);
            for (int k = 0; k < Bn; ++k)
            {
                spec[(size_t) 2 * k]     = refSpec[((size_t) t * Bn + (size_t) k) * 2] * maskSm[(size_t) k];
                spec[(size_t) 2 * k + 1] = refSpec[((size_t) t * Bn + (size_t) k) * 2 + 1] * maskSm[(size_t) k];
            }
            symmetrise (spec.data());
            fft.performRealOnlyInverseTransform (spec.data());
            for (int n = 0; n < W; ++n)
                acc[(size_t) (t * H + n)] += spec[(size_t) n] * invScale * win[(size_t) n];
        }

        std::vector<float> out ((size_t) L);
        for (int n = 0; n < L; ++n) out[(size_t) n] = 0.5f * acc[(size_t) (pad + n)];   // suma de ventanas = 2
        return out;
    }

private:
    void forward (const std::vector<float>& seg, int t, std::vector<float>& spec)
    {
        std::fill (spec.begin(), spec.end(), 0.0f);
        for (int n = 0; n < W; ++n) spec[(size_t) n] = seg[(size_t) (t * H + n)] * win[(size_t) n];
        fft.performRealOnlyForwardTransform (spec.data(), true);
    }

    static void symmetrise (float* d)
    {
        for (int k = 1; k < W / 2; ++k)
        {
            d[2 * (W - k)]     = d[2 * k];
            d[2 * (W - k) + 1] = -d[2 * k + 1];
        }
    }

    // Comprueba que ida y vuelta de la FFT reproduce la señal y calcula la escala.
    // Si algo no cuadra (ok = false) se usa la mejor aparicion sin mascara.
    void calibrate()
    {
        std::vector<float> x ((size_t) W), buf ((size_t) 2 * W, 0.0f);
        juce::Random rnd (1234);
        for (auto& v : x) v = rnd.nextFloat() * 2.0f - 1.0f;
        std::copy (x.begin(), x.end(), buf.begin());
        fft.performRealOnlyForwardTransform (buf.data(), true);
        symmetrise (buf.data());
        fft.performRealOnlyInverseTransform (buf.data());
        double xy = 0, yy = 0, xx = 0;
        for (int i = 0; i < W; ++i)
        {
            xy += (double) x[(size_t) i] * buf[(size_t) i];
            yy += (double) buf[(size_t) i] * buf[(size_t) i];
            xx += (double) x[(size_t) i] * x[(size_t) i];
        }
        ok = (xy / std::sqrt (xx * yy + 1.0e-30)) > 0.999;
        invScale = ok ? (float) (xy / (yy + 1.0e-30)) : 1.0f;
    }

    juce::dsp::FFT fft { 9 };
    std::vector<float> win;
    float invScale = 1.0f;
};

// Desfase (muestras) que mejor alinea un golpe con la referencia (correlacion en +-3 ms)
inline int alignShift (const std::vector<float>& mono, int refStart, int start, int m, int d)
{
    const int n = (int) mono.size();
    double best = -1.0e30;
    int bestD = 0;
    for (int s = -d; s <= d; ++s)
    {
        double c = 0, e = 1.0e-12;
        for (int i = 0; i < m; ++i)
        {
            const int a = refStart + i, b = start + s + i;
            if (a < 0 || a >= n || b < 0 || b >= n) continue;
            c += (double) mono[(size_t) a] * mono[(size_t) b];
            e += (double) mono[(size_t) b] * mono[(size_t) b];
        }
        const double score = c / std::sqrt (e);
        if (score > best) { best = score; bestD = s; }
    }
    return bestD;
}

// FIR de fase lineal (sinc con ventana Blackman). Se aplica centrado: sin retardo ni cambio de fase.
inline std::vector<float> firKernel (double sr, double fc, int taps, bool highpass)
{
    const double pi = juce::MathConstants<double>::pi;
    std::vector<float> h ((size_t) taps);
    const int M = (taps - 1) / 2;
    const double w = 2.0 * pi * fc / sr;
    double sum = 0;
    for (int n = 0; n < taps; ++n)
    {
        const int k = n - M;
        const double sinc = k == 0 ? w / pi : std::sin (w * k) / (pi * k);
        const double win = 0.42 - 0.5 * std::cos (2.0 * pi * n / (taps - 1)) + 0.08 * std::cos (4.0 * pi * n / (taps - 1));
        h[(size_t) n] = (float) (sinc * win);
        sum += h[(size_t) n];
    }
    for (auto& v : h) v = (float) (v / sum);                       // ganancia 1 en continua
    if (highpass) { for (auto& v : h) v = -v; h[(size_t) M] += 1.0f; }   // inversion espectral
    return h;
}

inline void firApply (std::vector<float>& x, const std::vector<float>& h)
{
    const int n = (int) x.size(), taps = (int) h.size(), M = (taps - 1) / 2;
    std::vector<float> y ((size_t) n, 0.0f);
    for (int i = 0; i < n; ++i)
    {
        double acc = 0;
        const int k0 = std::max (0, M - i), k1 = std::min (taps - 1, n - 1 - i + M);
        for (int k = k0; k <= k1; ++k) acc += (double) h[(size_t) k] * x[(size_t) (i + k - M)];
        y[(size_t) i] = (float) acc;
    }
    x = std::move (y);
}

inline bool extractShot (const juce::AudioBuffer<float>& audio, const std::vector<float>& mono, double sr, int type,
                         const std::vector<Cand>& cands, const Cluster& cl, const std::vector<int>& allS,
                         const std::vector<Hit>& hits, Cleaner& cleaner, OneShot& out)
{
    static const double maxLen[] = { 0.45, 0.35, 0.35, 0.12, 0.45, 0.30 };
    const auto& conf = kConf;

    const int len = audio.getNumSamples();
    const double win = config().isoWindowSec;      // ventana de coincidencia (Config.h)
    const auto& cen = cands[(size_t) cl.centroid].feat;

    // ---- para cada aparicion: parecido, aislamiento y coincidencias con OTROS elementos
    struct M { int idx = 0; float sim = 0, strict = 0, weighted = 0; double iso = 0; bool kickNear = false; };
    std::vector<M> ms;
    for (int m : cl.members)
    {
        const auto& c = cands[(size_t) m];
        M e;
        e.idx = m;
        e.sim = dotf (c.feat, cen);
        const auto g = std::upper_bound (allS.begin(), allS.end(), c.sample);
        e.iso = std::min (1.0, (g == allS.end() ? 1.0 : (double) (*g - c.sample) / sr) / 0.3);
        const double t0 = (double) c.sample / sr;
        auto it = std::lower_bound (hits.begin(), hits.end(), t0 - win, [] (const Hit& h, double v) { return h.time < v; });
        for (; it != hits.end() && it->time <= t0 + win; ++it)
        {
            if (it->type == type) continue;
            e.strict += 1.0f;
            e.weighted += conf[type][it->type];
            if (it->type == Kick) e.kickNear = true;
        }
        ms.push_back (e);
    }

    // ---- seleccion de golpes solitarios, con relajacion progresiva
    auto collect = [&] (auto pred, size_t minN)
    {
        std::vector<size_t> r;
        for (size_t i = 0; i < ms.size(); ++i) if (pred (ms[i])) r.push_back (i);
        if (r.size() < minN) r.clear();
        return r;
    };
    int tier = 0;
    auto sel = collect ([] (const M& m) { return m.strict == 0.0f; }, 4);           // 1) ningun otro elemento a +-40 ms
    if (sel.empty()) { sel = collect ([] (const M& m) { return m.weighted <= 0.35f; }, 3); tier = 1; }   // 2) solo contaminacion leve
    if (sel.empty())                                                                  // 3) los menos contaminados
    {
        tier = 2;
        sel.resize (ms.size());
        std::iota (sel.begin(), sel.end(), (size_t) 0);
        std::sort (sel.begin(), sel.end(), [&] (size_t a, size_t b)
                   { return ms[a].weighted != ms[b].weighted ? ms[a].weighted < ms[b].weighted : ms[a].sim > ms[b].sim; });
        sel.resize (std::min<size_t> (8, sel.size()));
    }
    std::sort (sel.begin(), sel.end(), [&] (size_t a, size_t b) { return ms[a].sim > ms[b].sim; });
    if (sel.size() > 16) sel.resize (16);

    // pureza de este one-shot: cuanto estuvo solo en las apariciones usadas
    float isoSum = 0.0f;
    for (size_t i : sel) isoSum += 1.0f / (1.0f + ms[i].weighted);
    out.purity = tier;
    out.isolation = isoSum / (float) sel.size();

    size_t refI = sel[0];
    double bestScore = -1.0;
    for (size_t i : sel)
    {
        const double sc = (double) ms[i].sim * (0.4 + 0.6 * ms[i].iso);
        if (sc > bestScore) { bestScore = sc; refI = i; }
    }
    const int refStart = cands[(size_t) ms[refI].idx].sample;
    const int L = std::min ((int) (maxLen[type] * sr), len - refStart);
    if (L < 256) return false;

    std::vector<int> starts { refStart };
    const int m0 = (int) ((type == Hat ? 0.02 : 0.04) * sr), d = (int) (0.003 * sr);
    float kickShare = 0.0f, anyShare = 0.0f;
    for (size_t i : sel)
    {
        kickShare += ms[i].kickNear ? 1.0f : 0.0f;
        anyShare += ms[i].strict > 0.0f ? 1.0f : 0.0f;
        if (i == refI) continue;
        const int s = cands[(size_t) ms[i].idx].sample;
        starts.push_back (s + alignShift (mono, refStart, s, m0, d));
    }
    kickShare /= (float) sel.size();
    anyShare /= (float) sel.size();

    auto rms = [&] (int s, int cnt)
    {
        double e = 0; int c = 0;
        for (int i = 0; i < cnt; ++i) { const int k = s + i; if (k >= 0 && k < len) { e += (double) mono[(size_t) k] * mono[(size_t) k]; ++c; } }
        return std::sqrt (e / std::max (1, c)) + 1.0e-9;
    };
    std::vector<float> gains (starts.size(), 1.0f);
    const int gm = (int) (0.05 * sr);
    const double r0 = rms (starts[0], gm);
    for (size_t i = 1; i < starts.size(); ++i) gains[i] = (float) juce::jlimit (0.5, 2.0, r0 / rms (starts[i], gm));

    // ---- mascara espectral entre apariciones alineadas
    std::vector<float> ch0, ch1;
    if (cleaner.ok && starts.size() >= 3)
    {
        ch0 = cleaner.clean (audio.getReadPointer (0), len, starts, L, gains);
        ch1 = cleaner.clean (audio.getReadPointer (1), len, starts, L, gains);
    }
    else
    {
        ch0.assign (audio.getReadPointer (0) + refStart, audio.getReadPointer (0) + refStart + L);
        ch1.assign (audio.getReadPointer (1) + refStart, audio.getReadPointer (1) + refStart + L);
    }

    // ---- filtros por banda (fase lineal): solo cuando hubo coincidencias
    auto filt = [&] (double fc, int taps, bool hp)
    {
        const auto h = firKernel (sr, fc, taps, hp);
        firApply (ch0, h);
        firApply (ch1, h);
    };
    // ---- limpieza quirurgica por clase (valores en Config.h)
    const Config& cfg = config();
    if (type == Kick)
    {
        // paso bajo SOLO en la cola: el click del ataque se conserva y se limpian los siseos de platos
        std::vector<float> t0 = ch0, t1 = ch1;
        const auto h = firKernel (sr, cfg.kickTailLpHz, 255, false);
        firApply (t0, h);
        firApply (t1, h);
        const int a = (int) (cfg.kickTailStartMs * 0.001 * sr), r = std::max (1, (int) (0.010 * sr));
        for (int i = 0; i < L; ++i)
        {
            const float w = i < a ? 0.0f : (i >= a + r ? 1.0f : (float) (i - a) / (float) r);
            ch0[(size_t) i] = ch0[(size_t) i] * (1.0f - w) + t0[(size_t) i] * w;
            ch1[(size_t) i] = ch1[(size_t) i] * (1.0f - w) + t1[(size_t) i] * w;
        }
        if (anyShare >= 0.25f) filt (3500.0, 255, false);          // si hubo coincidencias, tambien el ataque
    }
    else if (type == Snare || type == Clap)
    {
        // compuerta de agudos: tras el transitorio, lo que hay por encima de la frecuencia de corte decae rapido
        std::vector<float> l0 = ch0, l1 = ch1;
        const auto h = firKernel (sr, cfg.snareGateHz, 255, false);
        firApply (l0, h);
        firApply (l1, h);
        const int a = (int) (cfg.snareGateStartMs * 0.001 * sr);
        const double tau = std::max (1.0, cfg.snareGateTauMs * 0.001 * sr);
        for (int i = 0; i < L; ++i)
        {
            const float g = i < a ? 1.0f : (float) std::exp (-(double) (i - a) / tau);
            ch0[(size_t) i] = l0[(size_t) i] + (ch0[(size_t) i] - l0[(size_t) i]) * g;
            ch1[(size_t) i] = l1[(size_t) i] + (ch1[(size_t) i] - l1[(size_t) i]) * g;
        }
        if (kickShare >= 0.25f) filt (170.0, 2047, true);          // fuera el subgrave del kick
    }
    else if (type == Hat || type == OpenHat)
        filt (cfg.hatHpHz, 1023, true);                             // paso alto firme: fuera restos graves
    else
    {
        filt (cfg.percHpHz, 1023, true);                            // congas / bongos: fuera el subgrave
        if (kickShare >= 0.25f) filt (170.0, 2047, true);
    }

    // ---- recorte: quita silencio inicial y cola por debajo de -49 dB
    float peakAbs = 1.0e-9f;
    for (int i = 0; i < L; ++i) peakAbs = std::max (peakAbs, std::max (std::abs (ch0[(size_t) i]), std::abs (ch1[(size_t) i])));
    int s0 = 0;
    while (s0 < L && std::max (std::abs (ch0[(size_t) s0]), std::abs (ch1[(size_t) s0])) < 0.03f * peakAbs) ++s0;
    s0 = std::max (0, s0 - 30);
    for (int i = s0; i + 1 < std::min (L, s0 + (int) (0.003 * sr)); ++i)      // empieza en un cruce por cero
        if (ch0[(size_t) i] * ch0[(size_t) i + 1] <= 0.0f) { s0 = i; break; }

    const int blk = std::max (16, (int) (0.003 * sr));
    int e = s0;
    for (int b0 = s0; b0 + blk <= L; b0 += blk)
    {
        double en = 0;
        for (int i = 0; i < blk; ++i) { const float v = 0.5f * (ch0[(size_t) (b0 + i)] + ch1[(size_t) (b0 + i)]); en += (double) v * v; }
        if (std::sqrt (en / blk) > 0.0035 * peakAbs) e = b0 + blk;
    }
    e = std::min (L, e + blk);
    const int n = std::max (e - s0, std::min (L - s0, (int) (0.03 * sr)));
    if (n < 64) return false;

    out.audio.setSize (2, n);
    for (int i = 0; i < n; ++i)
    {
        out.audio.setSample (0, i, ch0[(size_t) (s0 + i)]);
        out.audio.setSample (1, i, ch1[(size_t) (s0 + i)]);
    }
    const int fi = std::min (n, std::max (24, (int) (cfg.fadeInMs * 0.001 * sr))), fo = std::min (n / 4, (int) (0.01 * sr));
    for (int i = 0; i < fi; ++i) out.audio.applyGain (i, 1, (float) i / (float) fi);
    for (int i = 0; i < fo; ++i) out.audio.applyGain (n - fo + i, 1, 1.0f - (float) i / (float) fo);
    const float mg = std::max (out.audio.getMagnitude (0, 0, n), out.audio.getMagnitude (1, 0, n));
    if (mg > 1.0e-6f) out.audio.applyGain (0.9f / mg);
    // copia sin limpiar (misma posicion y longitud) para poder mezclar con el knob CLEAN
    out.raw.setSize (2, n);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < n; ++i)
        {
            const int k = refStart + s0 + i;
            out.raw.setSample (ch, i, k < len ? audio.getSample (ch, k) : 0.0f);
        }
    for (int i = 0; i < fi; ++i) out.raw.applyGain (i, 1, (float) i / (float) fi);
    for (int i = 0; i < fo; ++i) out.raw.applyGain (n - fo + i, 1, 1.0f - (float) i / (float) fo);
    const float rg = std::max (out.raw.getMagnitude (0, 0, n), out.raw.getMagnitude (1, 0, n));
    if (rg > 1.0e-6f) out.raw.applyGain (0.9f / rg);
    out.valid = true;
    return true;
}
} // namespace detail

//==============================================================================
// Analiza un archivo y devuelve golpes por elemento + un one-shot limpio de cada uno.
// Corre en un hilo de fondo. `cancelled` permite abortar si llega otra peticion.
inline std::shared_ptr<Kit> analyse (const juce::File& file, juce::AudioFormatManager& fm, float sens,
                                     const std::function<bool()>& cancelled)
{
    using namespace detail;
    const Config& cfg = config();

    std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (file));
    if (reader == nullptr || reader->lengthInSamples < 16384) return nullptr;

    auto kit = std::make_shared<Kit>();
    const double sr = reader->sampleRate;
    const int len = (int) std::min<juce::int64> (reader->lengthInSamples, (juce::int64) (sr * 90.0));   // max 90 s
    kit->sampleRate = sr;
    kit->lengthSec = len / sr;
    kit->name = file.getFileName();

    juce::AudioBuffer<float> audio (2, len);
    reader->read (&audio, 0, len, 0, true, true);
    if (reader->numChannels < 2) audio.copyFrom (1, 0, audio, 0, 0, len);
    reader.reset();

    std::vector<float> mono ((size_t) len);
    for (int i = 0; i < len; ++i) mono[(size_t) i] = 0.5f * (audio.getSample (0, i) + audio.getSample (1, i));

    // ---- miniatura de la fuente
    {
        const int cols = 1600;
        kit->thumb.assign ((size_t) cols * 2, 0.0f);
        float peak = 1.0e-6f;
        for (int c = 0; c < cols; ++c)
        {
            const int a = (int) ((juce::int64) c * len / cols);
            const int b = std::max (a + 1, (int) ((juce::int64) (c + 1) * len / cols));
            float mn = 0, mx = 0;
            for (int i = a; i < b && i < len; ++i) { mn = std::min (mn, mono[(size_t) i]); mx = std::max (mx, mono[(size_t) i]); }
            kit->thumb[(size_t) c * 2] = mn;
            kit->thumb[(size_t) c * 2 + 1] = mx;
            peak = std::max ({ peak, -mn, mx });
        }
        for (auto& v : kit->thumb) v /= peak;
    }

    // ---- STFT
    const int frames = (len - kN) / kHop + 1;
    if (frames < 32) return nullptr;
    auto at = [&] (int f, int k) { return (size_t) f * (size_t) kB + (size_t) k; };

    std::vector<float> mag ((size_t) frames * (size_t) kB);
    {
        juce::dsp::FFT fft (kOrder);
        juce::dsp::WindowingFunction<float> window ((size_t) kN, juce::dsp::WindowingFunction<float>::hann);
        std::vector<float> buf ((size_t) 2 * kN);
        for (int f = 0; f < frames; ++f)
        {
            if (cancelled()) return nullptr;
            std::fill (buf.begin(), buf.end(), 0.0f);
            std::copy (mono.begin() + f * kHop, mono.begin() + f * kHop + kN, buf.begin());
            window.multiplyWithWindowingTable (buf.data(), (size_t) kN);
            fft.performFrequencyOnlyForwardTransform (buf.data());
            std::copy (buf.begin(), buf.begin() + kB, mag.begin() + (std::ptrdiff_t) at (f, 0));
        }
    }

    // ---- HPSS (solo para las bandas media y aguda; el grave se detecta sin filtrar,
    //      porque el filtro de medianas en frecuencia borraba el bombo)
    std::vector<float> S (mag.size()), tmp ((size_t) 17);
    auto median = [&] (int n) { std::nth_element (tmp.begin(), tmp.begin() + n / 2, tmp.begin() + n); return tmp[(size_t) (n / 2)]; };
    for (int f = 0; f < frames; ++f)
    {
        if (cancelled()) return nullptr;
        for (int k = 0; k < kB; ++k)
        {
            int n = 0;
            for (int j = std::max (0, k - 8); j <= std::min (kB - 1, k + 8); ++j) tmp[(size_t) n++] = mag[at (f, j)];
            const float mp = median (n);
            n = 0;
            for (int j = std::max (0, f - 8); j <= std::min (frames - 1, f + 8); ++j) tmp[(size_t) n++] = mag[at (j, k)];
            const float mh = median (n);
            const float p = mp * mp, h = mh * mh;
            S[at (f, k)] = mag[at (f, k)] * (p / (p + h + 1.0e-9f));
        }
    }

    // ---- curvas de onset por banda
    const double binHz = sr / kN;
    const int kL0 = std::max (1, (int) (40.0 / binHz)), kL1 = std::max (kL0 + 1, (int) (220.0 / binHz));
    const int kM0 = std::max (kL1 + 1, (int) (300.0 / binHz)), kM1 = std::max (kM0 + 1, (int) (6000.0 / binHz));
    const int kH0 = kM1 + 1, kH1 = std::min (kB - 1, std::max (kH0 + 1, (int) (16000.0 / binHz)));

    auto fluxOf = [&] (const std::vector<float>& M, int k0, int k1)
    {
        std::vector<float> e ((size_t) frames, 0.0f);
        float mx = 1.0e-9f;
        for (int f = 1; f < frames; ++f)
        {
            float sum = 0.0f;
            for (int k = k0; k <= k1; ++k)
            {
                const float d = std::log1p (100.0f * M[at (f, k)]) - std::log1p (100.0f * M[at (f - 1, k)]);
                if (d > 0) sum += d;
            }
            e[(size_t) f] = sum;
            mx = std::max (mx, sum);
        }
        for (auto& v : e) v /= mx;
        return e;
    };
    const auto fLow = fluxOf (mag, kL0, kL1);
    const auto fMid = fluxOf (S, kM0, kM1);
    const auto fHigh = fluxOf (S, kH0, kH1);
    std::vector<float>().swap (mag);   // libera memoria
    std::vector<float>().swap (S);

    auto pick = [&] (const std::vector<float>& env, double minGapSec)
    {
        std::vector<double> cs ((size_t) frames + 1, 0.0);
        for (int f = 0; f < frames; ++f) cs[(size_t) f + 1] = cs[(size_t) f] + env[(size_t) f];
        const int hw = 43, minGap = std::max (1, (int) std::ceil (minGapSec * sr / kHop));
        const float mult = 1.0f + (1.0f - sens) * 1.5f, offs = 0.03f + 0.10f * (1.0f - sens);
        std::vector<int> peaks;
        int last = -100000;
        for (int f = 2; f < frames - 2; ++f)
        {
            const int a = std::max (0, f - hw), b = std::min (frames, f + hw + 1);
            const float mean = (float) ((cs[(size_t) b] - cs[(size_t) a]) / (b - a));
            const float e = env[(size_t) f];
            if (e > mean * mult + offs && e >= env[(size_t) f - 1] && e > env[(size_t) f + 1])
            {
                if (f - last >= minGap)                   { peaks.push_back (f); last = f; }
                else if (e > env[(size_t) peaks.back()])  { peaks.back() = f; last = f; }
            }
        }
        return peaks;
    };

    // ---- posicion precisa del ataque
    auto refineLow = [&] (int f) -> int
    {
        const int s0 = std::max (1, f * kHop), s1 = std::min (len - 1, f * kHop + kN), w0 = std::max (0, s0 - 1024);
        const float a = 1.0f - std::exp (-juce::MathConstants<float>::twoPi * 220.0f / (float) sr);
        float lp = 0.0f, mx = 1.0e-9f;
        for (int i = w0; i <= s1; ++i) { lp += a * (mono[(size_t) i] - lp); if (i >= s0) mx = std::max (mx, std::abs (lp)); }
        lp = 0.0f;
        for (int i = w0; i <= s1; ++i)
        {
            lp += a * (mono[(size_t) i] - lp);
            if (i >= s0 && std::abs (lp) > 0.25f * mx) return std::max (0, i - (int) (0.002 * sr));
        }
        return s0;
    };
    auto refineDeriv = [&] (int f) -> int
    {
        const int s0 = std::max (1, f * kHop), s1 = std::min (len - 1, f * kHop + kN);
        int best = s0; float bestD = 0.0f;
        for (int i = s0; i <= s1; ++i)
        {
            const float d = std::abs (mono[(size_t) i] - mono[(size_t) i - 1]);
            if (d > bestD) { bestD = d; best = i; }
        }
        return std::max (0, best - (int) (0.003 * sr));
    };

    // ---- candidatos por banda (se pasan generosamente; la repeticion decide cuales son reales)
    std::vector<Cand> cands;
    auto addGroup = [&] (const std::vector<int>& pk, const std::vector<float>& env, int group)
    {
        std::vector<Cand> t;
        for (int f : pk)
        {
            Cand c;
            c.group = group;
            c.strength = env[(size_t) f];
            c.sample = group == 0 ? refineLow (f) : refineDeriv (f);
            t.push_back (std::move (c));
        }
        if (t.size() > 1000)
        {
            std::sort (t.begin(), t.end(), [] (const Cand& a, const Cand& b) { return a.strength > b.strength; });
            t.resize (1000);
        }
        for (auto& c : t) cands.push_back (std::move (c));
    };
    addGroup (pick (fLow, cfg.debounceLow), fLow, 0);
    addGroup (pick (fMid, cfg.debounceMid), fMid, 1);
    addGroup (pick (fHigh, cfg.debounceHigh), fHigh, 2);

    Features feats (sr);
    for (auto& c : cands)
    {
        if (cancelled()) return nullptr;
        feats.compute (mono, c);
    }

    std::vector<int> gLow, gMid, gHigh;
    for (int i = 0; i < (int) cands.size(); ++i)
        (cands[(size_t) i].group == 0 ? gLow : cands[(size_t) i].group == 1 ? gMid : gHigh).push_back (i);

    // ---- agrupar por parecido y asignar cada grupo a un elemento
    const float thr = 0.82f - 0.22f * sens;   // sensibilidad alta = admite mas variacion
    auto doCluster = [&] (const std::vector<int>& idx, int minM, int maxC) { return clusterize (cands, idx, thr, minM, maxC, cancelled); };

    auto kickCl = doCluster (gLow, 3, 1);

    auto midCl = doCluster (gMid, 3, 3);
    const Cluster *snare = nullptr, *clap = nullptr;
    if (! midCl.empty())
    {
        if (midCl.size() == 1)
        {
            if (midCl[0].lowmid > 0.30f) snare = &midCl[0]; else clap = &midCl[0];
        }
        else
        {
            size_t si = 0;
            for (size_t i = 1; i < midCl.size(); ++i) if (midCl[i].lowmid > midCl[si].lowmid) si = i;
            snare = &midCl[si];
            size_t ci = si == 0 ? 1 : 0;
            for (size_t i = 0; i < midCl.size(); ++i) if (i != si && midCl[i].lowmid < midCl[ci].lowmid) ci = i;
            if (snare->lowmid - midCl[ci].lowmid > 0.08f) clap = &midCl[ci];
        }
    }

    std::vector<int> hClosed, hOpen;
    for (int i : gHigh) (cands[(size_t) i].openness > 0.4f ? hOpen : hClosed).push_back (i);
    auto hatCl = doCluster (hClosed, 3, 2);
    auto openCl = doCluster (hOpen, 3, 1);

    std::array<const Cluster*, NumTypes> chosen {};
    if (! kickCl.empty()) chosen[Kick] = &kickCl[0];
    chosen[Snare] = snare;
    chosen[Clap] = clap;
    if (! hatCl.empty()) chosen[Hat] = &hatCl[0];
    if (! openCl.empty()) chosen[OpenHat] = &openCl[0];

    std::vector<char> taken (cands.size(), 0);
    for (auto* c : chosen) if (c != nullptr) for (int m : c->members) taken[(size_t) m] = 1;

    std::vector<int> leftover;
    for (int i : gMid)  if (! taken[(size_t) i]) leftover.push_back (i);
    for (int i : gHigh) if (! taken[(size_t) i]) leftover.push_back (i);
    auto percCl = doCluster (leftover, 4, 1);
    if (! percCl.empty()) chosen[Perc] = &percCl[0];

    if (cancelled()) return nullptr;

    // ---- golpes finales: solo los del sonido de cada elemento, con velocidad proporcional a la energia real
    for (int t = 0; t < NumTypes; ++t)
    {
        if (chosen[(size_t) t] == nullptr) continue;
        std::vector<float> en;
        for (int m : chosen[(size_t) t]->members) en.push_back (cands[(size_t) m].energy);
        std::sort (en.begin(), en.end());
        const float e90 = en[(size_t) (0.9 * (double) (en.size() - 1))] + 1.0e-9f, med = en[en.size() / 2];

        for (int m : chosen[(size_t) t]->members)
        {
            const auto& c = cands[(size_t) m];
            // un golpe debil de Snare/Clap/Perc pegado a un Kick suele ser el "click" del bombo colandose en la banda media
            bool dup = false;
            if ((t == Snare || t == Clap || t == Perc) && chosen[Kick] != nullptr && c.energy < 0.5f * med)
                for (int km : chosen[Kick]->members)
                    if (std::abs (cands[(size_t) km].sample - c.sample) <= (int) (0.02 * sr)) { dup = true; break; }
            if (dup) continue;
            kit->hits.push_back ({ c.sample / sr, t, juce::jlimit (0.2f, 1.0f, std::sqrt (c.energy / e90)), 1.0f, c.energy });
        }
    }
    std::sort (kit->hits.begin(), kit->hits.end(), [] (const Hit& a, const Hit& b) { return a.time < b.time; });

    // ---- indice de aislamiento (bleed score) de cada golpe y filtro de falsos disparos
    {
        auto& H = kit->hits;
        std::array<std::vector<float>, NumTypes> en;
        for (const auto& h : H) en[(size_t) h.type].push_back (h.energy);
        std::array<float, NumTypes> med {};
        for (int t = 0; t < NumTypes; ++t)
            if (! en[(size_t) t].empty())
            {
                std::sort (en[(size_t) t].begin(), en[(size_t) t].end());
                med[(size_t) t] = en[(size_t) t][en[(size_t) t].size() / 2];
            }
        std::vector<Hit> keep;
        for (size_t i = 0; i < H.size(); ++i)
        {
            double others = 0.0;
            for (size_t j = i; j-- > 0 && H[i].time - H[j].time <= cfg.isoWindowSec;)
                if (H[j].type != H[i].type) others += (double) kConf[H[i].type][H[j].type] * H[j].energy;
            for (size_t j = i + 1; j < H.size() && H[j].time - H[i].time <= cfg.isoWindowSec; ++j)
                if (H[j].type != H[i].type) others += (double) kConf[H[i].type][H[j].type] * H[j].energy;
            Hit h = H[i];
            h.iso = (float) ((double) h.energy / ((double) h.energy + others + 1.0e-12));
            if (h.iso < cfg.isoThreshold && h.energy < 0.5f * med[(size_t) h.type]) continue;   // debil y tapado: falso disparo
            keep.push_back (h);
        }
        H = std::move (keep);
    }

    // ---- tempo: autocorrelacion de la curva de onset (60-200 BPM, plegado a 80-170) y afinado a 8 pulsos
    {
        std::vector<float> env ((size_t) frames, 0.0f);
        float mx = 1.0e-9f;
        for (int f = 0; f < frames; ++f) { env[(size_t) f] = fLow[(size_t) f] + fMid[(size_t) f] + fHigh[(size_t) f]; mx = std::max (mx, env[(size_t) f]); }
        for (auto& v : env) v /= mx;

        const double fr = sr / kHop;
        const int lagMin = std::max (1, (int) (fr * 60.0 / 200.0)), lagMax = std::min (frames - 1, (int) (fr * 60.0 / 60.0));
        auto ac = [&] (int lag)
        {
            double a = 0;
            for (int i = lag; i < frames; ++i) a += (double) env[(size_t) i] * env[(size_t) (i - lag)];
            return a / (frames - lag);
        };
        int bestLag = 0;
        double bestAcc = 0;
        for (int lag = lagMin; lag < lagMax; ++lag) { const double a = ac (lag); if (a > bestAcc) { bestAcc = a; bestLag = lag; } }
        if (bestLag > 0)
        {
            double beatLag = bestLag;
            const int c8 = bestLag * 8;
            if (c8 + 12 < frames - 1)
            {
                int b8 = c8;
                double b8v = 0;
                for (int lag = c8 - 12; lag <= c8 + 12; ++lag) { const double a = ac (lag); if (a > b8v) { b8v = a; b8 = lag; } }
                beatLag = b8 / 8.0;
            }
            double bpm = 60.0 * fr / beatLag;
            while (bpm < 80.0)  bpm *= 2.0;
            while (bpm > 170.0) bpm *= 0.5;
            kit->bpm = std::round (bpm * 100.0) / 100.0;
        }
    }

    // ---- one-shot limpio de cada elemento
    std::vector<int> allS;
    for (auto& c : cands) allS.push_back (c.sample);
    std::sort (allS.begin(), allS.end());

    Cleaner cleaner;
    for (int t = 0; t < NumTypes; ++t)
    {
        if (cancelled()) return nullptr;
        if (chosen[(size_t) t] != nullptr)
            extractShot (audio, mono, sr, t, cands, *chosen[(size_t) t], allS, kit->hits, cleaner, kit->shots[(size_t) t]);
    }
    // ---- huella timbrica de cada one-shot y banco de 40 sonidos generados por sintesis
    for (int t = 0; t < NumTypes; ++t)
        if (kit->shots[(size_t) t].valid) kit->timbre[(size_t) t] = describe (kit->shots[(size_t) t].audio, sr);
    kit->presets = buildBank (kit->timbre, sr, cfg, cancelled);
    if (cancelled()) return nullptr;
    return kit;
}
} // namespace dc
