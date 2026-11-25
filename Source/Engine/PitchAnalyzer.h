#pragma once

// Análisis offline: detección de altura (YIN vía FFT) y segmentación en notas.

#include "Types.h"
#include <atomic>

namespace pf
{
struct AnalyzerSettings
{
    float minHz          = 60.0f;
    float maxHz          = 1000.0f;
    float yinThreshold   = 0.15f;   // umbral de la CMND para elegir el período
    float voicedMaxCmnd  = 0.30f;   // por encima de esto el cuadro se considera sordo
    float gateDb         = -55.0f;  // nivel absoluto mínimo para tener altura
    float relGateDb      = 42.0f;   // y no más de esto bajo el máximo del archivo
// Seguimiento de la nota en curso: una vez que hay altura, se sigue aunque la voz
// se apague o tenga aire (colas, finales de frase), mientras la altura sea continua.
float trackMaxCmnd   = 0.62f;
float trackExtraDb   = 16.0f;   // cuánto más bajo que la puerta normal puede seguir una nota
    float splitSemitones = 0.75f;   // cambio sostenido de altura que separa notas
    float splitHoldMs    = 45.0f;
    float minNoteMs      = 70.0f;
};

class PitchAnalyzer
{
public:
    using Settings = AnalyzerSettings;

    /** Analiza `numSamples` muestras mono. `progress` (0..1) y `cancel` son opcionales.
        Devuelve false si se canceló. */
    static bool analyze (const float* audio, int64_t numSamples, double sampleRate, AnalysisData& out,
                         const Settings& settings = {},
                         std::atomic<float>* progress = nullptr,
                         const std::atomic<bool>* cancel = nullptr);

    /** Solo la segmentación (útil para re-segmentar sin volver a detectar). */
    static void segment (AnalysisData& data, const Settings& settings);
};
} // namespace pf
