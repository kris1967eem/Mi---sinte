#pragma once

// Resintesis espectral de una muestra (C++ puro, sin JUCE).
//
//  1) analyse(): la muestra se divide en fotogramas (ventana Hann de 4096, salto de 1024)
//     y de cada uno se guardan las magnitudes de la FFT. Se hace una sola vez al cargar.
//  2) Lane: cada carril de unison reconstruye el sonido fotograma a fotograma:
//     magnitudes en la posicion de reproduccion -> cambio de tono (desplazar bins) ->
//     operaciones (shift, tilt, blur, filtro espectral) -> fases -> FFT inversa ->
//     ventana -> solapado y suma. Tiempo y tono son independientes: la posicion avanza
//     por su cuenta, el tono solo escala el eje de frecuencias.
//
//  COHERENCE = 0: fases aleatorias (texturas difusas tipo pad, sin ataque).
//  COHERENCE = 1: fases coherentes (el sonido conserva su caracter tonal).

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

namespace resynth
{
inline constexpr int kN        = 4096;
inline constexpr int kHop      = kN / 2;
inline constexpr int kBins     = kN / 2 + 1;
inline constexpr int kAnaHop   = 1024;
inline constexpr int kMaxLanes = 4;
inline constexpr double kPi    = 3.14159265358979323846;
inline constexpr double kRootHz = 261.6255653;     // la muestra suena a su tono original con la nota C4

enum FilterType { FilterOff = 0, FilterLow, FilterHigh, FilterBand, FilterNotch, FilterComb, kNumFilterTypes };

inline const char* const* filterNames() noexcept
{
    static const char* const n[] = { "Off", "Low-pass", "High-pass", "Band-pass", "Notch", "Comb" };
    return n;
}

struct Controls
{
    float coherence = 0.3f;    // 0..1
    float tilt      = 0.0f;    // -1..1
    float blur      = 0.0f;    // 0..1
    float shift     = 0.0f;    // -1..1  (+-1 = +-80 bins, unos 940 Hz a 48 kHz)
    int   filterType = FilterOff;
    float cutoff    = 1.0f;    // 0..1  (30 Hz .. 20 kHz, logaritmico)
    float width     = 0.3f;    // 0..1
};

// ------------------------------------------------------------------------------ FFT
class Fft
{
public:
    Fft()
    {
        for (int i = 0; i < kN / 2; ++i)
        {
            cosT[i] = (float) std::cos (2.0 * kPi * i / kN);
            sinT[i] = (float) std::sin (2.0 * kPi * i / kN);
        }
        for (int i = 0; i < kN; ++i)
        {
            int r = 0, x = i;
            for (int b = 0; b < 12; ++b) { r = (r << 1) | (x & 1); x >>= 1; }
            rev[i] = (uint16_t) r;
        }
        for (int i = 0; i < kN; ++i) hann[i] = 0.5f - 0.5f * (float) std::cos (2.0 * kPi * i / kN);
        for (int k = 1; k < kBins; ++k) log2Bin[k] = std::log2 ((float) k);
        log2Bin[0] = 0.0f;
    }

    // exponente negativo (directa) o positivo (inversa); sin normalizar
    void run (float* re, float* im, bool inverse) const noexcept
    {
        for (int i = 0; i < kN; ++i)
        {
            const int j = rev[i];
            if (i < j) { std::swap (re[i], re[j]); std::swap (im[i], im[j]); }
        }

        const float sgn = inverse ? 1.0f : -1.0f;
        for (int len = 2; len <= kN; len <<= 1)
        {
            const int half = len >> 1, step = kN / len;
            for (int i = 0; i < kN; i += len)
                for (int j = 0; j < half; ++j)
                {
                    const float wr = cosT[j * step], wi = sgn * sinT[j * step];
                    const int u = i + j, v = i + j + half;
                    const float tr = re[v] * wr - im[v] * wi;
                    const float ti = re[v] * wi + im[v] * wr;
                    re[v] = re[u] - tr; im[v] = im[u] - ti;
                    re[u] += tr;        im[u] += ti;
                }
        }
    }

    float hann[kN];
    float log2Bin[kBins];

private:
    float cosT[kN / 2], sinT[kN / 2];
    uint16_t rev[kN];
};

inline const Fft& fft() noexcept { static const Fft f; return f; }

// -------------------------------------------------------------------------- analisis
struct Analysis
{
    int numFrames = 0;
    double sampleRate = 44100.0;
    double lengthSec = 0.0;
    std::vector<float> mag;                                   // numFrames x kBins

    const float* frame (int f) const noexcept { return mag.data() + (size_t) f * (size_t) kBins; }
};

// Fuera del hilo de audio. Limita la muestra a 20 s.
inline std::shared_ptr<Analysis> analyse (const float* mono, int numSamples, double sr)
{
    if (mono == nullptr || numSamples < 512 || sr <= 0.0)
        return nullptr;

    const int maxSamples = (int) (20.0 * sr);
    const int n = std::min (numSamples, maxSamples);

    auto a = std::make_shared<Analysis>();
    a->sampleRate = sr;
    a->lengthSec = (double) n / sr;
    a->numFrames = std::max (2, (n + kAnaHop - 1) / kAnaHop);
    a->mag.assign ((size_t) a->numFrames * (size_t) kBins, 0.0f);

    std::vector<float> re (kN), im (kN);
    const auto& f = fft();

    for (int fr = 0; fr < a->numFrames; ++fr)
    {
        const int start = fr * kAnaHop - kN / 2 + kAnaHop / 2;
        for (int i = 0; i < kN; ++i)
        {
            const int idx = start + i;
            re[(size_t) i] = (idx >= 0 && idx < n) ? mono[idx] * f.hann[i] : 0.0f;
            im[(size_t) i] = 0.0f;
        }
        f.run (re.data(), im.data(), false);

        float* dst = a->mag.data() + (size_t) fr * (size_t) kBins;
        for (int k = 0; k < kBins; ++k)
            dst[k] = std::sqrt (re[(size_t) k] * re[(size_t) k] + im[(size_t) k] * im[(size_t) k]);
    }
    return a;
}

// ----------------------------------------------------------------------------- carril
class Lane
{
public:
    Lane() : ring (2 * kN, 0.0f) {}

    // skip: muestras que se descartan al principio para escalonar los carriles
    void start (const Analysis* analysis, double playbackRate, double ratio, double pos01,
                const Controls& c, uint32_t seed, int skip)
    {
        an = analysis;
        sr = playbackRate;
        pitch = ratio;
        pos = pos01;
        ctl = c;
        rng = seed * 2654435761u + 0x9E3779B9u;
        if (rng == 0) rng = 1;

        std::fill (ring.begin(), ring.end(), 0.0f);
        std::memset (hasPeak, 0, sizeof (hasPeak));
        cur = 0;
        readPos = 0;
        hopIndex = 0;
        nextStart = kHop;

        if (an == nullptr || an->numFrames < 1)
            return;

        addFrame (-kHop);     // solo su segunda mitad: el sonido empieza en el pico de la ventana
        ++hopIndex;
        addFrame (0);
        ++hopIndex;

        skip = std::clamp (skip, 0, kHop - 1);
        readPos = skip;
        untilNext = kHop - skip;
        active = true;
    }

    void stop() noexcept { active = false; an = nullptr; }
    void setRatio (double r) noexcept { pitch = std::clamp (r, 0.0625, 16.0); }
    void setPosition (double p) noexcept { pos = std::clamp (p, 0.0, 1.0); }
    void setControls (const Controls& c) noexcept { ctl = c; }
    bool isActive() const noexcept { return active; }

    float process() noexcept
    {
        if (! active)
            return 0.0f;

        if (untilNext <= 0)
        {
            addFrame (nextStart);
            nextStart += kHop;
            ++hopIndex;
            untilNext = kHop;
        }

        const int idx = readPos & (2 * kN - 1);
        const float y = ring[(size_t) idx];
        ring[(size_t) idx] = 0.0f;
        ++readPos;
        --untilNext;
        return y;
    }

private:
    float rand01() noexcept
    {
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        return (float) (rng & 0xFFFFFF) * (1.0f / 16777216.0f);
    }

    // Reconstruye un fotograma y lo suma en el anillo empezando en 'startIndex'
    void addFrame (int startIndex) noexcept
    {
        static thread_local float tmp[kBins + 2], mag[kBins + 2], re[kN], im[kN];
        const auto& f = fft();

        // 1) magnitudes en la posicion de reproduccion (interpolando entre fotogramas)
        const double fp = pos * (double) (an->numFrames - 1);
        const int f0 = std::clamp ((int) fp, 0, an->numFrames - 1);
        const int f1 = std::min (f0 + 1, an->numFrames - 1);
        const float fr = (float) (fp - (double) f0);
        const float* m0 = an->frame (f0);
        const float* m1 = an->frame (f1);
        for (int k = 0; k < kBins; ++k) tmp[k] = m0[k] + (m1[k] - m0[k]) * fr;
        tmp[kBins] = tmp[kBins + 1] = 0.0f;

        // 2) cambio de tono + desplazamiento de frecuencia: mag[k] = tmp[(k - shift) * sr/sr_file / ratio]
        const double scale = (sr / an->sampleRate) / pitch;
        const double shiftBins = (double) ctl.shift * 80.0;
        for (int k = 0; k < kBins; ++k)
        {
            const double src = ((double) k - shiftBins) * scale;
            if (src < 0.0 || src >= (double) (kBins - 1)) { mag[k] = 0.0f; continue; }
            const int i = (int) src;
            const float t = (float) (src - (double) i);
            mag[k] = tmp[i] + (tmp[i + 1] - tmp[i]) * t;
        }
        mag[0] = 0.0f;
        mag[kBins - 1] = 0.0f;

        // 3) tilt
        const double binHz = sr / (double) kN;
        if (std::abs (ctl.tilt) > 0.001f)
        {
            const float t = ctl.tilt * 0.75f;
            const float c0 = (float) std::log2 (binHz / 1000.0);
            for (int k = 1; k < kBins; ++k)
                mag[k] *= std::clamp (std::exp2 (t * (f.log2Bin[k] + c0)), 0.03f, 30.0f);
        }

        // 4) blur: filtro [1 2 1] repetido
        const int passes = (int) std::lround (std::clamp (ctl.blur, 0.0f, 1.0f) * 8.0f);
        for (int p = 0; p < passes; ++p)
        {
            float prev = 0.0f;
            for (int k = 1; k < kBins - 1; ++k)
            {
                const float centre = mag[k];
                mag[k] = 0.25f * prev + 0.5f * centre + 0.25f * mag[k + 1];
                prev = centre;
            }
        }

        // 5) filtro espectral
        applyFilter (mag, binHz, f);

        // 6) fases: los picos conservan su frecuencia exacta (la fase avanza segun la
        //    frecuencia real medida por interpolacion parabolica); el resto es aleatorio
        static thread_local float lobePhase[kBins];
        static thread_local bool inLobe[kBins];
        std::memset (inLobe, 0, sizeof (inLobe));

        const int next = 1 - cur;
        std::memset (hasPeak[next], 0, sizeof (hasPeak[next]));

        float maxMag = 0.0f;
        for (int k = 1; k < kBins - 1; ++k) maxMag = std::max (maxMag, tmp[k]);
        const float thr = 0.01f * maxMag;
        const double srcBinHz = an->sampleRate / (double) kN;

        for (int k = 2; k < kBins - 3 && maxMag > 0.0f; ++k)
        {
            if (! (tmp[k] > thr && tmp[k] > tmp[k - 1] && tmp[k] >= tmp[k + 1]))
                continue;

            const float a = std::log (tmp[k - 1] + 1.0e-9f), b = std::log (tmp[k] + 1.0e-9f), c = std::log (tmp[k + 1] + 1.0e-9f);
            const float den = a - 2.0f * b + c;
            const float delta = std::abs (den) > 1.0e-9f ? std::clamp (0.5f * (a - c) / den, -0.5f, 0.5f) : 0.0f;

            const double outHz = ((double) k + (double) delta) * srcBinHz * pitch + shiftBins * binHz;
            const double cOut = outHz / binHz;
            const int kc = (int) std::lround (cOut);
            if (kc < 2 || kc > kBins - 3)
                continue;

            double phi0;
            bool found = false;
            double base = 0.0;
            for (int d : { 0, -1, 1 })
                if (hasPeak[cur][kc + d]) { base = acc[cur][kc + d]; found = true; break; }

            if (found) phi0 = base + 2.0 * kPi * outHz * (double) kHop / sr;
            else       phi0 = (double) rand01() * 2.0 * kPi;
            phi0 = std::fmod (phi0, 2.0 * kPi);

            acc[next][kc] = phi0;
            hasPeak[next][kc] = true;
            for (int j = -2; j <= 2; ++j)
            {
                const int kk = kc + j;
                inLobe[kk] = true;
                lobePhase[kk] = (float) (phi0 - kPi * ((double) kk - cOut) * (double) (kN - 1) / (double) kN);
            }
        }
        cur = next;

        // Ventana: la parte coherente ya lleva la ventana Hann del analisis; la parte aleatoria se
        // ventanea convolucionando su espectro con [-1/4 1/2 -1/4] (equivale a multiplicar por Hann).
        static thread_local float rr[kBins], ri[kBins];
        std::memset (re, 0, sizeof (re));
        std::memset (im, 0, sizeof (im));
        std::memset (rr, 0, sizeof (rr));
        std::memset (ri, 0, sizeof (ri));

        const float coh = std::clamp (ctl.coherence, 0.0f, 1.0f);
        for (int k = 1; k < kBins - 1; ++k)
        {
            const float ph = rand01() * 2.0f * (float) kPi;
            float randomMag = mag[k];
            if (inLobe[k])
            {
                randomMag = mag[k] * (1.0f - coh);
                re[k] = mag[k] * coh * std::cos (lobePhase[k]);
                im[k] = mag[k] * coh * std::sin (lobePhase[k]);
            }
            rr[k] = randomMag * std::cos (ph);
            ri[k] = randomMag * std::sin (ph);
        }
        for (int k = 1; k < kBins - 1; ++k)
        {
            re[k] += 0.5f * rr[k] - 0.25f * (rr[k - 1] + rr[k + 1]);
            im[k] += 0.5f * ri[k] - 0.25f * (ri[k - 1] + ri[k + 1]);
        }
        f.run (re, im, true);

        // Ganancia calibrada con senos y ruido para que el nivel de salida iguale al de la muestra
        const float gain = (2.0f / (float) kN) * calibration (coh);
        for (int n = 0; n < kN; ++n)
        {
            const int idx = startIndex + n;
            if (idx < 0) continue;
            ring[(size_t) (idx & (2 * kN - 1))] += re[n] * gain;
        }
    }

    static float calibration (float coh) noexcept
    {
        return coh < 0.3f ? 1.95f + 0.34f * (coh / 0.3f) : 2.29f - 1.305f * ((coh - 0.3f) / 0.7f);
    }

    void applyFilter (float* mag, double binHz, const Fft& f) const noexcept
    {
        if (ctl.filterType == FilterOff)
            return;

        const float fc = 30.0f * std::pow (20000.0f / 30.0f, std::clamp (ctl.cutoff, 0.0f, 1.0f));
        const float widthOct = 0.05f + 2.0f * std::clamp (ctl.width, 0.0f, 1.0f);
        const float lfc = std::log2 (fc);
        const float lb = (float) std::log2 (binHz);

        for (int k = 1; k < kBins - 1; ++k)
        {
            const float d = (f.log2Bin[k] + lb - lfc) / widthOct;       // distancia al corte, en "anchuras"
            float m = 1.0f;
            switch (ctl.filterType)
            {
                case FilterLow:   m = 1.0f / (1.0f + std::exp (std::min (d * 4.0f, 30.0f))); break;
                case FilterHigh:  m = 1.0f - 1.0f / (1.0f + std::exp (std::min (d * 4.0f, 30.0f))); break;
                case FilterBand:  m = std::exp (-0.5f * d * d * 4.0f); break;
                case FilterNotch: m = 1.0f - 0.98f * std::exp (-0.5f * d * d * 4.0f); break;
                case FilterComb:
                {
                    const float hz = (float) ((double) k * binHz);
                    const float depth = std::clamp (ctl.width, 0.0f, 1.0f);
                    m = (1.0f - depth) + depth * (0.5f + 0.5f * std::cos (2.0f * (float) kPi * hz / fc));
                    break;
                }
                default: break;
            }
            mag[k] *= m;
        }
    }

    const Analysis* an = nullptr;
    std::vector<float> ring;
    Controls ctl;
    double sr = 48000.0, pitch = 1.0, pos = 0.0;
    double acc[2][kBins] {};
    bool hasPeak[2][kBins] {};
    int cur = 0;
    int readPos = 0, hopIndex = 0, nextStart = kHop, untilNext = kHop;
    uint32_t rng = 1u;
    bool active = false;
};
} // namespace resynth
