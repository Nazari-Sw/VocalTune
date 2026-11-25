// Mide la calidad del cambio de altura contra una referencia "cantada" a la altura objetivo.
// Métricas: periodicidad (CMND de YIN en la altura objetivo, menor = más limpio),
// distancia espectral log (dB) entre la salida y la referencia, y error de altura (cents).
#include "../Source/Engine/PitchAnalyzer.h"
#include "../Source/Engine/PsolaRenderer.h"
#include <cstdio>
#include <random>
using namespace pf;

static std::vector<float> voice (double sr, double midi, double dur, double vib, unsigned seed)
{
    std::vector<float> out; double phase = 0; std::mt19937 rng (seed); std::normal_distribution<float> nd (0, 1);
    const double F[4] = { 650, 1080, 2650, 3500 }, B[4] = { 80, 90, 120, 200 }, G[4] = { 1.0, 0.5, 0.25, 0.12 };
    double jit = 0; float lp = 0;
    for (int i = 0; i < (int) (dur * sr); ++i)
    {
        const double t = i / sr;
        jit = 0.999 * jit + 0.001 * nd (rng);                       // micro-variación natural
        const double m = midi + vib * std::sin (2 * M_PI * 5.3 * t) + 0.3 * jit;
        const double f0 = 440.0 * std::pow (2.0, (m - 69) / 12.0);
        phase += f0 / sr;
        float v = 0;
        for (int h = 1; h * f0 < sr / 2 - 500; ++h)
        {
            const double fh = h * f0; double a = 0;
            for (int k = 0; k < 4; ++k) a += G[k] / (1.0 + std::pow ((fh - F[k]) / B[k], 2));
            a = (a + 0.01) / h;                                       // fuente glotal ~ -6 dB/oct
            v += (float) (0.2 * a * std::sin (2 * M_PI * h * phase + 0.3 * h));
        }
        lp = 0.5f * lp + 0.5f * nd (rng);
        const double env = std::min (1.0, std::min (t / 0.03, (dur - t) / 0.05));
        out.push_back ((float) (env * (v + 0.004 * lp)));
    }
    return out;
}

// Envolvente espectral promedio (dB) en bandas de 1/6 de octava entre 150 Hz y 5 kHz
static std::vector<double> envelope (const std::vector<float>& x, double sr, size_t from, size_t to)
{
    const int W = 4096; std::vector<double> acc; int frames = 0;
    std::vector<double> bands; for (double f = 150; f < 5000; f *= std::pow (2.0, 1.0 / 6)) bands.push_back (f);
    acc.assign (bands.size(), 0.0);
    for (size_t s = from; s + W < to; s += W / 2)
    {
        std::vector<double> mag (W / 2);
        for (int k = 1; k < W / 2; k += 1)
        {
            // DFT directa solo en las frecuencias de banda (barato y suficiente)
        }
        for (size_t b = 0; b < bands.size(); ++b)
        {
            double re = 0, im = 0, e = 0;
            for (double f = bands[b] / std::pow (2.0, 1.0 / 12); f < bands[b] * std::pow (2.0, 1.0 / 12); f += sr / W)
            {
                re = im = 0;
                for (int j = 0; j < W; ++j)
                {
                    const double w = 0.5 - 0.5 * std::cos (2 * M_PI * j / W);
                    re += x[s + j] * w * std::cos (2 * M_PI * f * j / sr);
                    im -= x[s + j] * w * std::sin (2 * M_PI * f * j / sr);
                }
                e += re * re + im * im;
            }
            acc[b] += 10 * std::log10 (e + 1e-12);
        }
        ++frames;
        if (frames >= 6) break;
    }
    for (auto& a : acc) a /= std::max (1, frames);
    return acc;
}

int main()
{
    const double sr = 48000.0;
    std::printf ("%-8s %-10s %-12s %-12s %-10s\n", "shift", "pitch err", "periodic.", "(ref)", "spec.dist");
    double totalDist = 0, totalPer = 0;
    for (double shift : { -7.0, -4.0, -2.0, -1.0, -0.5, 0.5, 1.0, 2.0, 4.0, 7.0 })
    {
        for (double baseMidi : { 50.0, 62.0 })
        {
            auto src = voice (sr, baseMidi, 1.2, 0.15, 3);
            auto ref = voice (sr, baseMidi + shift, 1.2, 0.15, 3);
            AnalysisData a; PitchAnalyzer::analyze (src.data(), (int64_t) src.size(), sr, a);
            std::vector<NoteEdit> e (a.notes.size());
            for (size_t i = 0; i < e.size(); ++i) e[i].shift = (float) shift;
            std::vector<float> out; PsolaRenderer::render (a, e, out);

            AnalysisData b; PitchAnalyzer::analyze (out.data(), (int64_t) out.size(), sr, b);
            AnalysisData c; PitchAnalyzer::analyze (ref.data(), (int64_t) ref.size(), sr, c);
            // error de altura medio en la parte estable
            double err = 0; int n = 0;
            for (int k = (int) (0.2 * sr / b.hop); k < (int) (1.0 * sr / b.hop) && k < (int) b.frames.size(); ++k)
                if (b.frames[(size_t) k].voiced) { err += std::abs (b.frames[(size_t) k].midi - (baseMidi + shift + 0.0)); ++n; }
            err = n ? err / n : 99;
            double errRef = 0; int nr = 0;
            for (int k = (int) (0.2 * sr / c.hop); k < (int) (1.0 * sr / c.hop) && k < (int) c.frames.size(); ++k)
                if (c.frames[(size_t) k].voiced) { errRef += std::abs (c.frames[(size_t) k].midi - (baseMidi + shift)); ++nr; }
            errRef = nr ? errRef / nr : 99;
            double errSrc = 0; int ns = 0;
            for (int k = (int) (0.2 * sr / a.hop); k < (int) (1.0 * sr / a.hop) && k < (int) a.frames.size(); ++k)
                if (a.frames[(size_t) k].voiced) { errSrc += std::abs (a.frames[(size_t) k].midi - baseMidi); ++ns; }
            errSrc = ns ? errSrc / ns : 99;
            std::printf ("   [análisis: fuente %.0f ct, referencia %.0f ct]  ", errSrc * 100, errRef * 100);

            // periodicidad: YIN cmnd mínima cerca del período objetivo, promedio
            auto period = [&] (const std::vector<float>& x) {
                const double P = sr / (440.0 * std::pow (2.0, (baseMidi + shift - 69) / 12.0));
                double sum = 0; int cnt = 0;
                for (size_t s = (size_t) (0.2 * sr); s + 4096 < (size_t) (1.0 * sr); s += 1024)
                {
                    const int Wn = 1024; double best = 9;
                    for (int tau = (int) (P * 0.9); tau <= (int) (P * 1.1); ++tau)
                    {
                        double d = 0, e0 = 0;
                        for (int j = 0; j < Wn; ++j) { const double df = x[s + j] - x[s + j + tau]; d += df * df; e0 += x[s + j] * x[s + j] + x[s + j + tau] * x[s + j + tau]; }
                        best = std::min (best, d / (e0 + 1e-12));
                    }
                    sum += best; ++cnt;
                }
                return sum / cnt; };

            const double perOut = period (out), perRef = period (ref);
            auto eo = envelope (out, sr, (size_t) (0.25 * sr), (size_t) (1.0 * sr));
            auto er = envelope (ref, sr, (size_t) (0.25 * sr), (size_t) (1.0 * sr));
            // distancia con la diferencia de nivel global quitada
            double mean = 0; for (size_t i = 0; i < eo.size(); ++i) mean += eo[i] - er[i]; mean /= eo.size();
            double dist = 0; for (size_t i = 0; i < eo.size(); ++i) dist += std::pow (eo[i] - er[i] - mean, 2); dist = std::sqrt (dist / eo.size());
            std::printf ("%+5.1f@%2.0f %6.0f ct %10.4f %10.4f %9.2f dB\n", shift, baseMidi, err * 100, perOut, perRef, dist);
            totalDist += dist; totalPer += perOut;
        }
    }
    std::printf ("PROMEDIO: periodicidad %.4f, distancia espectral %.2f dB\n", totalPer / 20, totalDist / 20);
}
