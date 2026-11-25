#include "PsolaRenderer.h"

#include <algorithm>
#include <cmath>

namespace pf
{
bool PsolaRenderer::render (const AnalysisData& data, const std::vector<NoteEdit>& edits,
                            std::vector<float>& output, const std::atomic<bool>* cancel)
{
    const auto& x = data.audio;
    const int64_t N = (int64_t) x.size();
    const int nf = (int) data.frames.size();
    const int hop = data.hop;
    const double sr = data.sampleRate;

    output.assign (x.begin(), x.end());
    if (N == 0 || nf == 0 || edits.size() != data.notes.size())
        return true;

    bool anyEdit = false;
    for (auto& e : edits) anyEdit |= ! e.isDefault();
    if (! anyEdit) return true;

    //==========================================================================
    // 1) Curva de transposición por cuadro (en semitonos) y máscara de "editado"
    std::vector<float> semis ((size_t) nf, 0.0f), mask ((size_t) nf, 0.0f);
    for (int k = 0; k < nf; ++k)
    {
        const int ni = data.noteOfFrame[(size_t) k];
        const auto& fr = data.frames[(size_t) k];
        if (ni < 0 || ! fr.voiced) continue;
        const auto& e = edits[(size_t) ni];
        if (e.isDefault()) continue;
        semis[(size_t) k] = std::clamp (targetMidi (fr, data.notes[(size_t) ni], e) - fr.midi, -24.0f, 24.0f);
        mask[(size_t) k] = 1.0f;
    }

    // Suaviza la transposición (~25 ms) para transiciones sin saltos entre notas
    {
        const int r = std::max (1, (int) std::lround (0.0125 * sr / hop));
        std::vector<float> s ((size_t) nf);
        for (int k = 0; k < nf; ++k)
        {
            float acc = 0.0f; int c = 0;
            for (int j = std::max (0, k - r); j <= std::min (nf - 1, k + r); ++j)
                if (data.frames[(size_t) j].voiced) { acc += semis[(size_t) j]; ++c; }
            s[(size_t) k] = c > 0 ? acc / (float) c : 0.0f;
        }
        semis.swap (s);
    }

    // Máscara: dilata ~20 ms y suaviza, para mezclar sin clicks con el original
    {
        const int r = std::max (1, (int) std::lround (0.020 * sr / hop));
        std::vector<float> m ((size_t) nf, 0.0f);
        for (int k = 0; k < nf; ++k)
            if (mask[(size_t) k] > 0.0f)
                for (int j = std::max (0, k - r); j <= std::min (nf - 1, k + r); ++j) m[(size_t) j] = 1.0f;
        std::vector<float> s ((size_t) nf);
        for (int k = 0; k < nf; ++k)
        {
            float acc = 0.0f; int c = 0;
            for (int j = std::max (0, k - r); j <= std::min (nf - 1, k + r); ++j) { acc += m[(size_t) j]; ++c; }
            s[(size_t) k] = acc / (float) c;
        }
        // Garantiza 1 dentro de las zonas editadas
        for (int k = 0; k < nf; ++k) if (mask[(size_t) k] > 0.0f) s[(size_t) k] = 1.0f;
        mask.swap (s);
    }

    const auto frameAt = [&] (double t) { return std::clamp (t / hop, 0.0, (double) (nf - 1)); };
    const auto interp = [&] (const std::vector<float>& v, double t) {
        const double f = frameAt (t);
        const int i = (int) f; const int j = std::min (nf - 1, i + 1);
        const float a = (float) (f - i);
        return v[(size_t) i] + a * (v[(size_t) j] - v[(size_t) i]);
    };
    const auto voicedAt = [&] (double t) {
        const int i = (int) std::lround (frameAt (t));
        return data.frames[(size_t) i].voiced;
    };
    const auto periodAt = [&] (double t) {
        const double f = frameAt (t);
        int i = (int) std::lround (f);
        // busca el cuadro sonoro más cercano
        for (int d = 0; d < 8; ++d)
        {
            if (i - d >= 0 && data.frames[(size_t) (i - d)].voiced) { i -= d; break; }
            if (i + d < nf && data.frames[(size_t) (i + d)].voiced) { i += d; break; }
        }
        const float f0 = data.frames[(size_t) i].voiced ? data.frames[(size_t) i].f0 : 200.0f;
        return std::clamp (sr / f0, sr / 1200.0, sr / 50.0);
    };

    //==========================================================================
    // 2) Señal filtrada (pasa-bajos de fase cero) para ubicar los pulsos glotales
    std::vector<float> lp (x.begin(), x.end());
    {
        const float a = (float) std::exp (-2.0 * 3.14159265358979 * 800.0 / sr);
        for (int pass = 0; pass < 2; ++pass)
        {
            float z = 0.0f;
            for (int64_t i = 0; i < N; ++i)       { z = (1.0f - a) * lp[(size_t) i] + a * z; lp[(size_t) i] = z; }
            z = 0.0f;
            for (int64_t i = N - 1; i >= 0; --i)  { z = (1.0f - a) * lp[(size_t) i] + a * z; lp[(size_t) i] = z; }
        }
    }
    const auto argmaxLp = [&] (int64_t lo, int64_t hi) {
        lo = std::clamp<int64_t> (lo, 0, N - 1); hi = std::clamp<int64_t> (hi, 0, N - 1);
        int64_t best = lo;
        for (int64_t i = lo; i <= hi; ++i) if (lp[(size_t) i] > lp[(size_t) best]) best = i;
        return best;
    };

    //==========================================================================
    // 3) Marcas de análisis: un pulso por ciclo en zonas sonoras, paso fijo en zonas sordas
    std::vector<int64_t> marks;
    std::vector<char> markVoiced;
    {
        const int64_t unvoicedStep = std::max<int64_t> (32, (int64_t) (0.005 * sr));
        int64_t t = 0, prev = -1;
        bool prevVoiced = false;
        while (true)
        {
            if (cancel != nullptr && cancel->load()) return false;

            if (prevVoiced)
            {
                const double P = periodAt ((double) prev);
                const int64_t lo = prev + (int64_t) (0.75 * P), hi = prev + (int64_t) (1.25 * P);
                if (hi >= N) break;
                if (voicedAt ((double) prev + P))
                {
                    const int64_t m = argmaxLp (lo, hi);
                    marks.push_back (m); markVoiced.push_back (1);
                    prev = m;
                    continue;
                }
                prevVoiced = false;
                t = prev + (int64_t) P;
            }

            if (t >= N) break;
            if (voicedAt ((double) t))
            {
                const double P = periodAt ((double) t);
                const int64_t m = argmaxLp (t, t + (int64_t) P);
                if (! marks.empty() && m <= marks.back()) { t += 1; continue; }
                marks.push_back (m); markVoiced.push_back (1);
                prev = m; prevVoiced = true;
            }
            else
            {
                marks.push_back (t); markVoiced.push_back (0);
                prev = t;
                t += unvoicedStep;
            }
        }
    }
    const size_t M = marks.size();
    if (M < 3) return true;

    // Período local de cada marca (semi-distancia a las vecinas)
    std::vector<int> periods (M);
    for (size_t i = 0; i < M; ++i)
    {
        const int64_t l = i > 0 ? marks[i] - marks[i - 1] : marks[1] - marks[0];
        const int64_t r = i + 1 < M ? marks[i + 1] - marks[i] : l;
        periods[i] = (int) std::clamp<int64_t> ((l + r) / 2, 16, (int64_t) (sr / 40.0));
    }

    //==========================================================================
    // 4) Síntesis: granos de 2 períodos con ventana de Hann, re-espaciados según la transposición
    std::vector<float> y ((size_t) N, 0.0f);
    {
        double ts = (double) marks[0];
        size_t k = 0;
        std::vector<float> win;
        int winP = -1;

        while (ts < (double) N)
        {
            if (cancel != nullptr && cancel->load()) return false;

            while (k + 1 < M && std::abs ((double) marks[k + 1] - ts) <= std::abs ((double) marks[k] - ts)) ++k;

            const int P = periods[k];
            double ratio = 1.0;
            if (markVoiced[k] && interp (mask, ts) > 0.0f)
                ratio = std::pow (2.0, interp (semis, ts) / 12.0);

            if (P != winP)
            {
                win.resize ((size_t) (2 * P));
                for (int j = 0; j < 2 * P; ++j)
                    win[(size_t) j] = 0.5f - 0.5f * (float) std::cos (3.14159265358979 * j / P);
                winP = P;
            }

            const int64_t src = marks[k];
            const int64_t dst = (int64_t) std::lround (ts);
            const float scale = (float) (1.0 / ratio);   // densidad de granos ≈ ratio
            for (int j = -P; j < P; ++j)
            {
                const int64_t s = src + j, d = dst + j;
                if (s < 0 || s >= N || d < 0 || d >= N) continue;
                y[(size_t) d] += x[(size_t) s] * win[(size_t) (j + P)] * scale;
            }

            ts += (double) P / ratio;
        }
    }

    //==========================================================================
    // 5) Mezcla: original donde no hay ediciones, PSOLA donde sí
    for (int64_t i = 0; i < N; ++i)
    {
        const float m = interp (mask, (double) i);
        if (m <= 0.0f) continue;
        output[(size_t) i] = x[(size_t) i] * (1.0f - m) + y[(size_t) i] * m;
    }
    return true;
}
} // namespace pf
