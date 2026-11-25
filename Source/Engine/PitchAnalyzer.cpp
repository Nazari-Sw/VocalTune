#include "PitchAnalyzer.h"
#include "FFT.h"

#include <algorithm>
#include <numeric>

namespace pf
{
namespace
{
    float medianOf (std::vector<float> v)
    {
        if (v.empty()) return 0.0f;
        const size_t mid = v.size() / 2;
        std::nth_element (v.begin(), v.begin() + (long) mid, v.end());
        return v[mid];
    }
}

//==============================================================================
bool PitchAnalyzer::analyze (const float* audio, int64_t numSamples, double sampleRate, AnalysisData& out,
                             const Settings& st, std::atomic<float>* progress, const std::atomic<bool>* cancel)
{
    out.sampleRate = sampleRate;
    out.audio.assign (audio, audio + numSamples);

    // Ventana de unos 40 ms (potencia de 2); salto = ventana / 8 (~5 ms)
    int W = 1024;
    while (W < (int) (sampleRate * 0.040)) W <<= 1;
    const int half = W / 2;
    const int hop  = W / 8;
    out.hop = hop;

    const int tauMin = std::max (2, (int) (sampleRate / st.maxHz));
    const int tauMax = std::min (half - 2, (int) (sampleRate / st.minHz));

    const int numFrames = (int) (numSamples / hop) + 1;
    out.frames.assign ((size_t) numFrames, Frame{});

    const int N = 2 * W;
    FFT fft (N);
    std::vector<std::complex<float>> z ((size_t) N);
    std::vector<float> buf ((size_t) W), cum ((size_t) W + 1), d ((size_t) half + 1), cmnd ((size_t) half + 1);

    for (int k = 0; k < numFrames; ++k)
    {
        if (cancel != nullptr && cancel->load()) return false;
        if (progress != nullptr && (k & 255) == 0) progress->store (0.9f * (float) k / (float) numFrames);

        // Ventana centrada en k*hop
        const int64_t start = (int64_t) k * hop - half;
        for (int j = 0; j < W; ++j)
        {
            const int64_t idx = start + j;
            buf[(size_t) j] = (idx >= 0 && idx < numSamples) ? audio[idx] : 0.0f;
        }

        cum[0] = 0.0f;
        for (int j = 0; j < W; ++j) cum[(size_t) j + 1] = cum[(size_t) j] + buf[(size_t) j] * buf[(size_t) j];

        Frame& fr = out.frames[(size_t) k];
        // Nivel sobre la parte central de la ventana
        const float centreEnergy = cum[(size_t) (half + hop)] - cum[(size_t) (half - hop)];
        const float rms = std::sqrt (std::max (0.0f, centreEnergy) / (float) (2 * hop));
        fr.rmsDb = rms > 1.0e-6f ? 20.0f * std::log10 (rms) : -120.0f;
        if (fr.rmsDb < st.gateDb) continue;

        // Correlación cruzada r(tau) = sum_{j<half} x[j] x[j+tau] con una sola FFT compleja:
        // parte real = ventana completa, parte imaginaria = primera mitad.
        for (int j = 0; j < N; ++j)
            z[(size_t) j] = { j < W ? buf[(size_t) j] : 0.0f, j < half ? buf[(size_t) j] : 0.0f };
        fft.forward (z.data());

        for (int j = 0; j <= N / 2; ++j)
        {
            const auto zj = z[(size_t) j];
            const auto zn = std::conj (z[(size_t) ((N - j) % N)]);
            const auto A = 0.5f * (zj + zn);                                  // FFT ventana completa
            const auto B = std::complex<float> (0.0f, -0.5f) * (zj - zn);     // FFT primera mitad
            const auto C = A * std::conj (B);
            z[(size_t) j] = C;
            if (j > 0 && j < N / 2) z[(size_t) (N - j)] = std::conj (C);
        }
        fft.inverse (z.data());

        // Función de diferencia y su normalización acumulada (CMND) de YIN
        const float e0 = cum[(size_t) half];
        d[0] = 0.0f; cmnd[0] = 1.0f;
        float running = 0.0f;
        for (int tau = 1; tau <= half; ++tau)
        {
            const float eTau = cum[(size_t) (tau + half)] - cum[(size_t) tau];
            d[(size_t) tau] = std::max (0.0f, e0 + eTau - 2.0f * z[(size_t) tau].real());
            running += d[(size_t) tau];
            cmnd[(size_t) tau] = running > 0.0f ? d[(size_t) tau] * (float) tau / running : 1.0f;
        }

        int best = -1;
        for (int tau = tauMin; tau <= tauMax; ++tau)
            if (cmnd[(size_t) tau] < st.yinThreshold)
            {
                while (tau + 1 <= tauMax && cmnd[(size_t) tau + 1] < cmnd[(size_t) tau]) ++tau;
                best = tau;
                break;
            }
        if (best < 0)
        {
            best = tauMin;
            for (int tau = tauMin; tau <= tauMax; ++tau)
                if (cmnd[(size_t) tau] < cmnd[(size_t) best]) best = tau;
        }

        if (cmnd[(size_t) best] > st.voicedMaxCmnd) continue;

        // Interpolación parabólica del mínimo
        float tauF = (float) best;
        if (best > 1 && best < half)
        {
            const float a = cmnd[(size_t) best - 1], b = cmnd[(size_t) best], c = cmnd[(size_t) best + 1];
            const float den = a - 2.0f * b + c;
            if (std::abs (den) > 1.0e-9f) tauF += std::clamp (0.5f * (a - c) / den, -1.0f, 1.0f);
        }

        fr.f0 = (float) sampleRate / tauF;
        fr.midi = hzToMidi (fr.f0);
        fr.voiced = true;
    }

    // Puerta relativa al nivel máximo
    float maxDb = -120.0f;
    for (auto& fr : out.frames) maxDb = std::max (maxDb, fr.rmsDb);
    for (auto& fr : out.frames)
        if (fr.voiced && fr.rmsDb < maxDb - st.relGateDb) fr.voiced = false;

    // Corrección de errores de octava contra la mediana local
    {
        std::vector<float> fixedMidi ((size_t) numFrames);
        for (int k = 0; k < numFrames; ++k)
        {
            fixedMidi[(size_t) k] = out.frames[(size_t) k].midi;
            if (! out.frames[(size_t) k].voiced) continue;
            std::vector<float> win;
            for (int j = std::max (0, k - 12); j <= std::min (numFrames - 1, k + 12); ++j)
                if (out.frames[(size_t) j].voiced) win.push_back (out.frames[(size_t) j].midi);
            const float med = medianOf (win);
            float m = out.frames[(size_t) k].midi;
            while (m - med > 8.0f)  m -= 12.0f;
            while (med - m > 8.0f)  m += 12.0f;
            fixedMidi[(size_t) k] = m;
        }
        for (int k = 0; k < numFrames; ++k)
            if (out.frames[(size_t) k].voiced)
            {
                out.frames[(size_t) k].midi = fixedMidi[(size_t) k];
                out.frames[(size_t) k].f0 = midiToHz (fixedMidi[(size_t) k]);
            }
    }

    // Mediana de 3 para quitar picos aislados
    {
        std::vector<float> m ((size_t) numFrames);
        for (int k = 0; k < numFrames; ++k)
        {
            m[(size_t) k] = out.frames[(size_t) k].midi;
            if (k == 0 || k == numFrames - 1) continue;
            const auto& a = out.frames[(size_t) k - 1]; const auto& b = out.frames[(size_t) k]; const auto& c = out.frames[(size_t) k + 1];
            if (a.voiced && b.voiced && c.voiced)
                m[(size_t) k] = std::max (std::min (a.midi, b.midi), std::min (std::max (a.midi, b.midi), c.midi));
        }
        for (int k = 0; k < numFrames; ++k)
            if (out.frames[(size_t) k].voiced) { out.frames[(size_t) k].midi = m[(size_t) k]; out.frames[(size_t) k].f0 = midiToHz (m[(size_t) k]); }
    }

    if (progress != nullptr) progress->store (0.95f);
    segment (out, st);
    if (progress != nullptr) progress->store (1.0f);
    return true;
}

//==============================================================================
void PitchAnalyzer::segment (AnalysisData& data, const Settings& st)
{
    auto& frames = data.frames;
    const int n = (int) frames.size();
    const double framesPerMs = data.sampleRate / data.hop / 1000.0;
    const int minRun    = std::max (3, (int) std::lround (40.0 * framesPerMs));
    const int splitHold = std::max (2, (int) std::lround (st.splitHoldMs * framesPerMs));
    const int minNote   = std::max (3, (int) std::lround (st.minNoteMs * framesPerMs));
    const int medHalf   = std::max (1, (int) std::lround (30.0 * framesPerMs));
    const int dipHalf   = std::max (2, (int) std::lround (60.0 * framesPerMs));

    // Rellena huecos sordos muy cortos dentro de tramos sonoros (falsos negativos)
    for (int k = 1; k < n - 1; ++k)
    {
        if (frames[(size_t) k].voiced || ! frames[(size_t) k - 1].voiced) continue;
        int e = k;
        while (e < n && ! frames[(size_t) e].voiced) ++e;
        if (e < n && e - k <= 2 && std::abs (frames[(size_t) e].midi - frames[(size_t) k - 1].midi) < 1.0f)
            for (int j = k; j < e; ++j)
            {
                const float t = (float) (j - k + 1) / (float) (e - k + 1);
                frames[(size_t) j].midi = frames[(size_t) k - 1].midi + t * (frames[(size_t) e].midi - frames[(size_t) k - 1].midi);
                frames[(size_t) j].f0 = midiToHz (frames[(size_t) j].midi);
                frames[(size_t) j].voiced = true;
            }
        k = e;
    }

    std::vector<Note> notes;

    int k = 0;
    while (k < n)
    {
        if (! frames[(size_t) k].voiced) { ++k; continue; }
        int runEnd = k;
        while (runEnd < n && frames[(size_t) runEnd].voiced) ++runEnd;
        const int a = k, b = runEnd;
        k = runEnd;

        if (b - a < minRun)
        {
            for (int j = a; j < b; ++j) frames[(size_t) j].voiced = false;
            continue;
        }

        // Altura suavizada (mediana ~60 ms) para no cortar por el vibrato
        std::vector<float> sm ((size_t) (b - a));
        for (int i = a; i < b; ++i)
        {
            std::vector<float> win;
            for (int j = std::max (a, i - medHalf); j < std::min (b, i + medHalf + 1); ++j) win.push_back (frames[(size_t) j].midi);
            sm[(size_t) (i - a)] = medianOf (win);
        }

        std::vector<int> cuts;   // inicios de segmento (absolutos)
        cuts.push_back (a);

        // 1) Cortes por cambio sostenido de altura
        double sum = 0.0; int count = 0; int devCount = 0;
        for (int i = a; i < b; ++i)
        {
            const float v = sm[(size_t) (i - a)];
            const float ref = count > 0 ? (float) (sum / count) : v;
            if (count > 0 && std::abs (v - ref) > st.splitSemitones)
            {
                if (++devCount >= splitHold)
                {
                    const int cutAt = i - devCount + 1;
                    cuts.push_back (cutAt);
                    sum = 0.0; count = 0; devCount = 0;
                    for (int j = cutAt; j <= i; ++j) { sum += sm[(size_t) (j - a)]; ++count; }
                }
            }
            else
            {
                devCount = 0;
                sum += v; ++count;
            }
        }

        // 2) Cortes por caída de energía (sílabas repetidas en la misma nota)
        for (int i = a + dipHalf; i < b - dipHalf; ++i)
        {
            const float v = frames[(size_t) i].rmsDb;
            bool isMin = true;
            float leftMax = -200.0f, rightMax = -200.0f;
            for (int j = i - dipHalf; j <= i + dipHalf; ++j)
            {
                if (frames[(size_t) j].rmsDb < v) isMin = false;
                if (j < i) leftMax  = std::max (leftMax,  frames[(size_t) j].rmsDb);
                if (j > i) rightMax = std::max (rightMax, frames[(size_t) j].rmsDb);
            }
            if (isMin && v < leftMax - 9.0f && v < rightMax - 9.0f)
            {
                cuts.push_back (i);
                i += dipHalf;
            }
        }

        std::sort (cuts.begin(), cuts.end());
        cuts.erase (std::unique (cuts.begin(), cuts.end()), cuts.end());

        // Arma segmentos y fusiona los demasiado cortos con el vecino de altura más parecida
        std::vector<Note> segs;
        for (size_t c = 0; c < cuts.size(); ++c)
        {
            Note nt;
            nt.startFrame = cuts[c];
            nt.endFrame = (c + 1 < cuts.size()) ? cuts[c + 1] : b;
            if (nt.endFrame > nt.startFrame) segs.push_back (nt);
        }

        const auto segMedian = [&] (const Note& s) {
            std::vector<float> v;
            for (int j = s.startFrame; j < s.endFrame; ++j) v.push_back (sm[(size_t) (j - a)]);
            return medianOf (v);
        };

        bool merged = true;
        while (merged && segs.size() > 1)
        {
            merged = false;
            for (size_t s = 0; s < segs.size(); ++s)
            {
                if (segs[s].endFrame - segs[s].startFrame >= minNote) continue;
                const float m = segMedian (segs[s]);
                const bool hasL = s > 0, hasR = s + 1 < segs.size();
                const float dl = hasL ? std::abs (segMedian (segs[s - 1]) - m) : 1.0e9f;
                const float dr = hasR ? std::abs (segMedian (segs[s + 1]) - m) : 1.0e9f;
                if (dl <= dr) segs[s - 1].endFrame = segs[s].endFrame;
                else          segs[s + 1].startFrame = segs[s].startFrame;
                segs.erase (segs.begin() + (long) s);
                merged = true;
                break;
            }
        }

        for (auto& s : segs)
        {
            // Centro: mediana ignorando el 15 % inicial y final (transiciones)
            const int len = s.endFrame - s.startFrame;
            const int trim = (int) (len * 0.15f);
            std::vector<float> v;
            for (int j = s.startFrame + trim; j < s.endFrame - trim; ++j) v.push_back (frames[(size_t) j].midi);
            if (v.empty()) for (int j = s.startFrame; j < s.endFrame; ++j) v.push_back (frames[(size_t) j].midi);
            s.centerMidi = medianOf (v);
            notes.push_back (s);
        }
    }

    data.notes = std::move (notes);
    data.rebuildNoteIndex();
}
} // namespace pf
