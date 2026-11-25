#pragma once

// Almacén de audio capturado indexado por la posición en la línea de tiempo del host.
// El hilo de audio solo escribe en bloques ya reservados; un hilo de fondo mantiene
// una reserva de bloques libres para que el hilo de audio nunca pida memoria.

#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>
#include <algorithm>

namespace pf
{
class CaptureStore
{
public:
    static constexpr int chunkBits = 15;
    static constexpr int chunkSize = 1 << chunkBits;      // 32768 muestras (~0,7 s a 48 kHz)

    /** Prepara para una línea de tiempo de hasta `maxTimelineSamples` y una captura de hasta `maxCaptureSamples`. */
    void prepare (int64_t maxTimelineSamples, int64_t maxCaptureSamples)
    {
        clear();
        chunkMap.assign ((size_t) (maxTimelineSamples / chunkSize + 1), -1);
        pool.clear();
        pool.resize ((size_t) (maxCaptureSamples / chunkSize + 1));
        allocated.store (0);
        nextFree.store (0);
    }

    void clear()
    {
        std::fill (chunkMap.begin(), chunkMap.end(), -1);
        for (auto& c : pool) c.reset();
        allocated.store (0);
        nextFree.store (0);
        minWritten.store (INT64_MAX);
        maxWritten.store (-1);
    }

    /** Hilo de fondo: asegura `reserve` bloques libres. */
    void topUp (int reserve)
    {
        int a = allocated.load (std::memory_order_acquire);
        const int target = std::min ((int) pool.size(), nextFree.load() + reserve);
        while (a < target)
        {
            pool[(size_t) a].reset (new float[chunkSize]);
            std::memset (pool[(size_t) a].get(), 0, sizeof (float) * chunkSize);
            allocated.store (++a, std::memory_order_release);
        }
    }

    /** Hilo de audio. Devuelve false si se quedó sin memoria reservada. */
    bool write (int64_t timelinePos, const float* data, int numSamples) noexcept
    {
        bool ok = true;
        for (int i = 0; i < numSamples;)
        {
            const int64_t pos = timelinePos + i;
            if (pos < 0) { ++i; continue; }
            const int64_t ci = pos >> chunkBits;
            if (ci >= (int64_t) chunkMap.size()) return false;

            int slot = chunkMap[(size_t) ci];
            if (slot < 0)
            {
                const int nf = nextFree.load (std::memory_order_relaxed);
                if (nf >= allocated.load (std::memory_order_acquire)) { ok = false; ++i; continue; }
                slot = nf;
                chunkMap[(size_t) ci] = slot;
                nextFree.store (nf + 1, std::memory_order_release);
            }

            const int offset = (int) (pos & (chunkSize - 1));
            const int n = std::min (numSamples - i, chunkSize - offset);
            std::memcpy (pool[(size_t) slot].get() + offset, data + i, sizeof (float) * (size_t) n);

            if (pos < minWritten.load (std::memory_order_relaxed)) minWritten.store (pos, std::memory_order_relaxed);
            if (pos + n - 1 > maxWritten.load (std::memory_order_relaxed)) maxWritten.store (pos + n - 1, std::memory_order_relaxed);
            i += n;
        }
        return ok;
    }

    /** Hilo de mensajes (sin captura activa): carga audio existente para seguir capturando encima. */
    void preload (int64_t start, const std::vector<float>& audio)
    {
        if (audio.empty()) return;
        const int64_t endChunk = (start + (int64_t) audio.size() - 1) >> chunkBits;
        int needed = 0;
        for (int64_t c = std::max<int64_t> (0, start >> chunkBits); c <= endChunk && c < (int64_t) chunkMap.size(); ++c)
            if (chunkMap[(size_t) c] < 0) ++needed;
        topUp (needed + 8);
        write (start, audio.data(), (int) audio.size());
    }

    bool hasData() const noexcept { return maxWritten.load() >= 0; }
    int64_t getStart() const noexcept { return minWritten.load(); }
    int64_t getEnd() const noexcept   { return maxWritten.load() + 1; }
    double usedFraction() const noexcept { return pool.empty() ? 0.0 : (double) nextFree.load() / (double) pool.size(); }

    /** Copia lo capturado como un bloque continuo (los huecos quedan en silencio). */
    std::vector<float> extract() const
    {
        std::vector<float> out;
        if (! hasData()) return out;
        const int64_t s = getStart(), e = getEnd();
        out.assign ((size_t) (e - s), 0.0f);
        for (int64_t pos = s; pos < e;)
        {
            const int64_t ci = pos >> chunkBits;
            const int offset = (int) (pos & (chunkSize - 1));
            const int n = (int) std::min<int64_t> (e - pos, chunkSize - offset);
            const int slot = chunkMap[(size_t) ci];
            if (slot >= 0) std::memcpy (out.data() + (pos - s), pool[(size_t) slot].get() + offset, sizeof (float) * (size_t) n);
            pos += n;
        }
        return out;
    }

private:
    std::vector<int> chunkMap;
    std::vector<std::unique_ptr<float[]>> pool;
    std::atomic<int> allocated { 0 }, nextFree { 0 };
    std::atomic<int64_t> minWritten { INT64_MAX }, maxWritten { -1 };
};
} // namespace pf
