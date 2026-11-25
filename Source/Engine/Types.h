#pragma once

// Tipos compartidos del motor de Vocal Tune (sin dependencias de JUCE).

#include <cmath>
#include <cstdint>
#include <vector>
#include <string>
#include <algorithm>
#include <functional>

namespace pf
{
//==============================================================================
/** Un cuadro de análisis. El cuadro k está centrado en la muestra k * hop. */
struct Frame
{
    float f0     = 0.0f;     // Hz (0 = sin altura)
    float midi   = 0.0f;     // altura en semitonos MIDI (fraccionaria)
    float rmsDb  = -120.0f;  // nivel en dBFS
    bool  voiced = false;    // sonoro (tiene altura) o sordo (consonantes, silencio)
};

/** Una nota ("blob") detectada en el análisis. Cuadros [startFrame, endFrame). */
struct Note
{
    int   startFrame = 0;
    int   endFrame   = 0;
    float centerMidi = 60.0f;   // altura central original de la nota
};

/** Lo que el usuario cambió en una nota. */
struct NoteEdit
{
    float shift = 0.0f;   // semitonos que se mueve el centro de la nota
    float drift = 1.0f;   // 1 = conserva la modulación original (vibrato/desvíos), 0 = la aplana

    bool isDefault() const noexcept { return std::abs (shift) < 1.0e-4f && std::abs (drift - 1.0f) < 1.0e-4f; }
    bool operator== (const NoteEdit& o) const noexcept { return std::equal_to<float>() (shift, o.shift) && std::equal_to<float>() (drift, o.drift); }
    bool operator!= (const NoteEdit& o) const noexcept { return ! operator== (o); }
};

/** Resultado del análisis de un audio capturado. */
struct AnalysisData
{
    double  sampleRate  = 44100.0;
    int     hop         = 256;
    int64_t startSample = 0;           // posición en la línea de tiempo del host donde empieza `audio`
    std::vector<float> audio;          // audio capturado (mono)
    std::vector<Frame> frames;
    std::vector<Note>  notes;
    std::vector<int>   noteOfFrame;    // índice de nota de cada cuadro (-1 = ninguna)

    // Marcas de ciclo (pulsos glotales) para el render PSOLA. Se calculan una vez tras el análisis.
    std::vector<int64_t> marks;        // posición de cada marca (muestras, relativa a `audio`)
    std::vector<int>     markPeriod;   // período local de cada marca
    std::vector<char>    markVoiced;   // 1 = zona sonora, 0 = sorda (paso fijo)

    double frameToSeconds (double frame) const noexcept { return frame * hop / sampleRate; }
    double lengthSeconds() const noexcept               { return (double) audio.size() / sampleRate; }

    void rebuildNoteIndex()
    {
        noteOfFrame.assign (frames.size(), -1);
        for (int n = 0; n < (int) notes.size(); ++n)
            for (int k = std::max (0, notes[(size_t) n].startFrame); k < std::min ((int) frames.size(), notes[(size_t) n].endFrame); ++k)
                noteOfFrame[(size_t) k] = n;
    }
};

//==============================================================================
/** Altura de salida de un cuadro según la edición de su nota. */
inline float targetMidi (const Frame& fr, const Note& n, const NoteEdit& e) noexcept
{
    const float deviation = fr.midi - n.centerMidi;
    return n.centerMidi + e.shift + deviation * e.drift;
}

/** Peso del "drift" dentro de la nota: 0 en los bordes (entradas/salidas, scoops) y 1 en el
    cuerpo, con rampas de ~60 ms. Así aplanar el vibrato no aplana la forma natural de la voz. */
inline float driftWeight (const AnalysisData& d, const Note& n, int frame) noexcept
{
    const float ramp = (float) (0.060 * d.sampleRate / d.hop);
    const float len = (float) (n.endFrame - n.startFrame);
    const float r = std::max (1.0f, std::min (ramp, len * 0.3f));
    const float w = std::min ((float) (frame - n.startFrame) / r, (float) (n.endFrame - 1 - frame) / r);
    return std::clamp (w, 0.0f, 1.0f);
}

/** Altura de salida del cuadro `k` (la que se dibuja y la que suena, sin las transiciones suaves entre notas). */
inline float targetMidiAt (const AnalysisData& d, const std::vector<NoteEdit>& edits, int k) noexcept
{
    const auto& fr = d.frames[(size_t) k];
    const int ni = d.noteOfFrame[(size_t) k];
    if (ni < 0 || (size_t) ni >= edits.size()) return fr.midi;
    const auto& n = d.notes[(size_t) ni];
    const auto& e = edits[(size_t) ni];
    const float drift = 1.0f + (e.drift - 1.0f) * driftWeight (d, n, k);
    return fr.midi + e.shift + (fr.midi - n.centerMidi) * (drift - 1.0f);
}

inline float hzToMidi (float hz) noexcept   { return 69.0f + 12.0f * std::log2 (hz / 440.0f); }
inline float midiToHz (float midi) noexcept { return 440.0f * std::pow (2.0f, (midi - 69.0f) / 12.0f); }

inline std::string noteName (int midi)
{
    static const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    const int pc = ((midi % 12) + 12) % 12;
    return std::string (names[pc]) + std::to_string (midi / 12 - 1);
}

//==============================================================================
/** Escalas para la corrección automática y el ajuste ("snap"). */
namespace scales
{
    struct ScaleDef { const char* name; int mask; };   // bit n = grado n (desde la tónica) pertenece a la escala

    inline const std::vector<ScaleDef>& all()
    {
        static const std::vector<ScaleDef> list {
            { "Chromatic",        0xFFF },
            { "Major",            (1<<0)|(1<<2)|(1<<4)|(1<<5)|(1<<7)|(1<<9)|(1<<11) },
            { "Natural Minor",    (1<<0)|(1<<2)|(1<<3)|(1<<5)|(1<<7)|(1<<8)|(1<<10) },
            { "Harmonic Minor",   (1<<0)|(1<<2)|(1<<3)|(1<<5)|(1<<7)|(1<<8)|(1<<11) },
            { "Major Pentatonic", (1<<0)|(1<<2)|(1<<4)|(1<<7)|(1<<9) },
            { "Minor Pentatonic", (1<<0)|(1<<3)|(1<<5)|(1<<7)|(1<<10) },
            { "Blues",            (1<<0)|(1<<3)|(1<<5)|(1<<6)|(1<<7)|(1<<10) },
            { "Dorian",           (1<<0)|(1<<2)|(1<<3)|(1<<5)|(1<<7)|(1<<9)|(1<<10) },
        };
        return list;
    }

    inline bool contains (int key, int scaleIndex, int midiNote) noexcept
    {
        const auto& l = all();
        const int mask = l[(size_t) std::clamp (scaleIndex, 0, (int) l.size() - 1)].mask;
        const int degree = (((midiNote - key) % 12) + 12) % 12;
        return (mask >> degree) & 1;
    }

    /** Nota de la escala más cercana a una altura fraccionaria. */
    inline int nearest (int key, int scaleIndex, float midi) noexcept
    {
        const int base = (int) std::lround (midi);
        for (int d = 0; d <= 6; ++d)
        {
            // prueba primero el lado más cercano
            const int a = (midi >= (float) base) ? base + d : base - d;
            const int b = (midi >= (float) base) ? base - d : base + d;
            const bool okA = contains (key, scaleIndex, a), okB = contains (key, scaleIndex, b);
            if (okA && okB) return std::abs ((float) a - midi) <= std::abs ((float) b - midi) ? a : b;
            if (okA) return a;
            if (okB) return b;
        }
        return base;
    }
}

//==============================================================================
/** Lleva las ediciones de un análisis anterior a uno nuevo, por superposición en el tiempo. */
inline std::vector<NoteEdit> remapEdits (const AnalysisData& oldA, const std::vector<NoteEdit>& oldEdits,
                                         const AnalysisData& newA)
{
    std::vector<NoteEdit> result (newA.notes.size());
    if (oldA.notes.empty() || oldEdits.size() != oldA.notes.size())
        return result;

    const auto toTime = [] (const AnalysisData& a, int frame) {
        return (double) a.startSample + (double) frame * a.hop;
    };

    for (size_t i = 0; i < newA.notes.size(); ++i)
    {
        const double s = toTime (newA, newA.notes[i].startFrame), e = toTime (newA, newA.notes[i].endFrame);
        double bestOverlap = 0.0; int best = -1;
        for (size_t j = 0; j < oldA.notes.size(); ++j)
        {
            const double os = toTime (oldA, oldA.notes[j].startFrame), oe = toTime (oldA, oldA.notes[j].endFrame);
            const double ov = std::min (e, oe) - std::max (s, os);
            if (ov > bestOverlap) { bestOverlap = ov; best = (int) j; }
        }
        if (best >= 0 && bestOverlap > 0.5 * (e - s)
            && std::abs (oldA.notes[(size_t) best].centerMidi - newA.notes[i].centerMidi) < 0.75f)
            result[i] = oldEdits[(size_t) best];
    }
    return result;
}
} // namespace pf
