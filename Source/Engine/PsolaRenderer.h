#pragma once

// Render offline de alta calidad: TD-PSOLA sincronizado con los ciclos glotales.
// Conserva los formantes de forma natural (cada grano mantiene su envolvente espectral)
// y deja intacto, muestra por muestra, el audio de las notas que no se editaron.

#include "Types.h"
#include <atomic>

namespace pf
{
class PsolaRenderer
{
public:
    /** Devuelve el audio corregido (misma longitud que data.audio).
        `edits` debe tener una entrada por nota. Devuelve false si se canceló. */
    static bool render (const AnalysisData& data, const std::vector<NoteEdit>& edits,
                        std::vector<float>& output,
                        const std::atomic<bool>* cancel = nullptr);

    /** Render parcial: solo recalcula [rangeStart, rangeEnd) (muestras). `output` debe traer el
        render anterior completo (o el audio original); fuera del rango no se toca. */
    static bool renderRange (const AnalysisData& data, const std::vector<NoteEdit>& edits,
                             std::vector<float>& output, int64_t rangeStart, int64_t rangeEnd,
                             const std::atomic<bool>* cancel = nullptr);

    /** Ubica las marcas de ciclo (se llama al final del análisis). */
    static void computeMarks (AnalysisData& data);
};
} // namespace pf
