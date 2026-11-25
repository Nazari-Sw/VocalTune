#include "PsolaRenderer.h"

#include <algorithm>
#include <cmath>

namespace pf
{
namespace
{
    constexpr double pi = 3.14159265358979323846;

    struct FrameCurve
    {
        const AnalysisData& d;
        int nf;
        double frameAt (double t) const { return std::clamp (t / d.hop, 0.0, (double) (nf - 1)); }
        bool voicedAt (double t) const  { return d.frames[(size_t) std::lround (frameAt (t))].voiced; }
        double periodAt (double t) const
        {
            int i = (int) std::lround (frameAt (t));
            for (int k = 0; k < 8; ++k)
            {
                if (i - k >= 0 && d.frames[(size_t) (i - k)].voiced) { i -= k; break; }
                if (i + k < nf && d.frames[(size_t) (i + k)].voiced) { i += k; break; }
            }
            const float f0 = d.frames[(size_t) i].voiced ? d.frames[(size_t) i].f0 : 200.0f;
            return std::clamp (d.sampleRate / f0, d.sampleRate / 1200.0, d.sampleRate / 50.0);
        }
    };
}

//==============================================================================
void PsolaRenderer::computeMarks (AnalysisData& data)
{
    data.marks.clear(); data.markPeriod.clear(); data.markVoiced.clear();
    const auto& x = data.audio;
    const int64_t N = (int64_t) x.size();
    const int nf = (int) data.frames.size();
    if (N < 64 || nf == 0) return;
    const double sr = data.sampleRate;
    const FrameCurve fc { data, nf };

    // Señal suavizada (pasa-bajos de fase cero ~1,2 kHz): marcas estables, sin saltar entre formantes
    std::vector<float> lp (x.begin(), x.end());
    {
        const float a = (float) std::exp (-2.0 * pi * 1200.0 / sr);
        for (int pass = 0; pass < 2; ++pass)
        {
            float z = 0.0f;
            for (int64_t i = 0; i < N; ++i)      { z = (1.0f - a) * lp[(size_t) i] + a * z; lp[(size_t) i] = z; }
            z = 0.0f;
            for (int64_t i = N - 1; i >= 0; --i) { z = (1.0f - a) * lp[(size_t) i] + a * z; lp[(size_t) i] = z; }
        }
    }

    const auto argmaxAbs = [&] (int64_t lo, int64_t hi) {
        lo = std::clamp<int64_t> (lo, 0, N - 1); hi = std::clamp<int64_t> (hi, 0, N - 1);
        int64_t best = lo;
        for (int64_t i = lo; i <= hi; ++i) if (lp[(size_t) i] > lp[(size_t) best]) best = i;
        return best;
    };

    // Siguiente marca: la posición (cerca de un período) cuyo ciclo más se parece al ciclo
    // de la marca anterior. Así todas las marcas caen en el mismo punto de cada ciclo glotal.
    const auto nextBySimilarity = [&] (int64_t prev, double P) -> int64_t
    {
        const int h = std::max (8, (int) (P * 0.5));
        const int64_t lo = prev + (int64_t) (0.8 * P), hi = prev + (int64_t) (1.2 * P);
        if (prev - h < 0 || hi + h >= N) return -1;
        const int stride = P > 160 ? 2 : 1;
        const auto score = [&] (int64_t c) {
            double xy = 0, yy = 0;
            for (int j = -h; j < h; j += stride)
            {
                const double a = lp[(size_t) (prev + j)], b = lp[(size_t) (c + j)];
                xy += a * b; yy += b * b;
            }
            return yy > 0 ? xy / std::sqrt (yy) : -1e9;
        };
        int64_t best = lo; double bestS = -1e18;
        for (int64_t c = lo; c <= hi; c += 2) { const double s = score (c); if (s > bestS) { bestS = s; best = c; } }
        for (int64_t c = std::max (lo, best - 2); c <= std::min (hi, best + 2); ++c)
        { const double s = score (c); if (s > bestS) { bestS = s; best = c; } }
        return best;
    };

    const int64_t unvoicedStep = std::max<int64_t> (32, (int64_t) (0.005 * sr));
    int64_t t = 0, prev = -1;
    bool prevVoiced = false;
    while (true)
    {
        if (prevVoiced)
        {
            const double P = fc.periodAt ((double) prev);
            if (fc.voicedAt ((double) prev + P))
            {
                const int64_t m = nextBySimilarity (prev, P);
                if (m > prev)
                {
                    data.marks.push_back (m); data.markVoiced.push_back (1);
                    prev = m;
                    continue;
                }
            }
            prevVoiced = false;
            t = prev + (int64_t) P;
        }

        if (t >= N) break;
        if (fc.voicedAt ((double) t))
        {
            const double P = fc.periodAt ((double) t);
            int64_t m = argmaxAbs (t, t + (int64_t) P);
            if (! data.marks.empty() && m <= data.marks.back()) m = data.marks.back() + 1;
            if (m >= N) break;
            data.marks.push_back (m); data.markVoiced.push_back (1);
            prev = m; prevVoiced = true;
        }
        else
        {
            data.marks.push_back (t); data.markVoiced.push_back (0);
            prev = t;
            t += unvoicedStep;
        }
    }

    const size_t M = data.marks.size();
    data.markPeriod.resize (M);
    for (size_t i = 0; i < M; ++i)
    {
        int64_t p;
        if (data.markVoiced[i])
            p = (int64_t) std::lround (fc.periodAt ((double) data.marks[i]));
        else
            p = unvoicedStep;
        data.markPeriod[i] = (int) std::clamp<int64_t> (p, 16, (int64_t) (sr / 45.0));
    }
}

//==============================================================================
bool PsolaRenderer::render (const AnalysisData& data, const std::vector<NoteEdit>& edits,
                            std::vector<float>& output, const std::atomic<bool>* cancel)
{
    output.assign (data.audio.begin(), data.audio.end());
    return renderRange (data, edits, output, 0, (int64_t) data.audio.size(), cancel);
}

bool PsolaRenderer::renderRange (const AnalysisData& data, const std::vector<NoteEdit>& edits,
                                 std::vector<float>& output, int64_t rangeStart, int64_t rangeEnd,
                                 const std::atomic<bool>* cancel)
{
    const auto& x = data.audio;
    const int64_t N = (int64_t) x.size();
    const int nf = (int) data.frames.size();
    const int hop = data.hop;
    const double sr = data.sampleRate;

    if (output.size() != x.size()) output.assign (x.begin(), x.end());
    rangeStart = std::clamp<int64_t> (rangeStart, 0, N);
    rangeEnd = std::clamp<int64_t> (rangeEnd, rangeStart, N);
    if (N == 0 || nf == 0 || rangeEnd <= rangeStart) return true;

    // Sin ediciones válidas: el rango queda idéntico al original
    std::copy (x.begin() + rangeStart, x.begin() + rangeEnd, output.begin() + rangeStart);
    if (edits.size() != data.notes.size() || data.marks.size() < 3) return true;

    //==========================================================================
    // 1) Transposición por cuadro (semitonos) = desplazamiento de la nota (con transiciones
    //    suaves de ~70 ms entre notas) + cambio del drift (solo en el cuerpo de la nota)
    std::vector<float> shiftC ((size_t) nf, 0.0f), devC ((size_t) nf, 0.0f), semis ((size_t) nf, 0.0f), mask ((size_t) nf, 0.0f);
    bool any = false;
    for (int n = 0; n < (int) data.notes.size(); ++n)
    {
        const auto& e = edits[(size_t) n];
        if (e.isDefault()) continue;
        any = true;
        const auto& nt = data.notes[(size_t) n];
        for (int k = std::max (0, nt.startFrame); k < std::min (nf, nt.endFrame); ++k)
        {
            shiftC[(size_t) k] = e.shift;
            const auto& fr = data.frames[(size_t) k];
            if (fr.voiced)
                devC[(size_t) k] = (fr.midi - nt.centerMidi) * (e.drift - 1.0f) * driftWeight (data, nt, k);
        }
    }
    if (! any) return true;

    {   // transiciones entre notas: media móvil de ~70 ms sobre el desplazamiento por nota
        const int r = std::max (1, (int) std::lround (0.035 * sr / hop));
        std::vector<double> pre ((size_t) nf + 1, 0.0);
        for (int k = 0; k < nf; ++k) pre[(size_t) k + 1] = pre[(size_t) k] + shiftC[(size_t) k];
        for (int k = 0; k < nf; ++k)
        {
            const int lo = std::max (0, k - r), hi = std::min (nf - 1, k + r);
            const float sm = (float) ((pre[(size_t) hi + 1] - pre[(size_t) lo]) / (hi - lo + 1));
            // dentro de una nota que se toca a sí misma no hace falta suavizar
            const bool interior = data.noteOfFrame[(size_t) lo] == data.noteOfFrame[(size_t) hi]
                                  && data.noteOfFrame[(size_t) k] >= 0;
            semis[(size_t) k] = std::clamp ((interior ? shiftC[(size_t) k] : sm) + devC[(size_t) k], -24.0f, 24.0f);
        }
    }
    for (int k = 0; k < nf; ++k)
        if (std::abs (semis[(size_t) k]) > 1.0e-4f) mask[(size_t) k] = 1.0f;

    {   // máscara: dilatada y suavizada (~20 ms) para mezclar sin clicks con el original
        const int r = std::max (1, (int) std::lround (0.020 * sr / hop));
        std::vector<float> m ((size_t) nf, 0.0f), sm ((size_t) nf);
        for (int k = 0; k < nf; ++k)
            if (mask[(size_t) k] > 0.0f)
                for (int j = std::max (0, k - r); j <= std::min (nf - 1, k + r); ++j) m[(size_t) j] = 1.0f;
        for (int k = 0; k < nf; ++k)
        {
            float acc = 0.0f; int c = 0;
            for (int j = std::max (0, k - r); j <= std::min (nf - 1, k + r); ++j) { acc += m[(size_t) j]; ++c; }
            sm[(size_t) k] = mask[(size_t) k] > 0.0f ? 1.0f : acc / (float) c;
        }
        mask.swap (sm);
    }

    const auto interp = [&] (const std::vector<float>& v, double t) {
        const double f = std::clamp (t / hop, 0.0, (double) (nf - 1));
        const int i = (int) f; const int j = std::min (nf - 1, i + 1);
        const float a = (float) (f - i);
        return v[(size_t) i] + a * (v[(size_t) j] - v[(size_t) i]);
    };

    //==========================================================================
    // 2) Síntesis PSOLA sobre el rango (con margen) y normalización por suma de ventanas
    const auto& marks = data.marks;
    const size_t M = marks.size();
    const int64_t margin = (int64_t) (0.06 * sr);
    const int64_t synStart = std::max<int64_t> (0, rangeStart - margin), synEnd = std::min<int64_t> (N, rangeEnd + margin);
    const int64_t len = synEnd - synStart;
    std::vector<float> y ((size_t) len, 0.0f), wsum ((size_t) len, 0.0f);

    size_t k = (size_t) (std::lower_bound (marks.begin(), marks.end(), synStart) - marks.begin());
    if (k > 0) --k;
    double ts = (double) marks[k];

    while (ts < (double) synEnd)
    {
        if (cancel != nullptr && cancel->load()) return false;

        while (k + 1 < M && std::abs ((double) marks[k + 1] - ts) <= std::abs ((double) marks[k] - ts)) ++k;

        const int Pa = data.markPeriod[k];
        double ratio = 1.0;
        if (data.markVoiced[k] && interp (mask, ts) > 0.0f)
            ratio = std::pow (2.0, interp (semis, ts) / 12.0);
        const double Ps = Pa / ratio;

        // Ventana de 2 períodos; al bajar el tono se alarga (hasta 1,5×) para no dejar huecos
        const int L = (int) std::clamp (std::lround (Ps), (long) Pa, (long) std::lround (1.5 * Pa));
        const int64_t src = marks[k];
        const int64_t dst = (int64_t) std::lround (ts);
        for (int j = -L; j < L; ++j)
        {
            const int64_t s = src + j, d = dst + j - synStart;
            if (s < 0 || s >= N || d < 0 || d >= len) continue;
            const float w = 0.5f + 0.5f * (float) std::cos (pi * j / L);
            y[(size_t) d] += x[(size_t) s] * w;
            wsum[(size_t) d] += w;
        }
        ts += Ps;
    }

    //==========================================================================
    // 3) Mezcla con el original según la máscara (solo dentro del rango pedido)
    for (int64_t i = rangeStart; i < rangeEnd; ++i)
    {
        const float m = interp (mask, (double) i);
        if (m <= 0.0f) continue;
        const int64_t d = i - synStart;
        const float w = wsum[(size_t) d];
        const float wet = w > 1.0e-3f ? y[(size_t) d] / std::max (w, 0.35f) : 0.0f;
        output[(size_t) i] = x[(size_t) i] * (1.0f - m) + wet * m;
    }
    return true;
}
} // namespace pf
