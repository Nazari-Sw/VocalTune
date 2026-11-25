#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"

/** Editor de notas tipo "piano roll": muestra los blobs, la curva de altura y permite editarlos. */
class NoteEditor : public juce::Component,
                   private juce::ScrollBar::Listener
{
public:
    explicit NoteEditor (VocalTuneAudioProcessor&);
    ~NoteEditor() override;

    /** Llamado por el editor ~30 veces por segundo. */
    void refresh();

    // Acciones de la barra de herramientas
    void correctPitch (float centerAmount, float driftAmount);  // 0..1 cada una
    void resetSelected();
    void selectAll();
    bool undo();
    bool redo();
    bool hasSelection() const { return ! selection.empty(); }

    bool snapEnabled = true;
    bool listenOnClick = true;     // al hacer clic en una nota, se escucha (en loop mientras se mantiene)

    /** PLAY/STOP de la reproducción interna, desde el cursor de inicio. */
    void togglePlay();
    std::function<void (const juce::String&)> onInfoChanged;   // texto informativo para el pie

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    bool keyPressed (const juce::KeyPress&) override;

private:
    void scrollBarMoved (juce::ScrollBar*, double newRangeStart) override;
    void reload();
    void updateScrollBars();
    void zoomToFit();
    void pushEdits (bool undoable);
    void setInfoForNote (int note);

    // Geometría
    juce::Rectangle<int> plotArea() const;
    float xForTime (double seconds) const;
    double timeForX (float x) const;
    float yForMidi (float midi) const;
    float midiForY (float y) const;
    double noteStartTime (int n) const;
    double noteEndTime (int n) const;
    double frameTime (int frame) const;
    float blobThickness (int frame) const;
    int noteAt (juce::Point<float>) const;
    juce::Rectangle<float> noteBounds (int n) const;

    void paintGrid (juce::Graphics&, juce::Rectangle<int> plot);
    void paintNotes (juce::Graphics&, juce::Rectangle<int> plot);
    void paintKeyboard (juce::Graphics&);
    void paintRuler (juce::Graphics&);
    void paintOverlay (juce::Graphics&, juce::Rectangle<int> plot);

    VocalTuneAudioProcessor& proc;
    std::shared_ptr<const pf::AnalysisData> data;
    std::vector<pf::NoteEdit> edits;
    int lastVersion = -1;
    float maxRmsDb = -20.0f;
    bool needsFit = false;

    // Vista
    double viewStart = 0.0;        // segundos (línea de tiempo del host) en el borde izquierdo
    double pxPerSecond = 120.0;
    float  viewTopMidi = 76.0f;    // altura en el borde superior
    float  semitonePx = 16.0f;
    static constexpr int keyboardWidth = 56, rulerHeight = 22, scrollSize = 12;
    juce::ScrollBar hScroll { false }, vScroll { true };

    // Interacción
    std::vector<int> selection;
    int hovered = -1;
    int dragNote = -1;
    float dragStartY = 0.0f;
    std::vector<pf::NoteEdit> dragStartEdits;
    bool dragChanged = false;
    bool rubberBanding = false;
    juce::Rectangle<float> rubberBand;
    juce::Point<float> rubberStart;
    std::vector<int> rubberBaseSelection;

    int64_t lastPlayhead = -1;
    double playCursor = -1.0;      // segundos del timeline donde empieza PLAY (-1 = inicio de la captura)
    bool auditioning = false;
    int64_t noteStartSample (int n) const;
    int64_t noteEndSample (int n) const;
    bool lastAnalyzing = false;
    float lastProgress = -1.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (NoteEditor)
};
