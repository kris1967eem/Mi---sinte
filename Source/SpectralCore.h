#pragma once

// Oscilador espectral (C++ puro, sin JUCE).
//
// El timbre se define como un espectro de armonicos (dos espectros A y B editables).
// Sobre el espectro se aplican operaciones (morph, tilt, formante, comb, blur, shift, fase)
// y el resultado se convierte con una FFT inversa en una tabla de UN ciclo que se reproduce
// como un wavetable. La tabla solo se recalcula cuando cambia algo, asi que el coste en
// reproduccion es el de un oscilador de tabla y no crece con el numero de armonicos.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <complex>
#include <vector>

namespace spectral
{
inline constexpr int kSrcHarm   = 128;    // armonicos editables por espectro (1..128)
inline constexpr int kTableSize = 1024;   // muestras por ciclo
inline constexpr int kMaxHarm   = 480;    // armonico maximo que puede contener la tabla
inline constexpr int kNumSlots  = 2;      // espectros A y B
inline constexpr int kMaxFrames = 64;     // fotogramas del analisis de audio
inline constexpr double kPi     = 3.14159265358979323846;

struct Params
{
    float morph    = 0.0f;   // 0..1   A -> B
    float tilt     = 0.0f;   // -1..1  graves <-> agudos
    float formPos  = 0.4f;   // 0..1   posicion del formante
    float formAmt  = 0.0f;   // 0..1   intensidad del formante
    float comb     = 0.0f;   // -1..1  impares <-> pares
    float blur     = 0.0f;   // 0..1   difuminado entre armonicos
    float shift    = 0.0f;   // -1..1  escala del espectro (0.5x .. 2x)
    float phase    = 0.0f;   // 0..1   fase ordenada -> fase aleatoria
    float scan     = 0.0f;   // 0..1   posicion dentro del audio analizado
    bool  audio    = false;  // true: el espectro A sale del audio analizado

    bool operator== (const Params& o) const noexcept
    {
        return morph == o.morph && tilt == o.tilt && formPos == o.formPos && formAmt == o.formAmt
            && comb == o.comb && blur == o.blur && shift == o.shift && phase == o.phase
            && scan == o.scan && audio == o.audio;
    }
};

// ----------------------------------------------------------------------------- presets
inline const char* const* presetNames() noexcept
{
    static const char* const names[] = { "Saw", "Square", "Triangle", "Pulse 25%", "Sine", "Organ", "Clarinet",
                                         "Brass", "Choir Ah", "Choir Oo", "Glass", "Hollow", "Strings" };
    return names;
}
inline constexpr int kNumPresets = 13;

inline void fillPreset (int preset, float* a) noexcept
{
    for (int i = 0; i < kSrcHarm; ++i) a[i] = 0.0f;

    auto gauss = [] (float h, float centre, float width)
    {
        const float d = (std::log2 (h) - std::log2 (centre)) / width;
        return std::exp (-0.5f * d * d);
    };

    for (int i = 0; i < kSrcHarm; ++i)
    {
        const float h = (float) (i + 1);
        const bool odd = (i % 2) == 0;
        float v = 0.0f;

        switch (preset)
        {
            case 0:  v = 1.0f / h; break;                                              // sierra
            case 1:  v = odd ? 1.0f / h : 0.0f; break;                                 // cuadrada
            case 2:  v = odd ? 1.0f / (h * h) : 0.0f; break;                           // triangulo
            case 3:  v = std::abs (std::sin ((float) kPi * h * 0.25f)) / h; break;     // pulso 25 %
            case 4:  v = i == 0 ? 1.0f : 0.0f; break;                                  // seno
            case 5:                                                                    // organo (tiradores)
            {
                static const int bars[] = { 1, 2, 3, 4, 6, 8 };
                static const float lv[] = { 1.0f, 0.8f, 0.55f, 0.6f, 0.35f, 0.3f };
                for (int k = 0; k < 6; ++k) if (bars[k] == i + 1) v = lv[k];
                break;
            }
            case 6:  v = odd ? std::pow (h, -0.8f) * (h > 9.0f ? 0.35f : 1.0f) : 0.04f / h; break;   // clarinete
            case 7:  v = std::pow (h, -0.55f) * (0.35f + 0.65f * gauss (h, 7.0f, 1.2f)); break;       // metal
            case 8:  v = (0.5f * gauss (h, 4.0f, 0.45f) + 0.35f * gauss (h, 9.0f, 0.4f)               // coro Ah
                         + 0.22f * gauss (h, 21.0f, 0.4f)) / std::pow (h, 0.2f); break;
            case 9:  v = (0.8f * gauss (h, 2.4f, 0.5f) + 0.18f * gauss (h, 7.0f, 0.45f)) / std::pow (h, 0.1f); break; // coro Oo
            case 10: v = ((i + 1) % 3 == 1 || (i + 1) % 5 == 0) ? 0.55f / std::pow (h, 0.7f) : 0.05f / h; break;     // cristal
            case 11: v = odd ? 0.9f / std::pow (h, 0.5f) * gauss (h, 5.0f, 1.4f) : 0.0f; break;      // hueco
            default: v = 0.9f / std::pow (h, 0.85f) * (1.0f + 0.35f * std::sin (h * 0.9f)); break;   // cuerdas
        }
        a[i] = std::clamp (v, 0.0f, 1.0f);
    }
}

// ------------------------------------------------------------------- espectro compartido
// Lo escribe la interfaz (arrastrando barras) y lo lee la voz de audio. Todo atomico.
class SpectrumStore
{
public:
    SpectrumStore() { reset(); }

    void reset() noexcept
    {
        float tmp[kSrcHarm];
        fillPreset (0, tmp);  setAll (0, tmp);
        fillPreset (1, tmp);  setAll (1, tmp);
    }

    void setAll (int slot, const float* src) noexcept
    {
        for (int i = 0; i < kSrcHarm; ++i)
            data[slot][i].store (std::clamp (src[i], 0.0f, 1.0f), std::memory_order_relaxed);
        version.fetch_add (1, std::memory_order_release);
    }

    void setPreset (int slot, int preset) noexcept
    {
        float tmp[kSrcHarm];
        fillPreset (std::clamp (preset, 0, kNumPresets - 1), tmp);
        setAll (slot, tmp);
    }

    void setHarmonic (int slot, int index, float value) noexcept
    {
        if (index < 0 || index >= kSrcHarm) return;
        data[slot][index].store (std::clamp (value, 0.0f, 1.0f), std::memory_order_relaxed);
        version.fetch_add (1, std::memory_order_release);
    }

    void randomize (int slot, uint32_t seed) noexcept
    {
        float tmp[kSrcHarm];
        uint32_t s = seed * 2654435761u + 12345u;
        auto rnd = [&s] { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return (float) (s & 0xFFFFFF) / 16777216.0f; };
        const float slope = 0.5f + 0.9f * rnd();
        for (int i = 0; i < kSrcHarm; ++i)
        {
            const float h = (float) (i + 1);
            const float on = rnd() < (i < 8 ? 0.8f : 0.45f) ? 1.0f : 0.0f;
            tmp[i] = std::clamp (on * (0.3f + 0.7f * rnd()) / std::pow (h, slope), 0.0f, 1.0f);
        }
        tmp[0] = std::max (tmp[0], 0.5f);
        setAll (slot, tmp);
    }

    void copy (int slot, float* dst) const noexcept
    {
        for (int i = 0; i < kSrcHarm; ++i)
            dst[i] = data[slot][i].load (std::memory_order_relaxed);
    }

    // --- Fotogramas obtenidos del analisis de un audio ---
    void setFrames (const float* src /* n x kSrcHarm */, int n, float rootHz) noexcept
    {
        n = std::clamp (n, 0, kMaxFrames);
        numFrames.store (0, std::memory_order_release);
        for (int f = 0; f < n; ++f)
            for (int i = 0; i < kSrcHarm; ++i)
                frames[f][i].store (std::clamp (src[f * kSrcHarm + i], 0.0f, 1.0f), std::memory_order_relaxed);
        root.store (rootHz, std::memory_order_relaxed);
        numFrames.store (n, std::memory_order_release);
        version.fetch_add (1, std::memory_order_release);
    }

    void clearFrames() noexcept
    {
        numFrames.store (0, std::memory_order_release);
        version.fetch_add (1, std::memory_order_release);
    }

    bool hasAudio() const noexcept { return numFrames.load (std::memory_order_acquire) > 0; }
    float getRootHz() const noexcept { return root.load (std::memory_order_relaxed); }

    // Espectro del audio en la posicion 'scan01' (interpola entre fotogramas)
    void getFrame (float scan01, float* out) const noexcept
    {
        const int n = numFrames.load (std::memory_order_acquire);
        if (n <= 0)
        {
            for (int i = 0; i < kSrcHarm; ++i) out[i] = 0.0f;
            return;
        }

        const float pos = std::clamp (scan01, 0.0f, 1.0f) * (float) (n - 1);
        const int f0 = std::min ((int) pos, n - 1);
        const int f1 = std::min (f0 + 1, n - 1);
        const float fr = pos - (float) f0;
        for (int i = 0; i < kSrcHarm; ++i)
        {
            const float x = frames[f0][i].load (std::memory_order_relaxed);
            const float y = frames[f1][i].load (std::memory_order_relaxed);
            out[i] = x + (y - x) * fr;
        }
    }

    float get (int slot, int index) const noexcept { return data[slot][index].load (std::memory_order_relaxed); }
    int getVersion() const noexcept { return version.load (std::memory_order_acquire); }

    // Persistencia: 2 x 128 valores de 0..255 en hexadecimal (512 caracteres)
    void toHex (char* out /* 513 bytes */) const noexcept
    {
        static const char* hex = "0123456789abcdef";
        int n = 0;
        for (int s = 0; s < kNumSlots; ++s)
            for (int i = 0; i < kSrcHarm; ++i)
            {
                const int v = (int) std::lround (std::clamp (get (s, i), 0.0f, 1.0f) * 255.0f);
                out[n++] = hex[(v >> 4) & 15];
                out[n++] = hex[v & 15];
            }
        out[n] = 0;
    }

    bool fromHex (const char* in, int length) noexcept
    {
        if (in == nullptr || length != kNumSlots * kSrcHarm * 2) return false;
        auto nib = [] (char c) { return c >= '0' && c <= '9' ? c - '0' : (c >= 'a' && c <= 'f' ? c - 'a' + 10 : (c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1)); };
        float tmp[kNumSlots][kSrcHarm];
        int n = 0;
        for (int s = 0; s < kNumSlots; ++s)
            for (int i = 0; i < kSrcHarm; ++i, n += 2)
            {
                const int hi = nib (in[n]), lo = nib (in[n + 1]);
                if (hi < 0 || lo < 0) return false;
                tmp[s][i] = (float) (hi * 16 + lo) / 255.0f;
            }
        setAll (0, tmp[0]);
        setAll (1, tmp[1]);
        return true;
    }

private:
    std::atomic<float> data[kNumSlots][kSrcHarm];
    std::atomic<float> frames[kMaxFrames][kSrcHarm];
    std::atomic<float> root { 0.0f };
    std::atomic<int> numFrames { 0 };
    std::atomic<int> version { 0 };
};

// --------------------------------------------------------------- operaciones espectrales
// amp[0..maxHarm]: amplitud de cada armonico (indice = numero de armonico, amp[0] = 0)
inline void shapeSpectrum (const float* a, const float* b, const Params& p, int maxHarm, float* amp) noexcept
{
    maxHarm = std::clamp (maxHarm, 1, kMaxHarm);
    float src[kSrcHarm + 2];
    const float m = std::clamp (p.morph, 0.0f, 1.0f);
    for (int i = 0; i < kSrcHarm; ++i) src[i + 1] = a[i] + (b[i] - a[i]) * m;
    src[0] = 0.0f;
    src[kSrcHarm + 1] = 0.0f;

    for (int h = 0; h <= kMaxHarm + 1; ++h) amp[h] = 0.0f;

    // SHIFT: escala del espectro (reparto lineal entre los dos armonicos vecinos)
    const float shift = std::clamp (p.shift, -1.0f, 1.0f);
    if (std::abs (shift) < 0.0005f)
    {
        for (int h = 1; h <= kSrcHarm && h <= maxHarm; ++h) amp[h] = src[h];
    }
    else
    {
        const float k = std::exp2 (shift);
        for (int h = 1; h <= kSrcHarm; ++h)
        {
            const float pos = (float) h * k;
            const int i0 = (int) pos;
            if (i0 > maxHarm) break;
            const float fr = pos - (float) i0;
            if (i0 >= 1) amp[i0] += src[h] * (1.0f - fr);
            if (i0 + 1 <= maxHarm) amp[i0 + 1] += src[h] * fr;
        }
    }

    // BLUR: filtro [1 2 1]/4 repetido
    const int passes = (int) std::lround (std::clamp (p.blur, 0.0f, 1.0f) * 8.0f);
    for (int n = 0; n < passes; ++n)
    {
        float prev = 0.0f;
        for (int h = 1; h <= maxHarm; ++h)
        {
            const float cur = amp[h];
            amp[h] = 0.25f * prev + 0.5f * cur + 0.25f * amp[h + 1];
            prev = cur;
        }
    }

    // TILT, FORMANTE y COMB
    const float tilt = std::clamp (p.tilt, -1.0f, 1.0f) * 0.8f;
    const float fAmt = std::clamp (p.formAmt, 0.0f, 1.0f);
    const float fc = std::exp2 (std::clamp (p.formPos, 0.0f, 1.0f) * 6.4f);
    const float comb = std::clamp (p.comb, -1.0f, 1.0f);
    const float evenGain = 1.0f - std::max (0.0f, comb);
    const float oddGain  = 1.0f - std::max (0.0f, -comb);

    for (int h = 1; h <= maxHarm; ++h)
    {
        float g = tilt != 0.0f ? std::pow ((float) h, tilt) : 1.0f;

        if (fAmt > 0.0f)
        {
            const float d = (std::log2 ((float) h) - std::log2 (fc)) / 0.4f;
            g *= (1.0f - 0.85f * fAmt) + fAmt * 9.0f * std::exp (-0.5f * d * d);
        }

        if (h > 1) g *= (h % 2 == 0) ? evenGain : oddGain;
        amp[h] *= g;
    }

    // Caida suave en el 12 % superior para evitar rizado en el tiempo
    const int taper = std::max(1, maxHarm / 8);
    for (int h = maxHarm - taper + 1; h <= maxHarm; ++h)
    {
        const float t = (float) (maxHarm - h + 1) / (float) (taper + 1);
        amp[h] *= 0.5f - 0.5f * std::cos ((float) kPi * t);
    }
}

// ------------------------------------------------------------------------------- FFT
class Fft
{
public:
    Fft()
    {
        for (int i = 0; i < kTableSize / 2; ++i)
        {
            const double a = 2.0 * kPi * (double) i / (double) kTableSize;
            cosT[i] = (float) std::cos (a);
            sinT[i] = (float) std::sin (a);
        }
        for (int i = 0; i < kTableSize; ++i)
        {
            int r = 0, x = i;
            for (int b = 0; b < 10; ++b) { r = (r << 1) | (x & 1); x >>= 1; }
            rev[i] = (uint16_t) r;
        }
        uint32_t s = 0x1234567u;
        for (int i = 0; i < kMaxHarm + 2; ++i)
        {
            s ^= s << 13; s ^= s >> 17; s ^= s << 5;
            randPhase[i] = (float) (s & 0xFFFFFF) / 16777216.0f * 2.0f * (float) kPi;
        }
    }

    // x[n] = sum_k amp[k] * sin(2 pi k n / N + phase_k), con fase = phaseAmt * aleatoria
    void build (const float* amp, int maxHarm, float phaseAmt, float* table) const noexcept
    {
        float re[kTableSize], im[kTableSize];
        std::memset (re, 0, sizeof (re));
        std::memset (im, 0, sizeof (im));

        maxHarm = std::clamp (maxHarm, 1, std::min (kMaxHarm, kTableSize / 2 - 1));
        for (int k = 1; k <= maxHarm; ++k)
        {
            const float ph = phaseAmt * randPhase[k];
            re[rev[k]] = amp[k] * std::cos (ph);
            im[rev[k]] = amp[k] * std::sin (ph);
        }

        // FFT directa (exponente positivo): y[n] = sum z_k e^{+i 2 pi k n / N}
        for (int len = 2; len <= kTableSize; len <<= 1)
        {
            const int half = len >> 1, step = kTableSize / len;
            for (int i = 0; i < kTableSize; i += len)
                for (int j = 0; j < half; ++j)
                {
                    const float wr = cosT[j * step], wi = sinT[j * step];
                    const int u = i + j, v = i + j + half;
                    const float tr = re[v] * wr - im[v] * wi;
                    const float ti = re[v] * wi + im[v] * wr;
                    re[v] = re[u] - tr; im[v] = im[u] - ti;
                    re[u] += tr;        im[u] += ti;
                }
        }

        float peak = 0.0f;
        for (int n = 0; n < kTableSize; ++n)
        {
            table[n] = im[n];
            peak = std::max (peak, std::abs (im[n]));
        }

        const float norm = peak > 1.0e-6f ? 1.0f / peak : 0.0f;
        for (int n = 0; n < kTableSize; ++n) table[n] *= norm;
    }

private:
    float cosT[kTableSize / 2], sinT[kTableSize / 2];
    uint16_t rev[kTableSize];
    float randPhase[kMaxHarm + 2];
};

inline const Fft& fft() noexcept { static const Fft f; return f; }

// ------------------------------------------------------------- analisis de audio
// Convierte un audio mono en 'nFrames' espectros de armonicos (kSrcHarm cada uno).
// Detecta la fundamental del conjunto del audio (producto armonico) y mide, en cada
// fotograma, el pico del espectro alrededor de cada multiplo de esa fundamental.
// Se ejecuta fuera del hilo de audio (reserva memoria).
inline constexpr int kAnaN = 4096;

inline bool analyseAudio (const float* mono, int numSamples, double sr,
                          std::vector<float>& outFrames, int& nFrames, float& rootHz)
{
    if (mono == nullptr || numSamples < 256 || sr <= 0.0)
        return false;

    // FFT compleja generica de tamano kAnaN (radix-2 iterativa)
    auto fftN = [] (std::vector<float>& re, std::vector<float>& im)
    {
        for (int i = 1, j = 0; i < kAnaN; ++i)
        {
            int bit = kAnaN >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) { std::swap (re[i], re[j]); std::swap (im[i], im[j]); }
        }
        for (int len = 2; len <= kAnaN; len <<= 1)
        {
            const double ang = -2.0 * kPi / (double) len;
            const float wlr = (float) std::cos (ang), wli = (float) std::sin (ang);
            for (int i = 0; i < kAnaN; i += len)
            {
                float wr = 1.0f, wi = 0.0f;
                for (int k = 0; k < len / 2; ++k)
                {
                    const int u = i + k, v = i + k + len / 2;
                    const float tr = re[v] * wr - im[v] * wi, ti = re[v] * wi + im[v] * wr;
                    re[v] = re[u] - tr; im[v] = im[u] - ti;
                    re[u] += tr;        im[u] += ti;
                    const float nwr = wr * wlr - wi * wli;
                    wi = wr * wli + wi * wlr; wr = nwr;
                }
            }
        }
    };

    nFrames = std::clamp (numSamples / 2048, 1, kMaxFrames);
    std::vector<float> window (kAnaN), re (kAnaN), im (kAnaN);
    for (int i = 0; i < kAnaN; ++i) window[i] = 0.5f - 0.5f * std::cos (2.0f * (float) kPi * (float) i / (float) kAnaN);

    std::vector<std::vector<float>> mags ((size_t) nFrames, std::vector<float> (kAnaN / 2));
    std::vector<float> avg (kAnaN / 2, 0.0f);

    for (int f = 0; f < nFrames; ++f)
    {
        const int centre = (nFrames == 1) ? numSamples / 2
                         : (int) ((double) f / (double) (nFrames - 1) * (double) (numSamples - 1));
        const int start = centre - kAnaN / 2;
        for (int i = 0; i < kAnaN; ++i)
        {
            const int idx = start + i;
            re[i] = (idx >= 0 && idx < numSamples) ? mono[idx] * window[i] : 0.0f;
            im[i] = 0.0f;
        }
        fftN (re, im);
        for (int k = 0; k < kAnaN / 2; ++k)
        {
            const float m = std::sqrt (re[k] * re[k] + im[k] * im[k]);
            mags[(size_t) f][(size_t) k] = m;
            avg[(size_t) k] += m / (float) nFrames;
        }
    }

    // Fundamental: producto armonico sobre el espectro medio (40 .. 1500 Hz)
    const double binHz = sr / (double) kAnaN;
    const int kMin = std::max (2, (int) (40.0 / binHz)), kMax = std::min (kAnaN / 8, (int) (1500.0 / binHz));
    double bestScore = 0.0; int bestK = 0;
    for (int k = kMin; k <= kMax; ++k)
    {
        double score = 1.0;
        for (int r = 1; r <= 4; ++r)
        {
            // maximo en +-1 bin: un armonico entre dos bins no debe perder frente a uno alineado
            const int c = std::min (k * r, kAnaN / 2 - 2);
            const float m = (c < 24) ? avg[(size_t) c]
                                     : std::max (avg[(size_t) c - 1], std::max (avg[(size_t) c], avg[(size_t) c + 1]));
            score *= (double) m + 1.0e-9;
        }
        if (score > bestScore) { bestScore = score; bestK = k; }
    }

    double f0 = 110.0;
    if (bestK > 0)
    {
        const double a = avg[(size_t) bestK - 1], b = avg[(size_t) bestK], c = avg[(size_t) bestK + 1];
        const double den = a - 2.0 * b + c;
        const double off = std::abs (den) > 1.0e-12 ? 0.5 * (a - c) / den : 0.0;
        f0 = ((double) bestK + std::clamp (off, -0.5, 0.5)) * binHz;
    }
    rootHz = (float) f0;

    // Amplitud de cada armonico = pico del espectro en su banda
    outFrames.assign ((size_t) nFrames * (size_t) kSrcHarm, 0.0f);
    float globalMax = 1.0e-9f;
    for (int f = 0; f < nFrames; ++f)
        for (int h = 1; h <= kSrcHarm; ++h)
        {
            const double lo = ((double) h - 0.5) * f0 / binHz, hi = ((double) h + 0.5) * f0 / binHz;
            if (hi >= kAnaN / 2 - 1 || (double) h * f0 >= 0.45 * sr) break;
            float peak = 0.0f;
            for (int k = std::max (1, (int) std::ceil (lo)); k <= (int) hi; ++k)
                peak = std::max (peak, mags[(size_t) f][(size_t) k]);
            outFrames[(size_t) f * kSrcHarm + (size_t) h - 1] = peak;
            globalMax = std::max (globalMax, peak);
        }

    for (auto& v : outFrames) v = std::clamp (v / globalMax, 0.0f, 1.0f);
    return true;
}

// ---------------------------------------------------------------- tabla por voz
class Table
{
public:
    void invalidate() noexcept { built = false; xfade = 0; since = 1 << 20; }

    // Se llama a ritmo de control. 'maxFreqHz' = frecuencia mas alta que va a leer la voz.
    void update (const SpectrumStore& store, const Params& p, double maxFreqHz, double sr, int stepSamples) noexcept
    {
        since = std::min (since + stepSamples, 1 << 24);
        if (xfade > 0)
            return;

        const int allowed = std::clamp ((int) (0.45 * sr / std::max (20.0, maxFreqHz)), 1, kMaxHarm);
        const int ver = store.getVersion();

        const bool changed   = ! (p == lastParams) || ver != lastVersion;
        const bool aliasRisk = built && allowed < builtHarm;                       // la voz sube de tono
        const bool tooDull   = built && allowed > builtHarm && builtHarm < kMaxHarm && since > 4096;

        if (built && ! aliasRisk && ! tooDull && ! (changed && since >= 512))
            return;

        float a[kSrcHarm], b[kSrcHarm], amp[kMaxHarm + 2];
        if (p.audio && store.hasAudio())
            store.getFrame (p.scan, a);
        else
            store.copy (0, a);
        store.copy (1, b);
        shapeSpectrum (a, b, p, allowed, amp);

        const int target = built ? 1 - active : active;
        fft().build (amp, allowed, p.phase, buf[target]);

        if (built)
        {
            active = target;
            xfade = kFadeLen;
        }
        else
        {
            std::memcpy (buf[1 - target], buf[target], sizeof (float) * kTableSize);
            built = true;
        }

        builtHarm = allowed;
        lastParams = p;
        lastVersion = ver;
        since = 0;
    }

    // phase 0..1. No consume el fundido: llamar a tickFade() una vez por muestra.
    float read (double phase) const noexcept
    {
        const float cur = hermite (buf[active], phase);
        if (xfade <= 0)
            return cur;

        const float old = hermite (buf[1 - active], phase);
        const float t = (float) xfade / (float) kFadeLen;
        return cur + (old - cur) * t;
    }

    void tickFade() noexcept { if (xfade > 0) --xfade; }

    const float* current() const noexcept { return buf[active]; }
    bool isBuilt() const noexcept { return built; }

private:
    static constexpr int kFadeLen = 256;

    static float hermite (const float* t, double phase) noexcept
    {
        const double pos = phase * (double) kTableSize;
        const int i0 = (int) pos;
        const float fr = (float) (pos - (double) i0);
        const int m = kTableSize - 1;
        const float xm1 = t[(i0 - 1) & m], x0 = t[i0 & m], x1 = t[(i0 + 1) & m], x2 = t[(i0 + 2) & m];
        const float c1 = 0.5f * (x1 - xm1);
        const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
        const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
        return ((c3 * fr + c2) * fr + c1) * fr + x0;
    }

    float buf[2][kTableSize] {};
    int active = 0, xfade = 0, builtHarm = 0, since = 1 << 20, lastVersion = -1;
    bool built = false;
    Params lastParams;
};
} // namespace spectral
