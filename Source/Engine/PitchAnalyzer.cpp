#include "PitchAnalyzer.h"
#include "FFT.h"
#include "PsolaRenderer.h"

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

    // Nivel de cada cuadro (pasada rápida) para las puertas relativas al máximo
    const auto frameRmsDb = [&] (int k)
    {
        double e = 0.0; int c = 0;
        for (int64_t i = (int64_t) k * hop - hop; i < (int64_t) k * hop + hop; ++i)
            if (i >= 0 && i < numSamples) { e += (double) audio[i] * audio[i]; ++c; }
        const double rms = c > 0 ? std::sqrt (e / (2.0 * hop)) : 0.0;
        return rms > 1.0e-6 ? (float) (20.0 * std::log10 (rms)) : -120.0f;
    };
    float maxDb = -120.0f;
    for (int k = 0; k < numFrames; ++k) maxDb = std::max (maxDb, frameRmsDb (k));
    const float strongGate = std::max (st.gateDb, maxDb - st.relGateDb);
    const float trackGate  = std::max (st.gateDb - st.trackExtraDb, maxDb - st.relGateDb - st.trackExtraDb);

    // Mínimo local de la CMND cerca de un período esperado (para seguir la nota anterior)
    const auto localMin = [&] (float expectedTau, int& bestTau)
    {
        const int lo = std::max (tauMin, (int) std::floor (expectedTau * 0.94f));
        const int hi = std::min (tauMax, (int) std::ceil (expectedTau * 1.06f));
        bestTau = -1;
        float v = 2.0f;
        for (int tau = lo; tau <= hi; ++tau)
            if (cmnd[(size_t) tau] < v) { v = cmnd[(size_t) tau]; bestTau = tau; }
        return v;
    };

    // Estimación "cruda" de YIN (sin seguimiento) de cada cuadro: sirve de ancla de octava
    std::vector<float> rawMidi ((size_t) numFrames, 0.0f), rawCmnd ((size_t) numFrames, 1.0f);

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
        const Frame* prev = (k > 0 && out.frames[(size_t) k - 1].voiced) ? &out.frames[(size_t) k - 1] : nullptr;
        if (fr.rmsDb < (prev != nullptr ? trackGate : strongGate)) continue;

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

        // Error típico de YIN: si el 2.º armónico domina (cae sobre el 1.er formante), el primer
        // mínimo está en medio período. Si el doble del período es mucho más periódico, se usa ese.
        for (int pass = 0; pass < 2; ++pass)
        {
            const int dbl = 2 * best;
            if (dbl + 2 > tauMax || cmnd[(size_t) best] < 0.04f) break;
            int bd = dbl; for (int t = dbl - 2; t <= dbl + 2; ++t) if (cmnd[(size_t) t] < cmnd[(size_t) bd]) bd = t;
            if (cmnd[(size_t) bd] < 0.5f * cmnd[(size_t) best]) best = bd; else break;
        }

        const bool strongOk = cmnd[(size_t) best] <= st.voicedMaxCmnd && fr.rmsDb >= strongGate;
        if (fr.rmsDb >= strongGate)
        {
            rawMidi[(size_t) k] = hzToMidi ((float) sampleRate / (float) best);
            rawCmnd[(size_t) k] = cmnd[(size_t) best];
        }

        if (prev != nullptr)
        {
            int trackTau = -1;
            const float trackVal = localMin ((float) sampleRate / prev->f0, trackTau);
            if (trackTau > 0)
            {
                if (strongOk)
                {
                    // Evita saltos de octava (y de octava + quinta): si el candidato es un múltiplo
                    // o submúltiplo del período de la nota en curso y ese período sigue siendo
                    // periódico, se queda con la nota.
                    const float r = (float) best / (float) trackTau;
                    const float q = r >= 1.0f ? r : 1.0f / r;
                    const float n = std::round (q);
                    if (n >= 2.0f && std::abs (q - n) < 0.06f * n && trackVal < st.trackMaxCmnd)
                        best = trackTau;
                }
                else if (trackVal < st.trackMaxCmnd)
                {
                    best = trackTau;   // cola de la nota: más débil o con aire, pero misma altura
                }
                else continue;
            }
            else if (! strongOk) continue;
        }
        else if (! strongOk) continue;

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


    // Corrección de octava: cada cuadro se lleva (por octavas u octava+quinta) a la mediana
    // de las estimaciones crudas más confiables a su alrededor (~130 ms). Así un error al
    // inicio de una nota no se arrastra por el seguimiento, y las colas siguen la nota.
    {
        const int win = std::max (4, (int) std::lround (0.13 * sampleRate / hop));
        std::vector<float> fixedMidi ((size_t) numFrames);
        std::vector<float> pool;
        for (int k = 0; k < numFrames; ++k)
        {
            fixedMidi[(size_t) k] = out.frames[(size_t) k].midi;
            if (! out.frames[(size_t) k].voiced) continue;
            pool.clear();
            for (int j = std::max (0, k - win); j <= std::min (numFrames - 1, k + win); ++j)
                if (rawCmnd[(size_t) j] < 0.12f) pool.push_back (rawMidi[(size_t) j]);
            if (pool.size() < 5) continue;
            const float med = medianOf (pool);
            const float m = out.frames[(size_t) k].midi;
            float bestM = m;
            for (float off : { -24.0f, -19.02f, -12.0f, 12.0f, 19.02f, 24.0f })
                if (std::abs (m + off - med) < std::abs (bestM - med)) bestM = m + off;
            if (std::abs (bestM - med) < std::abs (m - med) - 3.0f) fixedMidi[(size_t) k] = bestM;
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

    if (progress != nullptr) progress->store (0.93f);
    segment (out, st);
    if (progress != nullptr) progress->store (0.96f);
    PsolaRenderer::computeMarks (out);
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

        // Un tramo pegado a otro y a ~1 octava (u octava + quinta) de distancia es un error de
        // octava del detector, no una nota nueva: se lleva a la octava del tramo más largo y se une.
        for (bool changed = true; changed && segs.size() > 1;)
        {
            changed = false;
            for (size_t i = 0; i + 1 < segs.size(); ++i)
            {
                auto& A = segs[i]; auto& Bs = segs[i + 1];
                if (A.endFrame != Bs.startFrame) continue;
                const float diff = segMedian (Bs) - segMedian (A);
                float off = 0.0f;
                bool found = false;
                for (float o : { 12.0f, 19.02f, 24.0f })
                    if (std::abs (std::abs (diff) - o) < 1.0f) { off = diff > 0 ? o : -o; found = true; }
                if (! found) continue;
                const bool fixB = (Bs.endFrame - Bs.startFrame) <= (A.endFrame - A.startFrame);
                const int from = fixB ? Bs.startFrame : A.startFrame, to = fixB ? Bs.endFrame : A.endFrame;
                const float shiftBy = fixB ? -off : off;
                for (int j = from; j < to; ++j)
                {
                    frames[(size_t) j].midi += shiftBy;
                    frames[(size_t) j].f0 = midiToHz (frames[(size_t) j].midi);
                    sm[(size_t) (j - a)] += shiftBy;
                }
                A.endFrame = Bs.endFrame;
                segs.erase (segs.begin() + (long) i + 1);
                changed = true;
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
