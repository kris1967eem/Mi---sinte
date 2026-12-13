#pragma once

// Resintesis espectral de una muestra (C++ puro, sin JUCE).
//
// Vocoder de fase con bloqueo de fase ("identity phase locking"):
//  - analyse(): STFT de toda la muestra (Hann 4096, salto 1024) guardando magnitud y FASE.
//    La muestra se normaliza de volumen al analizarla.
//  - Lane: reconstruye el sonido fotograma a fotograma. Cada pico espectral conserva su
//    frecuencia exacta (medida con la diferencia de fase entre fotogramas) y arrastra consigo
//    los bins de su region, de modo que a velocidad y tono originales el resultado es
//    practicamente la muestra original. Tiempo y tono son independientes: el vocoder solo
//    cambia el tiempo y el tono se obtiene leyendo su salida a otra velocidad.
//
//  COHERENCE = 1: fiel a la muestra. COHERENCE = 0: fases aleatorias (textura difusa).

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

namespace resynth
{
inline constexpr int kN        = 4096;
inline constexpr int kHop      = 1024;              // salto de analisis = salto de sintesis (75 % de solape)
inline constexpr int kBins     = kN / 2 + 1;
inline constexpr int kAnaHop   = kHop;
inline constexpr int kMaxLanes = 4;
inline constexpr int kLead     = 3;                 // fotogramas de cabecera del analisis
inline constexpr double kPi    = 3.14159265358979323846;
inline constexpr double kRootHz = 261.6255653;      // la muestra suena a su tono original con la nota C4

enum FilterType { FilterOff = 0, FilterLow, FilterHigh, FilterBand, FilterNotch, FilterComb, kNumFilterTypes };

inline const char* const* filterNames() noexcept
{
    static const char* const n[] = { "Off", "Low-pass", "High-pass", "Band-pass", "Notch", "Comb" };
    return n;
}

struct Controls
{
    float coherence = 1.0f;    // 0..1
    float tilt      = 0.0f;    // -1..1
    float blur      = 0.0f;    // 0..1
    float shift     = 0.0f;    // -1..1  (+-1 = +-80 bins, unos 940 Hz a 48 kHz)
    int   filterType = FilterOff;
    float cutoff    = 1.0f;    // 0..1  (30 Hz .. 20 kHz, logaritmico)
    float width     = 0.3f;    // 0..1
    float gain      = 1.0f;    // ganancia lineal de salida
    bool  loopOn    = false;   // bucle sobre la muestra
    float loopStart = 0.0f;    // 0..1 (fraccion de la muestra)
    float loopEnd   = 1.0f;
};

// ------------------------------------------------------------------------------ FFT
template <int Size>
class FftT
{
public:
    FftT()
    {
        for (int i = 0; i < Size / 2; ++i)
        {
            cosT[i] = (float) std::cos (2.0 * kPi * i / Size);
            sinT[i] = (float) std::sin (2.0 * kPi * i / Size);
        }
        int bits = 0;
        while ((1 << bits) < Size) ++bits;
        for (int i = 0; i < Size; ++i)
        {
            int r = 0, x = i;
            for (int b = 0; b < bits; ++b) { r = (r << 1) | (x & 1); x >>= 1; }
            rev[i] = (uint16_t) r;
        }
    }

    // exponente negativo (directa) o positivo (inversa); sin normalizar
    void run (float* re, float* im, bool inverse) const noexcept
    {
        for (int i = 0; i < Size; ++i)
        {
            const int j = rev[i];
            if (i < j) { std::swap (re[i], re[j]); std::swap (im[i], im[j]); }
        }

        const float sgn = inverse ? 1.0f : -1.0f;
        for (int len = 2; len <= Size; len <<= 1)
        {
            const int half = len >> 1, step = Size / len;
            for (int i = 0; i < Size; i += len)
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

private:
    float cosT[Size / 2], sinT[Size / 2];
    uint16_t rev[Size];
};

// Tablas compartidas: FFT completa para el analisis, FFT de media longitud para la sintesis real
struct Tables
{
    FftT<kN> full;
    FftT<kN / 2> half;
    float hann[kN];
    float log2Bin[kBins];
    float twRe[kN / 2], twIm[kN / 2];       // e^{+j 2 pi k / N}

    Tables()
    {
        for (int i = 0; i < kN; ++i) hann[i] = 0.5f - 0.5f * (float) std::cos (2.0 * kPi * i / kN);
        for (int k = 1; k < kBins; ++k) log2Bin[k] = std::log2 ((float) k);
        log2Bin[0] = 0.0f;
        for (int k = 0; k < kN / 2; ++k)
        {
            twRe[k] = (float) std::cos (2.0 * kPi * k / kN);
            twIm[k] = (float) std::sin (2.0 * kPi * k / kN);
        }
    }

    // out[n] = sum_k X[k] e^{+j 2 pi k n / N}  para un espectro hermitiano X[0..N/2] (X[N-k] = conj X[k]).
    // Usa una FFT compleja de N/2 puntos.
    void inverseReal (const float* xr, const float* xi, float* out) const noexcept
    {
        static thread_local float zr[kN / 2], zi[kN / 2];
        constexpr int M = kN / 2;

        for (int k = 0; k < M; ++k)
        {
            const float ar = xr[k], ai = xi[k];
            const float br = (k == 0) ? xr[M] : xr[M - k];             // X[k+M]
            const float bi = (k == 0) ? xi[M] : -xi[M - k];
            const float er = 0.5f * (ar + br), ei = 0.5f * (ai + bi);  // E_k
            const float dr = 0.5f * (ar - br), di = 0.5f * (ai - bi);  // (X[k] - X[k+M]) / 2
            const float orr = dr * twRe[k] - di * twIm[k];             // O_k = D_k * e^{+j2 pi k/N}
            const float oii = dr * twIm[k] + di * twRe[k];
            zr[k] = er - oii;                                          // Z_k = E_k + j O_k
            zi[k] = ei + orr;
        }
        half.run (zr, zi, true);
        for (int m = 0; m < M; ++m)
        {
            out[2 * m]     = 2.0f * zr[m];
            out[2 * m + 1] = 2.0f * zi[m];
        }
    }
};

inline const Tables& tables() noexcept { static const Tables t; return t; }

// -------------------------------------------------------------------------- analisis
struct Analysis
{
    int numFrames = 0;
    double sampleRate = 44100.0;
    double lengthSec = 0.0;
    float gain = 1.0f;                                        // normalizacion de volumen aplicada
    int numSamples = 0;                                       // longitud de la muestra analizada
    std::vector<float> mag;                                   // numFrames x kBins
    std::vector<float> phase;                                 // numFrames x kBins
    std::vector<float> wave;                                  // forma de onda mono normalizada (para dibujarla)
    std::vector<unsigned char> transient;                     // 1 = fotograma con ataque

    const float* frame (int f) const noexcept      { return mag.data() + (size_t) f * (size_t) kBins; }
    const float* phaseFrame (int f) const noexcept { return phase.data() + (size_t) f * (size_t) kBins; }
};

// Fuera del hilo de audio. Limita la muestra a 20 s.
inline std::shared_ptr<Analysis> analyse (const float* mono, int numSamples, double sr)
{
    if (mono == nullptr || numSamples < 512 || sr <= 0.0)
        return nullptr;

    const int n = std::min (numSamples, (int) (20.0 * sr));

    // Normalizacion de volumen: RMS de las partes no silenciosas -> 0.3 (una sierra tiene 0.58)
    float peak = 0.0f;
    for (int i = 0; i < n; ++i) peak = std::max (peak, std::abs (mono[i]));
    if (peak < 1.0e-6f)
        return nullptr;

    double sum = 0.0; long count = 0;
    for (int i = 0; i < n; ++i)
        if (std::abs (mono[i]) > 0.02f * peak) { sum += (double) mono[i] * mono[i]; ++count; }
    const double rms = count > 0 ? std::sqrt (sum / (double) count) : (double) peak;

    auto a = std::make_shared<Analysis>();
    a->sampleRate = sr;
    a->numSamples = n;
    a->lengthSec = (double) n / sr;
    a->gain = (float) std::clamp (0.3 / std::max (1.0e-6, rms), 0.25, 12.0);
    a->numFrames = (n + kAnaHop - 1) / kAnaHop + kLead + 1;
    a->mag.assign ((size_t) a->numFrames * (size_t) kBins, 0.0f);
    a->phase.assign ((size_t) a->numFrames * (size_t) kBins, 0.0f);
    a->transient.assign ((size_t) a->numFrames, 0);

    std::vector<float> re (kN), im (kN);
    const auto& t = tables();

    for (int fr = 0; fr < a->numFrames; ++fr)
    {
        const int start = (fr - kLead) * kAnaHop;      // el fotograma 'kLead' empieza en la muestra 0
        for (int i = 0; i < kN; ++i)
        {
            const int idx = start + i;
            re[(size_t) i] = (idx >= 0 && idx < n) ? mono[idx] * a->gain * t.hann[i] : 0.0f;
            im[(size_t) i] = 0.0f;
        }
        t.full.run (re.data(), im.data(), false);

        float* m = a->mag.data() + (size_t) fr * (size_t) kBins;
        float* p = a->phase.data() + (size_t) fr * (size_t) kBins;
        for (int k = 0; k < kBins; ++k)
        {
            m[k] = std::sqrt (re[(size_t) k] * re[(size_t) k] + im[(size_t) k] * im[(size_t) k]);
            p[k] = std::atan2 (im[(size_t) k], re[(size_t) k]);
        }
    }

    // Forma de onda normalizada y deteccion de ataques (aumento brusco de energia y de flujo espectral)
    a->wave.resize ((size_t) n);
    for (int i = 0; i < n; ++i) a->wave[(size_t) i] = mono[i] * a->gain;

    double prevEnergy = 0.0;
    for (int fr = 0; fr < a->numFrames; ++fr)
    {
        const float* m = a->frame (fr);
        const float* mp = a->frame (std::max (0, fr - 1));
        double energy = 0.0, flux = 0.0, total = 0.0;
        for (int k = 1; k < 800 && k < kBins; ++k)
        {
            energy += (double) m[k] * m[k];
            total += m[k];
            flux += std::max (0.0f, m[k] - mp[k]);
        }
        const bool attack = fr > kLead && total > 1.0e-6 && flux / total > 0.4 && energy > 1.6 * prevEnergy && energy > 1.0e-3;
        a->transient[(size_t) fr] = attack ? 1 : 0;
        prevEnergy = energy;
    }
    return a;
}

// ----------------------------------------------------------------------------- carril
class Lane
{
public:
    Lane() : ring ((size_t) kRing, 0.0f) {}

    // skip: muestras de salida que se descartan al principio para escalonar los carriles
    void start (const Analysis* analysis, double playbackRate, double ratio, double pos01, double speed,
                const Controls& c, uint32_t seed, int skip)
    {
        an = analysis;
        sr = playbackRate;
        setRatio (ratio);
        posBase = std::clamp (pos01, 0.0, 1.0);
        speedRate = speed;
        ctl = c;
        rng = seed * 2654435761u + 0x9E3779B9u;
        if (rng == 0) rng = 1;

        std::fill (ring.begin(), ring.end(), 0.0f);
        std::memset (hasPeak, 0, sizeof (hasPeak));
        cur = 0;
        lastFrame = -100;
        elapsed = 0.0;
        active = false;

        if (an == nullptr || an->numFrames < 2)
            return;

        // Cabecera: los tres fotogramas anteriores al inicio y el primero
        nextStart = -kLead * kHop;
        while (nextStart <= 0)
        {
            addFrame (nextStart, (double) (nextStart / kHop), true);
            nextStart += kHop;
        }

        elapsed = speedRate / pitch;            // el siguiente fotograma ya es el siguiente del analisis
        readPos = (double) std::clamp (skip, 0, kHop - 1);
        cleared = 0;
        active = true;
    }

    // El analisis se sustituye por otra version editada con las mismas dimensiones (sin reiniciar la nota)
    void rebind (const Analysis* newAnalysis) noexcept { if (active && newAnalysis != nullptr) an = newAnalysis; }
    void setRatio (double r) noexcept { pitch = std::clamp (r, 0.0625, 8.0); }
    void setPlayback (double pos01, double speed) noexcept { posBase = std::clamp (pos01, 0.0, 1.0); speedRate = speed; }
    void setControls (const Controls& c) noexcept { ctl = c; }
    void stop() noexcept { active = false; an = nullptr; }
    bool isActive() const noexcept { return active; }

    float process() noexcept
    {
        if (! active)
            return 0.0f;

        // Genera los fotogramas que hagan falta antes de leer
        while ((int) readPos + 3 >= nextStart)
        {
            addFrame (nextStart, elapsed, false);
            nextStart += kHop;
            elapsed += speedRate / pitch;       // fotogramas de analisis que avanza cada fotograma de sintesis
        }

        // Interpolacion de Lagrange de 4 puntos (cambio de tono)
        const int i0 = (int) readPos;
        const float fr = (float) (readPos - (double) i0);
        const float ym1 = at (i0 - 1), y0 = at (i0), y1 = at (i0 + 1), y2 = at (i0 + 2);
        float y = ym1 * (-fr * (fr - 1.0f) * (fr - 2.0f) / 6.0f)
                + y0  * ((fr + 1.0f) * (fr - 1.0f) * (fr - 2.0f) / 2.0f)
                + y1  * (-(fr + 1.0f) * fr * (fr - 2.0f) / 2.0f)
                + y2  * ((fr + 1.0f) * fr * (fr - 1.0f) / 6.0f);

        readPos += pitch;
        const int limit = (int) readPos - 3;
        while (cleared < limit)
        {
            ring[(size_t) (cleared & kRingMask)] = 0.0f;
            ++cleared;
        }

        y *= ctl.gain;

        // limitador suave por si la muestra tiene picos muy altos
        const float a = std::abs (y);
        if (a > 0.9f)
            y = std::copysign (0.9f + 0.1f * std::tanh ((a - 0.9f) / 0.1f), y);
        return y;
    }

private:
    static constexpr int kRing = 4 * kN;
    static constexpr int kRingMask = kRing - 1;

    float at (int i) const noexcept { return ring[(size_t) (i & kRingMask)]; }

    float rand01() noexcept
    {
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        return (float) (rng & 0xFFFFFF) * (1.0f / 16777216.0f);
    }

    static float wrapPi (float x) noexcept
    {
        const float twoPi = 2.0f * (float) kPi;
        x = std::fmod (x + (float) kPi, twoPi);
        if (x < 0.0f) x += twoPi;
        return x - (float) kPi;
    }

    // Reconstruye un fotograma (posicion 'frameOffset' respecto al punto de lectura) y lo suma en el anillo
    void addFrame (int startIndex, double frameOffset, bool startup) noexcept
    {
        static thread_local float M[kBins + 2], P[kBins], Pp[kBins], outMag[kBins + 2], outPh[kBins + 2];
        static thread_local float xr[kBins], xi[kBins], td[kN];
        static thread_local int peaks[kBins];
        const auto& t = tables();

        // 1) fotograma de analisis que toca ahora (el contenido avanza segun SPEED)
        const double span = std::max (2.0, (double) an->numSamples / (double) kHop);     // fotogramas de contenido
        double fp = (double) kLead + posBase * span + frameOffset;
        if (! startup)
        {
            const bool loop = ctl.loopOn && ctl.loopEnd > ctl.loopStart + 0.002f;
            const double a0 = (double) kLead + (loop ? (double) ctl.loopStart * span : 0.0);
            const double a1 = (double) kLead + (loop ? (double) ctl.loopEnd * span : span);
            const double len = std::max (1.0, a1 - a0);
            if (fp >= a1)       fp = a0 + std::fmod (fp - a0, len);
            else if (fp < a0 && (loop || fp < (double) kLead)) { fp = a1 - std::fmod (a0 - fp, len); }
        }
        const int f = std::clamp ((int) std::lround (fp), 0, an->numFrames - 1);
        const int fPrev = std::max (0, f - 1);
        const bool sequential = (f == lastFrame + 1) && std::abs (speedRate / pitch - 1.0) < 1.0e-3;
        const bool attack = (f != lastFrame) && f < (int) an->transient.size() && an->transient[(size_t) f] != 0;
        lastFrame = f;

        const float* m0 = an->frame (f);
        const float* p0 = an->phaseFrame (f);
        const float* p1 = an->phaseFrame (fPrev);
        std::memcpy (M, m0, sizeof (float) * (size_t) kBins);
        std::memcpy (P, p0, sizeof (float) * (size_t) kBins);
        std::memcpy (Pp, p1, sizeof (float) * (size_t) kBins);
        M[kBins] = M[kBins + 1] = 0.0f;

        const double binHz = sr / (double) kN;

        // 2) tilt y blur sobre las magnitudes
        if (std::abs (ctl.tilt) > 0.001f)
        {
            const float tl = ctl.tilt * 0.75f;
            const float c0 = (float) std::log2 (binHz * pitch / 1000.0);
            for (int k = 1; k < kBins; ++k)
                M[k] *= std::clamp (std::exp2 (tl * (t.log2Bin[k] + c0)), 0.03f, 30.0f);
        }
        const int passes = (int) std::lround (std::clamp (ctl.blur, 0.0f, 1.0f) * 8.0f);
        for (int p = 0; p < passes; ++p)
        {
            float prev = 0.0f;
            for (int k = 1; k < kBins - 1; ++k)
            {
                const float centre = M[k];
                M[k] = 0.25f * prev + 0.5f * centre + 0.25f * M[k + 1];
                prev = centre;
            }
        }

        // 3) picos espectrales
        float maxMag = 0.0f;
        for (int k = 1; k < kBins - 1; ++k) maxMag = std::max (maxMag, M[k]);
        int numPeaks = 0;
        if (maxMag > 1.0e-9f)
        {
            const float thr = 1.0e-4f * maxMag;
            for (int k = 2; k < kBins - 2; ++k)
                if (M[k] > thr && M[k] >= M[k - 1] && M[k] > M[k + 1])
                    peaks[numPeaks++] = k;
        }

        std::memset (outMag, 0, sizeof (outMag));
        std::memset (outPh, 0, sizeof (outPh));

        // 4) por cada pico: frecuencia exacta, fase acumulada y arrastre de su region
        const float shiftBins = ctl.shift * 80.0f;
        const int dInt = (int) std::lround (shiftBins);
        const float omegaShift = shiftBins * 2.0f * (float) kPi / (float) kN;
        const int next = 1 - cur;
        std::memset (hasPeak[next], 0, sizeof (hasPeak[next]));

        for (int i = 0; i < numPeaks; ++i)
        {
            const int p = peaks[i];
            const int lo = (i == 0) ? 1 : (peaks[i - 1] + p) / 2 + 1;
            const int hi = (i == numPeaks - 1) ? kBins - 2 : (p + peaks[i + 1]) / 2;

            const float omega = 2.0f * (float) kPi * (float) p / (float) kN;
            const float dev = wrapPi ((P[p] - Pp[p]) - omega * (float) kHop) / (float) kHop;
            const float omegaTrue = omega + dev + omegaShift;

            const int pOut = p + dInt;
            double psi;
            bool found = false;
            double base = 0.0;
            if (pOut >= 1 && pOut < kBins - 1)
                for (int d : { 0, -1, 1 })
                    if (pOut + d >= 0 && pOut + d < kBins && hasPeak[cur][pOut + d]) { base = acc[cur][pOut + d]; found = true; break; }

            psi = found ? base + (double) omegaTrue * (double) kHop : (double) P[p] + (double) omegaShift * (double) kHop;
            if ((sequential || attack) && dInt == 0 && std::abs (ctl.shift) < 1.0e-4f)
                psi = (double) P[p];             // reproduccion a velocidad original: se recupera la fase exacta del analisis
            psi = std::fmod (psi, 2.0 * kPi);

            if (pOut >= 1 && pOut < kBins - 1)
            {
                acc[next][pOut] = psi;
                hasPeak[next][pOut] = true;
            }

            for (int k = lo; k <= hi; ++k)
            {
                const int ko = k + dInt;
                if (ko < 1 || ko >= kBins - 1) continue;
                outMag[ko] = M[k];
                outPh[ko] = (float) std::fmod (psi + (double) (P[k] - P[p]), 2.0 * kPi);
            }
        }
        cur = next;

        // 5) filtro espectral y antialiasing para la lectura a otra velocidad
        applyMask (outMag, binHz, t);

        // 6) fases (COHERENCE mezcla fase conservada y aleatoria) y FFT inversa real
        const float coh = std::clamp (ctl.coherence, 0.0f, 1.0f);
        xr[0] = xi[0] = 0.0f;
        xr[kBins - 1] = xi[kBins - 1] = 0.0f;
        for (int k = 1; k < kBins - 1; ++k)
        {
            float ph = outPh[k];
            if (coh < 0.999f)
                ph = coh * ph + (1.0f - coh) * (rand01() * 2.0f * (float) kPi);
            xr[k] = outMag[k] * std::cos (ph);
            xi[k] = outMag[k] * std::sin (ph);
        }
        t.inverseReal (xr, xi, td);

        // 7) ventana de sintesis y suma (solape del 75 %: la suma de Hann^2 vale 1.5)
        const float gain = (1.0f / (float) kN) * (1.0f / 1.5f) * calibration (coh);
        for (int n = 0; n < kN; ++n)
        {
            const int idx = startIndex + n;
            if (idx < 0) continue;
            ring[(size_t) (idx & kRingMask)] += td[n] * t.hann[n] * gain;
        }
    }

    // Con fases aleatorias el nivel es algo distinto que con fases conservadas
    static float calibration (float coh) noexcept
    {
        static const float pts[5] = { 2.10f, 2.05f, 1.84f, 1.27f, 1.0f };      // coh = 0, .25, .5, .75, 1
        const float x = std::clamp (coh, 0.0f, 1.0f) * 4.0f;
        const int i = std::min ((int) x, 3);
        return pts[i] + (pts[i + 1] - pts[i]) * (x - (float) i);
    }

    void applyMask (float* mag, double binHz, const Tables& t) const noexcept
    {
        // antialiasing: al leer a 'pitch' veces la velocidad, lo que supere Nyquist/pitch se apaga
        if (pitch > 1.0)
        {
            const int top = (int) ((double) (kBins - 1) / pitch * 0.95);
            const int fadeStart = (int) ((double) top * 0.9);
            for (int k = fadeStart; k < kBins - 1; ++k)
            {
                const float g = k >= top ? 0.0f : 1.0f - (float) (k - fadeStart) / (float) std::max (1, top - fadeStart);
                mag[k] *= g;
            }
        }

        if (ctl.filterType == FilterOff)
            return;

        // El corte se expresa en Hz de salida; el vocoder trabaja a 1/pitch de esa frecuencia
        const float fc = (30.0f * std::pow (20000.0f / 30.0f, std::clamp (ctl.cutoff, 0.0f, 1.0f))) / (float) pitch;
        const float widthOct = 0.05f + 2.0f * std::clamp (ctl.width, 0.0f, 1.0f);
        const float lfc = std::log2 (fc);
        const float lb = (float) std::log2 (binHz);

        for (int k = 1; k < kBins - 1; ++k)
        {
            const float d = (t.log2Bin[k] + lb - lfc) / widthOct;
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
    double sr = 48000.0, pitch = 1.0, posBase = 0.0, speedRate = 1.0, elapsed = 0.0, readPos = 0.0;
    double acc[2][kBins] {};
    bool hasPeak[2][kBins] {};
    int cur = 0, nextStart = 0, cleared = 0, lastFrame = -100;
    uint32_t rng = 1u;
    bool active = false;
};
} // namespace resynth
