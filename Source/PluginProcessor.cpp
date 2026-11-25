#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "Engine/PitchAnalyzer.h"
#include "Engine/PsolaRenderer.h"

using namespace juce;

namespace
{
    constexpr double maxTimelineHours  = 4.0;    // posición máxima en la línea de tiempo que se puede capturar
    constexpr double maxCaptureMinutes = 30.0;   // audio total capturable
    constexpr int    reserveChunks     = 48;     // bloques libres que se mantienen listos (~30 s)
    constexpr size_t maxUndo           = 200;
}

//==============================================================================
VocalTuneAudioProcessor::VocalTuneAudioProcessor()
    : AudioProcessor (BusesProperties()
                        .withInput  ("Input",  AudioChannelSet::stereo(), true)
                        .withOutput ("Output", AudioChannelSet::stereo(), true)),
      Thread ("Vocal Tune worker"),
      apvts (*this, nullptr, "PARAMS", createLayout())
{
    correctionsParam = apvts.getRawParameterValue ("corrections");
    startThread (Thread::Priority::low);
}

VocalTuneAudioProcessor::~VocalTuneAudioProcessor()
{
    cancelWork = true;
    signalThreadShouldExit();
    notify();
    stopThread (5000);
}

AudioProcessorValueTreeState::ParameterLayout VocalTuneAudioProcessor::createLayout()
{
    AudioProcessorValueTreeState::ParameterLayout layout;
    layout.add (std::make_unique<AudioParameterBool> (ParameterID { "corrections", 1 }, "Corrections", true));
    return layout;
}

bool VocalTuneAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    if (out != AudioChannelSet::mono() && out != AudioChannelSet::stereo()) return false;
    return layouts.getMainInputChannelSet() == out;
}

void VocalTuneAudioProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    hostSampleRate = sampleRate;
    monoScratch.assign ((size_t) jmax (samplesPerBlock, 4096), 0.0f);
    wetSmoother.reset (sampleRate, 0.02);
    previewGain.reset (sampleRate, 0.008);
    wetSmoother.setCurrentAndTargetValue (correctionsParam->load() > 0.5f ? 1.0f : 0.0f);
}

//==============================================================================
void VocalTuneAudioProcessor::processBlock (AudioBuffer<float>& buffer, MidiBuffer&)
{
    ScopedNoDenormals noDenormals;
    const int numIn = getTotalNumInputChannels(), numOut = getTotalNumOutputChannels();
    const int n = buffer.getNumSamples();
    for (int ch = numIn; ch < numOut; ++ch) buffer.clear (ch, 0, n);

    bool playing = false, hasTime = false;
    int64_t time = 0;
    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
        {
            playing = pos->getIsPlaying();
            if (auto t = pos->getTimeInSamples()) { time = *t; hasTime = true; }
        }
    uiHostPlaying = playing;
    uiNoTimeInfo = ! hasTime;

    // Toma la última versión renderizada (sin bloquear el hilo de audio)
    {
        const SpinLock::ScopedTryLockType lock (publishLock);
        if (lock.isLocked() && audioThreadRendered != published)
            audioThreadRendered = published;
    }

    const Rendered* r = audioThreadRendered.get();
    const bool srOk = r != nullptr && std::abs (r->sampleRate - hostSampleRate.load()) < 1.0;
    uiSampleRateMismatch = r != nullptr && ! srOk;
    wetSmoother.setTargetValue (correctionsParam->load() > 0.5f ? 1.0f : 0.0f);

    //--------------------------------------------------------------------------
    // Reproducción interna (botón PLAY / escuchar nota): suena con FL detenido
    switch (previewCommand.exchange (0))
    {
        case 1:
            if (srOk)
            {
                const int64_t size = (int64_t) r->data.size();
                previewStart = jlimit<int64_t> (r->start, r->start + size, previewReqStart.load());
                const int64_t reqEnd = previewReqEnd.load();
                previewEnd = reqEnd < 0 ? r->start + size : jlimit<int64_t> (previewStart, r->start + size, reqEnd);
                previewPos = previewStart;
                previewLoop = previewReqLoop.load();
                previewActive = true;
                previewStopping = false;
                previewGain.setCurrentAndTargetValue (0.0f);
                previewGain.setTargetValue (1.0f);
            }
            break;
        case 2:
            if (previewActive) { previewStopping = true; previewGain.setTargetValue (0.0f); }
            break;
        default: break;
    }

    if (previewActive && (playing || ! srOk || captureArmed.load()))
        previewActive = false;   // FL toma el control

    if (previewActive)
    {
        buffer.clear();
        const auto& dry = r->source->audio;
        const int64_t size = (int64_t) r->data.size();
        for (int i = 0; i < n; ++i)
        {
            if (previewPos >= previewEnd)
            {
                if (previewLoop && ! previewStopping && previewEnd > previewStart) previewPos = previewStart;
                else if (! previewStopping) { previewStopping = true; previewGain.setTargetValue (0.0f); }
            }
            const float g = previewGain.getNextValue();
            const float wg = wetSmoother.getNextValue();
            const int64_t idx = previewPos - r->start;
            if (previewPos < previewEnd && idx >= 0 && idx < size && idx < (int64_t) dry.size())
            {
                const float d = dry[(size_t) idx];
                const float v = (d + (r->data[(size_t) idx] - d) * wg) * g;
                for (int ch = 0; ch < numOut; ++ch) buffer.getWritePointer (ch)[i] = v;
            }
            if (previewPos < previewEnd) ++previewPos;
        }
        if (previewStopping && ! previewGain.isSmoothing()) previewActive = false;
        uiPlayheadSample = previewPos;
        uiPreviewing = previewActive;
        uiPlaying = true;
        return;
    }
    uiPreviewing = false;
    uiPlaying = playing;
    if (hasTime) uiPlayheadSample = time;

    //--------------------------------------------------------------------------
    // Captura: graba en mono lo que reproduce el DAW, en su posición del timeline
    if (playing && hasTime && numIn > 0)
    {
        capturingNow.store (true);
        if (captureArmed.load())
        {
            for (int offset = 0; offset < n;)
            {
                const int len = jmin (n - offset, (int) monoScratch.size());
                const float gain = 1.0f / (float) numIn;
                for (int i = 0; i < len; ++i)
                {
                    float s = 0.0f;
                    for (int ch = 0; ch < numIn; ++ch) s += buffer.getReadPointer (ch)[offset + i];
                    monoScratch[(size_t) i] = s * gain;
                }
                if (! store.write (time + offset, monoScratch.data(), len))
                    uiCaptureOverflow = true;
                offset += len;
            }
            capturingNow.store (false);
            return;   // durante la captura se escucha la señal original
        }
        capturingNow.store (false);
    }

    //--------------------------------------------------------------------------
    // Reproducción de FL: reemplaza la señal por la versión corregida dentro de la zona capturada
    if (! (playing && hasTime && srOk))
    {
        wetSmoother.skip (n);
        return;
    }

    const int64_t size = (int64_t) r->data.size();
    for (int i = 0; i < n; ++i)
    {
        const float g = wetSmoother.getNextValue();
        const int64_t idx = time + i - r->start;
        if (idx < 0 || idx >= size) continue;
        const float wet = r->data[(size_t) idx];
        for (int ch = 0; ch < numOut; ++ch)
        {
            float* d = buffer.getWritePointer (ch);
            d[i] += (wet - d[i]) * g;
        }
    }
}

//==============================================================================
void VocalTuneAudioProcessor::startCapture()
{
    if (status == Status::analyzing || captureArmed) return;

    const double sr = hostSampleRate.load();
    const ScopedLock jl (jobLock);
    store.prepare ((int64_t) (sr * 3600.0 * maxTimelineHours), (int64_t) (sr * 60.0 * maxCaptureMinutes));

    // Si ya hay audio analizado, se sigue capturando encima (las ediciones se conservan)
    if (auto a = getAnalysis())
        if (std::abs (a->sampleRate - sr) < 1.0)
            store.preload (a->startSample, a->audio);

    store.topUp (reserveChunks);
    uiCaptureOverflow = false;
    uiCapturedSeconds = 0.0;
    captureArmed = true;
    status = Status::capturing;
    notify();
}

void VocalTuneAudioProcessor::startPreview (int64_t fromSample, int64_t toSample, bool loop)
{
    if (captureArmed) return;
    previewReqStart = fromSample;
    previewReqEnd = toSample;
    previewReqLoop = loop;
    previewCommand = 1;
    uiPreviewing = true;
}

void VocalTuneAudioProcessor::stopPreview()
{
    previewCommand = 2;
}

void VocalTuneAudioProcessor::stopCapture()
{
    if (! captureArmed) return;
    captureArmed = false;
    {
        const ScopedLock sl (jobLock);
        analysisFromCapture = true;
    }
    uiAnalysisProgress = 0.0f;
    status = Status::analyzing;
    notify();
}

void VocalTuneAudioProcessor::clearAll()
{
    captureArmed = false;
    cancelWork = true;
    {
        const ScopedLock sl (jobLock);
        analysisFromCapture = false;
        analysisFromState = false;
        stateAudio.clear();
    }
    // Espera a que el hilo de fondo suelte el trabajo en curso
    const ScopedLock sl (jobLock);
    while (capturingNow.load()) Thread::yield();
    store.clear();
    {
        const ScopedLock dl (dataLock);
        pendingStateRoot = {};
        analysis.reset();
        edits.clear();
        undoStack.clear();
        redoStack.clear();
        encodedAudio.reset();
    }
    renderDirty = true;
    status = Status::empty;
    ++dataVersion;
    notify();
}

//==============================================================================
std::shared_ptr<const pf::AnalysisData> VocalTuneAudioProcessor::getAnalysis() const
{
    const ScopedLock sl (dataLock);
    return analysis;
}

std::vector<pf::NoteEdit> VocalTuneAudioProcessor::getEdits() const
{
    const ScopedLock sl (dataLock);
    return edits;
}

void VocalTuneAudioProcessor::setEdits (const std::vector<pf::NoteEdit>& newEdits, bool undoable)
{
    {
        const ScopedLock sl (dataLock);
        if (analysis == nullptr || newEdits.size() != analysis->notes.size()) return;
        if (newEdits == edits) return;
        if (undoable)
        {
            undoStack.push_back (edits);
            if (undoStack.size() > maxUndo) undoStack.erase (undoStack.begin());
            redoStack.clear();
        }
        edits = newEdits;
    }
    renderDirty = true;
    notify();
}

void VocalTuneAudioProcessor::beginUndoGroup()
{
    const ScopedLock sl (dataLock);
    if (analysis == nullptr) return;
    undoStack.push_back (edits);
    if (undoStack.size() > maxUndo) undoStack.erase (undoStack.begin());
    redoStack.clear();
}

bool VocalTuneAudioProcessor::undo()
{
    {
        const ScopedLock sl (dataLock);
        // descarta puntos de deshacer que no cambian nada
        while (! undoStack.empty() && undoStack.back() == edits) undoStack.pop_back();
        if (undoStack.empty()) return false;
        redoStack.push_back (edits);
        edits = undoStack.back();
        undoStack.pop_back();
    }
    ++dataVersion;
    renderDirty = true;
    notify();
    return true;
}

bool VocalTuneAudioProcessor::redo()
{
    {
        const ScopedLock sl (dataLock);
        if (redoStack.empty()) return false;
        undoStack.push_back (edits);
        edits = redoStack.back();
        redoStack.pop_back();
    }
    ++dataVersion;
    renderDirty = true;
    notify();
    return true;
}

//==============================================================================
void VocalTuneAudioProcessor::run()
{
    while (! threadShouldExit())
    {
        if (captureArmed)
        {
            const ScopedLock jl (jobLock);
            store.topUp (reserveChunks);
            if (store.hasData())
                uiCapturedSeconds = (double) (store.getEnd() - store.getStart()) / hostSampleRate.load();
        }

        bool fromCapture = false, fromState = false;
        std::vector<float> loadedAudio;
        int64_t loadedStart = 0;
        double loadedSr = 0.0;
        std::shared_ptr<pf::AnalysisData> oldNotes;
        std::vector<pf::NoteEdit> oldEdits;
        MemoryBlock loadedEncoded;
        {
            const ScopedLock sl (jobLock);
            cancelWork = false;
            fromCapture = std::exchange (analysisFromCapture, false);
            fromState = std::exchange (analysisFromState, false);
            if (fromState)
            {
                loadedAudio.swap (stateAudio);
                loadedEncoded = std::move (stateEncoded);
                loadedStart = stateStart;
                loadedSr = stateSampleRate;
                oldNotes = stateOldNotes;
                oldEdits = stateEdits;
            }

            if (fromCapture)
            {
                while (capturingNow.load()) Thread::yield();
                if (store.hasData())
                {
                    auto audio = store.extract();
                    const int64_t start = store.getStart();
                    store.clear();
                    const ScopedUnlock ul (jobLock);
                    runAnalysis (std::move (audio), start, hostSampleRate.load(), getAnalysis(), getEdits());
                }
                else
                {
                    status = getAnalysis() != nullptr ? Status::ready : Status::empty;
                }
            }
        }

        if (fromState && ! loadedAudio.empty())
            runAnalysis (std::move (loadedAudio), loadedStart, loadedSr, oldNotes, oldEdits, std::move (loadedEncoded));

        if (renderDirty.exchange (false))
            runRender();

        // Libera versiones renderizadas que ya nadie usa (nunca en el hilo de audio)
        keepAlive.erase (std::remove_if (keepAlive.begin(), keepAlive.end(),
                                         [] (const Rendered::Ptr& p) { return p->getReferenceCount() <= 1; }),
                         keepAlive.end());

        wait (captureArmed ? 20 : 100);
    }
}

void VocalTuneAudioProcessor::runAnalysis (std::vector<float> audio, int64_t start, double sr,
                                           std::shared_ptr<const pf::AnalysisData> previous,
                                           std::vector<pf::NoteEdit> previousEdits,
                                           MemoryBlock encoded)
{
    status = Status::analyzing;
    uiAnalysisProgress = 0.0f;

    // Se analiza exactamente el audio que se guarda en el proyecto (FLAC 24 bits),
    // así al reabrir el proyecto el análisis y el render son idénticos.
    if (encoded.getSize() == 0)
    {
        encoded = encodeAudio (audio, sr);
        std::vector<float> decoded;
        double decodedSr = sr;
        if (decodeAudio (encoded, decoded, decodedSr) && decoded.size() == audio.size())
            audio.swap (decoded);
    }
    if (cancelWork) return;

    auto a = std::make_shared<pf::AnalysisData>();
    a->startSample = start;
    if (! pf::PitchAnalyzer::analyze (audio.data(), (int64_t) audio.size(), sr, *a, {}, &uiAnalysisProgress, &cancelWork))
        return;   // cancelado (Clear)

    std::vector<pf::NoteEdit> newEdits (a->notes.size());
    if (previous != nullptr)
        newEdits = pf::remapEdits (*previous, previousEdits, *a);

    if (cancelWork) return;

    {
        const ScopedLock sl (dataLock);
        analysis = a;
        edits = std::move (newEdits);
        undoStack.clear();
        redoStack.clear();
        encodedAudio = std::move (encoded);
        pendingStateRoot = {};
    }
    status = Status::ready;
    ++dataVersion;
    renderDirty = true;
}

void VocalTuneAudioProcessor::runRender()
{
    std::shared_ptr<const pf::AnalysisData> a;
    std::vector<pf::NoteEdit> e;
    {
        const ScopedLock sl (dataLock);
        a = analysis;
        e = edits;
    }

    if (a == nullptr)
    {
        lastRendered = nullptr;
        lastRenderedEdits.clear();
        publish (nullptr);
        return;
    }

    Rendered::Ptr r (new Rendered());
    r->start = a->startSample;
    r->sampleRate = a->sampleRate;
    r->source = a;

    uiRendering = true;
    bool ok = false;
    if (lastRendered != nullptr && lastRendered->source == a && lastRenderedEdits.size() == e.size())
    {
        // Render parcial: solo las notas que cambiaron (más un margen para las transiciones)
        int64_t lo = INT64_MAX, hi = -1;
        for (size_t i = 0; i < e.size(); ++i)
            if (e[i] != lastRenderedEdits[i])
            {
                lo = jmin (lo, (int64_t) a->notes[i].startFrame * a->hop);
                hi = jmax (hi, (int64_t) a->notes[i].endFrame * a->hop);
            }
        if (hi < 0) { uiRendering = false; return; }   // nada cambió

        // Extiende el tramo sobre notas vecinas corregidas (antes o ahora) que lo toquen, para que
        // los bordes caigan donde no hay corrección y el empalme con el render anterior sea perfecto.
        const int64_t gap = (int64_t) (0.12 * a->sampleRate);
        for (bool grew = true; grew;)
        {
            grew = false;
            for (size_t i = 0; i < e.size(); ++i)
            {
                if (e[i].isDefault() && lastRenderedEdits[i].isDefault()) continue;
                const int64_t s0 = (int64_t) a->notes[i].startFrame * a->hop, s1 = (int64_t) a->notes[i].endFrame * a->hop;
                if (s1 + gap >= lo && s0 - gap <= hi && (s0 < lo || s1 > hi))
                {
                    lo = jmin (lo, s0); hi = jmax (hi, s1);
                    grew = true;
                }
            }
        }
        const int64_t margin = (int64_t) (0.15 * a->sampleRate);
        r->data = lastRendered->data;
        ok = pf::PsolaRenderer::renderRange (*a, e, r->data, lo - margin, hi + margin, &cancelWork);
    }
    else
    {
        ok = pf::PsolaRenderer::render (*a, e, r->data, &cancelWork);
    }
    uiRendering = false;

    if (ok)
    {
        lastRendered = r;
        lastRenderedEdits = e;
        publish (r);
    }
}

void VocalTuneAudioProcessor::publish (Rendered::Ptr r)
{
    if (r != nullptr) keepAlive.push_back (r);
    const SpinLock::ScopedLockType sl (publishLock);
    published = r;
}

//==============================================================================
MemoryBlock VocalTuneAudioProcessor::encodeAudio (const std::vector<float>& audio, double sr)
{
    MemoryBlock block;
    if (audio.empty()) return block;

    float peak = 0.0f;
    for (auto s : audio) peak = jmax (peak, std::abs (s));
    const float gain = peak > 0.999f ? 0.999f / peak : 1.0f;

    auto* mos = new MemoryOutputStream (block, false);
    FlacAudioFormat flac;
    std::unique_ptr<AudioFormatWriter> writer (flac.createWriterFor (mos, sr, 1, 24, {}, 5));
    if (writer == nullptr) { delete mos; return {}; }

    AudioBuffer<float> chunk (1, 65536);
    for (size_t pos = 0; pos < audio.size();)
    {
        const int len = (int) jmin<size_t> (65536, audio.size() - pos);
        for (int i = 0; i < len; ++i) chunk.setSample (0, i, audio[pos + (size_t) i] * gain);
        writer->writeFromAudioSampleBuffer (chunk, 0, len);
        pos += (size_t) len;
    }
    writer.reset();   // cierra y vacía el flujo

    // Guarda la ganancia al inicio (4 bytes) para recuperar niveles > 0 dBFS
    MemoryBlock withGain;
    const float inv = 1.0f / gain;
    withGain.append (&inv, sizeof (float));
    withGain.append (block.getData(), block.getSize());
    return withGain;
}

bool VocalTuneAudioProcessor::decodeAudio (const MemoryBlock& block, std::vector<float>& out, double& sr)
{
    if (block.getSize() <= sizeof (float)) return false;
    float inv = 1.0f;
    std::memcpy (&inv, block.getData(), sizeof (float));

    FlacAudioFormat flac;
    std::unique_ptr<AudioFormatReader> reader (flac.createReaderFor (
        new MemoryInputStream (static_cast<const char*> (block.getData()) + sizeof (float),
                               block.getSize() - sizeof (float), false), true));
    if (reader == nullptr) return false;

    sr = reader->sampleRate;
    const auto len = (int64) reader->lengthInSamples;
    out.assign ((size_t) len, 0.0f);
    AudioBuffer<float> chunk (1, 65536);
    for (int64 pos = 0; pos < len;)
    {
        const int n = (int) jmin<int64> (65536, len - pos);
        reader->read (&chunk, 0, n, pos, true, false);
        for (int i = 0; i < n; ++i) out[(size_t) (pos + i)] = chunk.getSample (0, i) * inv;
        pos += n;
    }
    return true;
}

//==============================================================================
void VocalTuneAudioProcessor::getStateInformation (MemoryBlock& destData)
{
    ValueTree root ("VocalTune");
    root.setProperty ("version", 1, nullptr);
    root.setProperty ("key", key.load(), nullptr);
    root.setProperty ("scale", scale.load(), nullptr);
    root.appendChild (apvts.copyState(), nullptr);

    {
        const ScopedLock sl (dataLock);
        if (analysis == nullptr && pendingStateRoot.isValid())
        {
            // El proyecto se guarda mientras se re-analiza lo cargado: conserva los datos tal cual
            for (auto prop : { "sampleRate", "start", "hop", "audio" })
                root.setProperty (prop, pendingStateRoot.getProperty (prop), nullptr);
            root.appendChild (pendingStateRoot.getChildWithName ("Notes").createCopy(), nullptr);
        }
        else if (analysis != nullptr && encodedAudio.getSize() > 0)
        {
            root.setProperty ("sampleRate", analysis->sampleRate, nullptr);
            root.setProperty ("start", (int64) analysis->startSample, nullptr);
            root.setProperty ("hop", analysis->hop, nullptr);
            root.setProperty ("audio", var (encodedAudio), nullptr);

            ValueTree notesTree ("Notes");
            for (size_t i = 0; i < analysis->notes.size(); ++i)
            {
                const auto& nt = analysis->notes[i];
                const auto& e = i < edits.size() ? edits[i] : pf::NoteEdit{};
                ValueTree t ("N");
                t.setProperty ("s", nt.startFrame, nullptr);
                t.setProperty ("e", nt.endFrame, nullptr);
                t.setProperty ("c", nt.centerMidi, nullptr);
                t.setProperty ("sh", e.shift, nullptr);
                t.setProperty ("dr", e.drift, nullptr);
                notesTree.appendChild (t, nullptr);
            }
            root.appendChild (notesTree, nullptr);
        }
    }

    MemoryOutputStream mos (destData, false);
    root.writeToStream (mos);
}

void VocalTuneAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    const auto root = ValueTree::readFromData (data, (size_t) sizeInBytes);
    if (! root.hasType ("VocalTune")) return;

    key = (int) root.getProperty ("key", 0);
    scale = (int) root.getProperty ("scale", 0);
    const auto params = root.getChildWithName (apvts.state.getType());
    if (params.isValid()) apvts.replaceState (params);

    const auto* audioBlock = root.getProperty ("audio").getBinaryData();
    if (audioBlock == nullptr)
    {
        clearAll();
        return;
    }

    std::vector<float> audio;
    double sr = 0.0;
    if (! decodeAudio (*audioBlock, audio, sr)) return;

    auto oldNotes = std::make_shared<pf::AnalysisData>();
    oldNotes->sampleRate = sr;
    oldNotes->startSample = (int64) root.getProperty ("start", 0);
    oldNotes->hop = (int) root.getProperty ("hop", 256);
    std::vector<pf::NoteEdit> oldEdits;
    for (const auto& t : root.getChildWithName ("Notes"))
    {
        pf::Note nt;
        nt.startFrame = (int) t.getProperty ("s");
        nt.endFrame = (int) t.getProperty ("e");
        nt.centerMidi = (float) t.getProperty ("c");
        oldNotes->notes.push_back (nt);
        pf::NoteEdit e;
        e.shift = (float) t.getProperty ("sh", 0.0f);
        e.drift = (float) t.getProperty ("dr", 1.0f);
        oldEdits.push_back (e);
    }

    captureArmed = false;
    {
        const ScopedLock dl (dataLock);
        analysis.reset();
        edits.clear();
        pendingStateRoot = root.createCopy();
    }
    {
        const ScopedLock sl (jobLock);
        stateAudio = std::move (audio);
        stateEncoded = *audioBlock;
        stateStart = oldNotes->startSample;
        stateSampleRate = sr;
        stateOldNotes = oldNotes;
        stateEdits = std::move (oldEdits);
        analysisFromState = true;
        analysisFromCapture = false;
    }
    uiAnalysisProgress = 0.0f;
    status = Status::analyzing;
    notify();
}

//==============================================================================
AudioProcessorEditor* VocalTuneAudioProcessor::createEditor()
{
    return new VocalTuneAudioProcessorEditor (*this);
}

AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new VocalTuneAudioProcessor();
}
