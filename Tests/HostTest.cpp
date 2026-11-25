// Simula un DAW: captura, análisis, edición, reproducción, guardado/carga y una captura de la interfaz.
#include <juce_gui_basics/juce_gui_basics.h>
#include "../Source/PluginProcessor.h"
#include "../Source/PluginEditor.h"
#include "../Source/Engine/PitchAnalyzer.h"
#include "../Source/Engine/PsolaRenderer.h"
#include <random>

using namespace juce;

struct FakePlayHead : AudioPlayHead
{
    int64 time = 0; bool playing = true;
    Optional<PositionInfo> getPosition() const override
    {
        PositionInfo p; p.setIsPlaying (playing); p.setTimeInSamples (time); p.setTimeInSeconds (time / 48000.0);
        return p;
    }
};

static std::vector<float> synthVocal (double sr)
{
    struct Seg { float midi, dur, vib, cents; bool silence; };
    std::vector<Seg> segs { {0,.3f,0,0,true}, {57,.5f,0,25,false}, {59,.5f,.3f,-30,false}, {0,.1f,0,0,true},
                            {60,.6f,.25f,15,false}, {62,.4f,0,-40,false}, {64,.8f,.35f,10,false}, {0,.3f,0,0,true} };
    std::vector<float> out; double phase = 0;
    const double F[3] = { 650, 1100, 2500 }, B[3] = { 100, 120, 150 };
    for (auto& s : segs)
    {
        int n = (int) (s.dur * sr);
        for (int i = 0; i < n; ++i)
        {
            double t = i / sr; float v = 0;
            if (! s.silence)
            {
                double m = s.midi + s.cents / 100.0 + s.vib * std::sin (2 * MathConstants<double>::pi * 5.5 * t);
                double f0 = 440.0 * std::pow (2.0, (m - 69) / 12.0);
                phase += f0 / sr;
                double env = std::min (1.0, std::min (t / 0.02, (s.dur - t) / 0.03));
                for (int h = 1; h * f0 < sr / 2 - 500; ++h)
                {
                    double fh = h * f0, a = 0;
                    for (int k = 0; k < 3; ++k) a += 1.0 / (1.0 + std::pow ((fh - F[k]) / B[k], 2)) * (k == 0 ? 1.0 : k == 1 ? 0.6 : 0.3);
                    a = (a + 0.02) / std::pow (h, 0.5);
                    v += (float) (0.12 * a * std::sin (2 * MathConstants<double>::pi * h * phase));
                }
                v *= (float) env;
            }
            out.push_back (v);
        }
    }
    return out;
}

static bool waitFor (VocalTuneAudioProcessor& p, VocalTuneAudioProcessor::Status s, int ms = 20000)
{
    for (int i = 0; i < ms / 10; ++i) { if (p.getStatus() == s) return true; Thread::sleep (10); }
    return false;
}

// Reproduce `audio` empezando en `startTime` del timeline, devuelve la salida (canal 0)
static std::vector<float> play (VocalTuneAudioProcessor& p, FakePlayHead& ph, const std::vector<float>& audio, int64 startTime, int block)
{
    std::vector<float> out;
    AudioBuffer<float> buf (2, block); MidiBuffer midi;
    for (size_t pos = 0; pos < audio.size(); pos += (size_t) block)
    {
        const int n = (int) std::min<size_t> ((size_t) block, audio.size() - pos);
        AudioBuffer<float> b (buf.getArrayOfWritePointers(), 2, n);
        for (int i = 0; i < n; ++i) { b.setSample (0, i, audio[pos + i]); b.setSample (1, i, audio[pos + i]); }
        ph.time = startTime + (int64) pos;
        p.processBlock (b, midi);
        for (int i = 0; i < n; ++i) out.push_back (b.getSample (0, i));
    }
    return out;
}

static void printNotes (const pf::AnalysisData& a)
{
    for (auto& n : a.notes)
        std::printf ("    %6.2f s  %s %+d ct\n", (a.startSample + n.startFrame * (double) a.hop) / a.sampleRate,
                     pf::noteName ((int) std::lround (n.centerMidi)).c_str(), (int) std::lround ((n.centerMidi - std::lround (n.centerMidi)) * 100));
}

int main()
{
    ScopedJuceInitialiser_GUI gui;
    const double sr = 48000.0; const int block = 512;
    auto vocal = synthVocal (sr);
    const int64 songPos = (int64) (12.5 * sr);   // la voz empieza a los 12,5 s del proyecto

    auto proc = std::make_unique<VocalTuneAudioProcessor>();
    FakePlayHead ph;
    proc->setPlayHead (&ph);
    proc->setRateAndBufferSizeDetails (sr, block);
    proc->prepareToPlay (sr, block);

    // 1) Captura en dos pasadas parciales (como reproducir el tramo por partes)
    proc->startCapture();
    const size_t half = vocal.size() / 2;
    std::vector<float> a (vocal.begin(), vocal.begin() + (long) half + 10000), b (vocal.begin() + (long) half, vocal.end());
    auto passA = play (*proc, ph, a, songPos, block);
    auto passB = play (*proc, ph, b, songPos + (int64) half, 333);
    float maxDiff = 0; for (size_t i = 0; i < a.size(); ++i) maxDiff = std::max (maxDiff, std::abs (passA[i] - a[i]));
    std::printf ("Durante la captura la salida = entrada: diferencia máx %g\n", maxDiff);
    proc->stopCapture();
    if (! waitFor (*proc, VocalTuneAudioProcessor::Status::ready)) { std::printf ("FALLO: el análisis no terminó\n"); return 1; }
    auto an = proc->getAnalysis();
    std::printf ("Capturado: inicio %.2f s, %.2f s, %zu notas:\n", an->startSample / sr, an->lengthSeconds(), an->notes.size());
    printNotes (*an);

    // 2) Reproducción sin ediciones: debe ser idéntica
    Thread::sleep (300);
    auto out0 = play (*proc, ph, vocal, songPos, block);
    maxDiff = 0; for (size_t i = 0; i < vocal.size(); ++i) maxDiff = std::max (maxDiff, std::abs (out0[i] - vocal[i]));
    std::printf ("Sin ediciones, diferencia máx: %g\n", maxDiff);

    // 3) Corrección: todo a la nota más cercana de C mayor, aplana el vibrato al 20 %
    proc->key = 0; proc->scale = 1;
    auto edits = proc->getEdits();
    for (size_t i = 0; i < edits.size(); ++i)
    {
        const auto& n = an->notes[i];
        edits[i].shift = (float) pf::scales::nearest (0, 1, n.centerMidi) - n.centerMidi;
        edits[i].drift = 0.2f;
    }
    proc->setEdits (edits, true);
    for (int i = 0; i < 200 && (proc->uiRendering.load() || i < 30); ++i) Thread::sleep (10);
    Thread::sleep (200);
    auto out1 = play (*proc, ph, vocal, songPos, block);
    pf::AnalysisData chk; pf::PitchAnalyzer::analyze (out1.data(), (int64_t) out1.size(), sr, chk);
    std::printf ("Salida corregida, notas detectadas (esperado A3 B3 C4 D4 E4, ~0 ct):\n"); printNotes (chk);

    // 4) Reproducción desplazada (empezar a mitad de la canción) y A/B
    auto partial = play (*proc, ph, std::vector<float> (vocal.begin() + 48000, vocal.end()), songPos + 48000, 256);
    maxDiff = 0; for (size_t i = 0; i < partial.size(); ++i) maxDiff = std::max (maxDiff, std::abs (partial[i] - out1[48000 + i]));
    std::printf ("Play desde la mitad, coincide con el render: diferencia máx %g\n", maxDiff);
    proc->apvts.getParameter ("corrections")->setValueNotifyingHost (0.0f);
    play (*proc, ph, std::vector<float> (vocal.begin(), vocal.begin() + 4800), songPos, block);   // deja pasar el fundido
    auto outOff = play (*proc, ph, vocal, songPos, block);
    maxDiff = 0; for (size_t i = 0; i < vocal.size(); ++i) maxDiff = std::max (maxDiff, std::abs (outOff[i] - vocal[i]));
    std::printf ("Corrections OFF = original: diferencia máx %g\n", maxDiff);
    proc->apvts.getParameter ("corrections")->setValueNotifyingHost (1.0f);

    // 4b) Reproducción interna con FL detenido: PLAY desde la mitad, y escuchar una nota en loop
    {
        ph.playing = false;
        const int64 from = songPos + 48000;
        proc->startPreview (from, -1, false);
        std::vector<float> silence (vocal.size() - 48000, 0.0f);
        auto pv = play (*proc, ph, silence, 0, block);
        // tras el fundido de entrada (8 ms) debe ser igual al render
        maxDiff = 0; for (size_t i = 1000; i < pv.size() - 2000; ++i) maxDiff = std::max (maxDiff, std::abs (pv[i] - out1[48000 + i]));
        std::printf ("PLAY interno (FL detenido) = render corregido: diferencia máx %g, sigue sonando al final: %s\n", maxDiff, proc->isPreviewing() ? "sí" : "no (terminó)");

        const auto& nt = an->notes[2];
        const int64 ns = an->startSample + (int64) nt.startFrame * an->hop - an->hop / 2, ne = an->startSample + (int64) nt.endFrame * an->hop - an->hop / 2;
        proc->startPreview (ns, ne, true);
        auto loopOut = play (*proc, ph, std::vector<float> ((size_t) (3 * (ne - ns)), 0.0f), 0, block);
        const size_t L = (size_t) (ne - ns);
        maxDiff = 0; for (size_t i = 1000; i < L - 500; ++i) maxDiff = std::max (maxDiff, std::abs (loopOut[i + L] - loopOut[i + 2 * L]));
        std::printf ("Escuchar nota en loop: repeticiones idénticas (dif %g), suena: %s\n", maxDiff, proc->isPreviewing() ? "sí" : "no");
        proc->stopPreview();
        auto tail = play (*proc, ph, std::vector<float> (4096, 0.0f), 0, block);
        float lastAbs = 0; for (size_t i = 2048; i < tail.size(); ++i) lastAbs = std::max (lastAbs, std::abs (tail[i]));
        std::printf ("STOP: se detiene con fundido (nivel tras 40 ms: %g), activo: %s\n", lastAbs, proc->isPreviewing() ? "sí" : "no");

        // Si FL empieza a reproducir, la reproducción interna se corta
        proc->startPreview (songPos, -1, false);
        play (*proc, ph, std::vector<float> (2048, 0.0f), 0, block);
        ph.playing = true;
        play (*proc, ph, std::vector<float> (vocal.begin(), vocal.begin() + 2048), songPos, block);
        std::printf ("Al dar play en FL se corta la interna: %s\n", proc->isPreviewing() ? "NO" : "sí");
    }

    // 4c) Render parcial al editar una nota: el resto del audio no cambia
    {
        auto e = proc->getEdits();
        e[0].shift += 1.0f;
        auto t0 = Time::getMillisecondCounterHiRes();
        proc->setEdits (e, false);
        Thread::sleep (30); while (proc->uiRendering.load()) Thread::sleep (2);
        Thread::sleep (150);
        auto t1 = Time::getMillisecondCounterHiRes();
        auto outE = play (*proc, ph, vocal, songPos, block);
        // fuera de la nota 0 (+ margen) debe coincidir con el render anterior
        const size_t endN0 = (size_t) ((an->notes[0].endFrame) * an->hop + (int) (0.2 * sr));
        maxDiff = 0; for (size_t i = endN0; i < outE.size(); ++i) maxDiff = std::max (maxDiff, std::abs (outE[i] - out1[i]));
        // sin clicks: el salto máximo entre muestras no supera al del render completo
        std::vector<float> full; pf::PsolaRenderer::render (*proc->getAnalysis(), e, full);
        float jp = 0, jf = 0; for (size_t i = 1; i < full.size(); ++i) { jp = std::max (jp, std::abs (outE[i] - outE[i-1])); jf = std::max (jf, std::abs (full[i] - full[i-1])); }
        pf::AnalysisData chk; pf::PitchAnalyzer::analyze (outE.data(), (int64_t) outE.size(), sr, chk);
        std::printf ("Render parcial: resto sin cambios (dif %g), salto máx entre muestras %.4f (render completo %.4f), 1.ª nota ahora %s, listo en ~%.0f ms\n",
                     maxDiff, jp, jf, pf::noteName ((int) std::lround (chk.notes[0].centerMidi)).c_str(), t1 - t0 - 150);
        e[0].shift -= 1.0f; proc->setEdits (e, false);
        Thread::sleep (30); while (proc->uiRendering.load()) Thread::sleep (2); Thread::sleep (150);
    }

    // 5) Deshacer / rehacer
    const bool undone = proc->undo();
    const bool isDef = proc->getEdits()[1].isDefault();
    std::printf ("Undo: %s, ediciones por defecto tras undo: %s\n", undone ? "ok" : "falló", isDef ? "sí" : "no");
    proc->redo();

    // 6) Guardar y cargar en una instancia nueva
    MemoryBlock state; proc->getStateInformation (state);
    std::printf ("Estado guardado: %.1f KB (audio %.2f s en FLAC)\n", state.getSize() / 1024.0, an->lengthSeconds());

    auto proc2 = std::make_unique<VocalTuneAudioProcessor>();
    FakePlayHead ph2; proc2->setPlayHead (&ph2);
    proc2->setRateAndBufferSizeDetails (sr, block); proc2->prepareToPlay (sr, block);
    proc2->setStateInformation (state.getData(), (int) state.getSize());
    MemoryBlock stateDuring; proc2->getStateInformation (stateDuring);   // guardar mientras re-analiza
    std::printf ("Guardar durante el re-análisis conserva el audio: %s\n", stateDuring.getSize() > state.getSize() / 2 ? "sí" : "NO");
    if (! waitFor (*proc2, VocalTuneAudioProcessor::Status::ready)) { std::printf ("FALLO: carga\n"); return 1; }
    Thread::sleep (400);
    auto e2 = proc2->getEdits(); auto e1 = proc->getEdits();
    bool same = e1.size() == e2.size();
    for (size_t i = 0; same && i < e1.size(); ++i) same = std::abs (e1[i].shift - e2[i].shift) < 1e-4f && std::abs (e1[i].drift - e2[i].drift) < 1e-4f;
    std::printf ("Tras cargar: escala %d, ediciones restauradas: %s\n", proc2->scale.load(), same ? "sí" : "NO");
    auto out2 = play (*proc2, ph2, vocal, songPos, block);
    maxDiff = 0; for (size_t i = 0; i < out2.size(); ++i) maxDiff = std::max (maxDiff, std::abs (out2[i] - out1[i]));
    std::printf ("Render tras cargar vs original: diferencia máx %g\n", maxDiff);

    // 7) Captura de la interfaz
    {
        ph.time = songPos + (int64) (1.4 * sr); ph.playing = false;
        std::unique_ptr<AudioProcessorEditor> ed (proc->createEditor());
        auto* pe = dynamic_cast<VocalTuneAudioProcessorEditor*> (ed.get());
        ed->setSize (1180, 740);
        auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f);
        File ("ui.png").deleteFile();
        FileOutputStream fos (File ("ui.png")); PNGImageFormat().writeImageToStream (img, fos);
        ed->setSize (960, 600);
        img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f);
        File ("ui_small.png").deleteFile();
        FileOutputStream fos2 (File ("ui_small.png")); PNGImageFormat().writeImageToStream (img, fos2);
        (void) pe;
    }
    {
        auto p3 = std::make_unique<VocalTuneAudioProcessor>();
        p3->prepareToPlay (sr, block);
        std::unique_ptr<AudioProcessorEditor> ed (p3->createEditor());
        ed->setSize (1180, 740);
        auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f);
        File ("ui_empty.png").deleteFile();
        FileOutputStream fos (File ("ui_empty.png")); PNGImageFormat().writeImageToStream (img, fos);
    }

    // Guarda WAVs para escuchar
    for (auto [name, data] : { std::pair<const char*, std::vector<float>*> { "vocal_original.wav", &vocal }, { "vocal_corregida.wav", &out1 } })
    {
        File f (name); f.deleteFile();
        WavAudioFormat wav;
        std::unique_ptr<AudioFormatWriter> w (wav.createWriterFor (new FileOutputStream (f), sr, 1, 24, {}, 0));
        AudioBuffer<float> bb (1, (int) data->size()); bb.copyFrom (0, 0, data->data(), (int) data->size());
        w->writeFromAudioSampleBuffer (bb, 0, bb.getNumSamples());
    }
    proc->setPlayHead (nullptr); proc2->setPlayHead (nullptr);
    std::printf ("OK\n");
    return 0;
}
