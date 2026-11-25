#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "Engine/Types.h"
#include "CaptureStore.h"

class VocalTuneAudioProcessor : public juce::AudioProcessor,
                                private juce::Thread
{
public:
    VocalTuneAudioProcessor();
    ~VocalTuneAudioProcessor() override;

    //==============================================================================
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override  { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    //==============================================================================
    // Interfaz para el editor (hilo de mensajes)
    enum class Status { empty, capturing, analyzing, ready };

    Status getStatus() const noexcept { return status.load(); }
    void startCapture();

    /** Reproducción interna (con FL detenido): desde/hasta en muestras del timeline del host.
        toSample < 0 = hasta el final de lo capturado. Con loop, repite el tramo. */
    void startPreview (int64_t fromSample, int64_t toSample, bool loop);
    void stopPreview();
    bool isPreviewing() const noexcept { return uiPreviewing.load(); }
    void stopCapture();
    void clearAll();

    std::shared_ptr<const pf::AnalysisData> getAnalysis() const;
    std::vector<pf::NoteEdit> getEdits() const;

    /** Reemplaza las ediciones (re-renderiza en segundo plano). Si `undoable`, guarda el estado anterior. */
    void setEdits (const std::vector<pf::NoteEdit>& newEdits, bool undoable);
    void beginUndoGroup();      // guarda un punto de deshacer (p. ej. al empezar a arrastrar)
    bool undo();
    bool redo();

    /** Sube cada vez que cambian el análisis o las ediciones desde fuera del editor. */
    int getDataVersion() const noexcept { return dataVersion.load(); }

    std::atomic<int> key { 0 };          // 0 = C
    std::atomic<int> scale { 0 };        // índice en pf::scales::all()

    // Estado para la interfaz
    std::atomic<int64_t> uiPlayheadSample { 0 };
    std::atomic<bool>    uiPlaying { false };      // el host o la reproducción interna están sonando
    std::atomic<bool>    uiHostPlaying { false };  // solo el host
    std::atomic<bool>    uiPreviewing { false };
    std::atomic<bool>    uiNoTimeInfo { false };
    std::atomic<bool>    uiSampleRateMismatch { false };
    std::atomic<bool>    uiCaptureOverflow { false };
    std::atomic<float>   uiAnalysisProgress { 0.0f };
    std::atomic<double>  uiCapturedSeconds { 0.0 };
    std::atomic<bool>    uiRendering { false };
    double getHostSampleRate() const noexcept { return hostSampleRate.load(); }

    juce::AudioProcessorValueTreeState apvts;

private:
    //==============================================================================
    struct Rendered : juce::ReferenceCountedObject
    {
        using Ptr = juce::ReferenceCountedObjectPtr<Rendered>;
        int64_t start = 0;
        double sampleRate = 0.0;
        std::vector<float> data;
        std::shared_ptr<const pf::AnalysisData> source;   // audio original (para A/B en la reproducción interna)
    };

    void run() override;   // hilo de fondo: reserva de memoria, análisis y render
    void runAnalysis (std::vector<float> audio, int64_t start, double sr,
                      std::shared_ptr<const pf::AnalysisData> previous, std::vector<pf::NoteEdit> previousEdits,
                      juce::MemoryBlock preEncoded = {});
    void runRender();
    void publish (Rendered::Ptr);
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    static juce::MemoryBlock encodeAudio (const std::vector<float>&, double sr);
    static bool decodeAudio (const juce::MemoryBlock&, std::vector<float>&, double& sr);

    //==============================================================================
    std::atomic<Status> status { Status::empty };
    std::atomic<bool> captureArmed { false }, capturingNow { false };
    std::atomic<double> hostSampleRate { 44100.0 };
    pf::CaptureStore store;
    std::vector<float> monoScratch;

    // Datos compartidos (protegidos por dataLock)
    mutable juce::CriticalSection dataLock;
    std::shared_ptr<const pf::AnalysisData> analysis;
    std::vector<pf::NoteEdit> edits;
    std::vector<std::vector<pf::NoteEdit>> undoStack, redoStack;
    juce::MemoryBlock encodedAudio;          // caché del audio comprimido para guardar el proyecto
    juce::ValueTree pendingStateRoot;        // estado cargado mientras se vuelve a analizar

    // Trabajos pendientes para el hilo de fondo (protegidos por jobLock)
    juce::CriticalSection jobLock;
    bool analysisFromCapture = false;
    bool analysisFromState = false;
    std::vector<float> stateAudio;
    int64_t stateStart = 0;
    double stateSampleRate = 0.0;
    std::shared_ptr<pf::AnalysisData> stateOldNotes;   // notas guardadas, para recuperar ediciones
    std::vector<pf::NoteEdit> stateEdits;
    juce::MemoryBlock stateEncoded;
    std::atomic<bool> renderDirty { false };
    std::atomic<bool> cancelWork { false };
    std::atomic<int> dataVersion { 0 };

    // Audio renderizado: publicado por el hilo de fondo, leído por el de audio
    juce::SpinLock publishLock;
    Rendered::Ptr published;     // protegido por publishLock
    Rendered::Ptr audioThreadRendered;
    std::vector<Rendered::Ptr> keepAlive;   // solo hilo de fondo: evita liberar memoria en el hilo de audio
    Rendered::Ptr lastRendered;             // solo hilo de fondo: para el render parcial
    std::vector<pf::NoteEdit> lastRenderedEdits;

    // Reproducción interna: pedidos del editor -> hilo de audio
    std::atomic<int> previewCommand { 0 };      // 1 = empezar, 2 = parar
    std::atomic<int64_t> previewReqStart { 0 }, previewReqEnd { -1 };
    std::atomic<bool> previewReqLoop { false };
    // Estado del hilo de audio
    bool previewActive = false, previewStopping = false, previewLoop = false;
    int64_t previewPos = 0, previewStart = 0, previewEnd = 0;
    juce::LinearSmoothedValue<float> previewGain;

    std::atomic<float>* correctionsParam = nullptr;
    juce::LinearSmoothedValue<float> wetSmoother;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (VocalTuneAudioProcessor)
};
