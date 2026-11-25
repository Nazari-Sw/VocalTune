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
};
} // namespace pf
