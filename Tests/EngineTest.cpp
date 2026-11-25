// Prueba del motor sin JUCE: sintetiza una "voz", la analiza, edita y re-analiza.
#include "../Source/Engine/PitchAnalyzer.h"
#include "../Source/Engine/PsolaRenderer.h"
#include <cstdio>
#include <random>
#include <chrono>
using namespace pf;

struct Seg { float midi; float dur; float vibrato; float detuneCents; bool silence; bool noise; };

static std::vector<float> synth (double sr, const std::vector<Seg>& segs)
{
    std::vector<float> out; double phase = 0; std::mt19937 rng (1); std::normal_distribution<float> nd (0, 1);
    const double F[3] = { 700, 1220, 2600 }, B[3] = { 110, 120, 160 };
    double t0 = 0;
    for (auto& s : segs)
    {
        int n = (int) (s.dur * sr);
        for (int i = 0; i < n; ++i)
        {
            double t = i / sr; float v = 0;
            if (s.noise) v = 0.05f * nd (rng);
            else if (! s.silence)
            {
                double m = s.midi + s.detuneCents / 100.0 + s.vibrato * std::sin (2 * M_PI * 5.5 * t);
                double f0 = 440.0 * std::pow (2.0, (m - 69) / 12.0);
                phase += f0 / sr;
                double env = std::min (1.0, std::min (t / 0.02, (s.dur - t) / 0.03));
                for (int h = 1; h * f0 < sr / 2 - 500; ++h)
                {
                    double fh = h * f0, a = 0;
                    for (int k = 0; k < 3; ++k) a += 1.0 / (1.0 + std::pow ((fh - F[k]) / B[k], 2)) * (k == 0 ? 1.0 : k == 1 ? 0.6 : 0.3);
                    a = (a + 0.02) / std::pow (h, 0.5);
                    v += (float) (0.12 * a * std::sin (2 * M_PI * h * phase));
                }
                v *= (float) env;
            }
            out.push_back (v);
        }
        t0 += s.dur;
    }
    return out;
}

static void printNotes (const AnalysisData& a, const char* title)
{
    std::printf ("%s: %zu notas\n", title, a.notes.size());
    for (auto& n : a.notes)
        std::printf ("  %6.3f-%6.3f s  centro %.2f (%s %+d ct)\n", a.frameToSeconds (n.startFrame), a.frameToSeconds (n.endFrame),
                     n.centerMidi, noteName ((int) std::lround (n.centerMidi)).c_str(), (int) std::lround ((n.centerMidi - std::lround (n.centerMidi)) * 100));
}

int main()
{
    for (double sr : { 44100.0, 48000.0, 96000.0 })
    {
        std::printf ("==== sr %.0f ====\n", sr);
        auto audio = synth (sr, {
            { 0, 0.2f, 0, 0, true, false },
            { 57, 0.45f, 0.0f, 0, false, false },    // A3
            { 60, 0.45f, 0.0f, 32, false, false },   // C4 +32 ct (desafinada)
            { 0, 0.08f, 0, 0, false, true },         // consonante "s"
            { 62, 0.7f, 0.35f, -20, false, false },  // D4 -20 ct con vibrato
            { 0, 0.15f, 0, 0, true, false },
            { 64, 0.3f, 0.0f, 0, false, false },     // E4
            { 64, 0.3f, 0.0f, 0, false, false },     // E4 repetida (mismo pitch, continuo)
            { 0, 0.2f, 0, 0, true, false } });

        AnalysisData a; a.startSample = 0;
        auto t1 = std::chrono::steady_clock::now();
        PitchAnalyzer::analyze (audio.data(), (int64_t) audio.size(), sr, a);
        auto t2 = std::chrono::steady_clock::now();
        std::printf ("análisis: %.1f ms para %.2f s de audio\n", std::chrono::duration<double, std::milli> (t2 - t1).count(), audio.size() / sr);
        printNotes (a, "original");

        // Ediciones: centra cada nota en el semitono más cercano, aplana el vibrato y sube +3 la última
        std::vector<NoteEdit> edits (a.notes.size());
        for (size_t i = 0; i < a.notes.size(); ++i)
        {
            edits[i].shift = std::round (a.notes[i].centerMidi) - a.notes[i].centerMidi;
            edits[i].drift = 0.2f;
        }
        if (! edits.empty()) edits.back().shift += 3.0f;

        std::vector<float> out;
        t1 = std::chrono::steady_clock::now();
        PsolaRenderer::render (a, edits, out);
        t2 = std::chrono::steady_clock::now();
        std::printf ("render: %.1f ms\n", std::chrono::duration<double, std::milli> (t2 - t1).count());

        AnalysisData b; PitchAnalyzer::analyze (out.data(), (int64_t) out.size(), sr, b);
        printNotes (b, "corregido (esperado: A3, C4, D4, E4, G4 todos ~0 ct)");

        // Desviación estándar de la altura dentro de la nota con vibrato, antes y después
        auto stdev = [] (const AnalysisData& d, float lo, float hi) {
            double s = 0, s2 = 0; int c = 0;
            for (auto& n : d.notes) if (n.centerMidi > lo && n.centerMidi < hi)
                for (int k = n.startFrame + 10; k < n.endFrame - 10; ++k) if (d.frames[k].voiced) { s += d.frames[k].midi; s2 += d.frames[k].midi * d.frames[k].midi; ++c; }
            return c ? std::sqrt (s2 / c - (s / c) * (s / c)) : -1.0; };
        std::printf ("vibrato D4 (desv. estándar semitonos): antes %.3f, después %.3f (drift 0.2 → esperado ~%.3f)\n",
                     stdev (a, 61, 63), stdev (b, 61.5, 62.5), 0.2 * stdev (a, 61, 63));

        // Peak y rms de salida vs entrada
        double pe = 0, po = 0, re = 0, ro = 0;
        for (size_t i = 0; i < out.size(); ++i) { pe = std::max (pe, (double) std::abs (audio[i])); po = std::max (po, (double) std::abs (out[i])); re += audio[i]*audio[i]; ro += out[i]*out[i]; }
        std::printf ("pico in %.3f out %.3f | rms in %.4f out %.4f\n", pe, po, std::sqrt (re / audio.size()), std::sqrt (ro / out.size()));

        // Sin ediciones: salida idéntica
        std::vector<NoteEdit> none (a.notes.size()); std::vector<float> same;
        PsolaRenderer::render (a, none, same);
        double maxDiff = 0; for (size_t i = 0; i < same.size(); ++i) maxDiff = std::max (maxDiff, (double) std::abs (same[i] - audio[i]));
        std::printf ("sin ediciones, diferencia máxima: %g\n", maxDiff);

        if (sr == 48000.0)
        {
            FILE* f = std::fopen ("test_in.raw", "wb"); std::fwrite (audio.data(), 4, audio.size(), f); std::fclose (f);
            f = std::fopen ("test_out.raw", "wb"); std::fwrite (out.data(), 4, out.size(), f); std::fclose (f);
        }
    }
}
