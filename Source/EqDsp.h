#pragma once

// ============================================================================
//  EqDsp.h
//  Nucleo DSP del modulo EQUALIZER. C++17 puro: NO depende de JUCE (se puede probar fuera del plugin).
//
//  8 bandas en serie:  [1] Low Cut (HP)  [2] Low Shelf  [3-6] Bell x4  [7] High Shelf  [8] High Cut (LP)
//    - Low Cut / High Cut: Butterworth de 12, 24, 36 o 48 dB/oct (cascada de biquads).
//    - Shelves y Bells: biquads RBJ con prewarp; la ganancia de un corte es exactamente la inversa del realce.
//    - Cada banda puede actuar sobre Stereo, solo Mid o solo Side.
//  Calidad de audio:
//    - Todo el procesado en double (coeficientes y estados, forma TDF2 transpuesta): ruido y deriva numerica
//      despreciables incluso con filtros de 20 Hz.
//    - Fase minima. Calidad Standard: latencia cero. Calidad High: los filtros trabajan a 2x (sobremuestreo con half-band
//      de fase lineal, ~27 muestras de latencia) y la respuesta sigue a la curva analogica hasta 20 kHz, sin el
//      estrechamiento ("cramping") de los filtros digitales cerca de Nyquist. El MIX usa el seco retrasado igual.
//    - Parametros suavizados (frecuencia y Q en escala logaritmica, ganancia en dB) y coeficientes recalculados cada 32
//      muestras solo cuando algo se mueve: sin "zipper", sin clics al automatizar.
//    - Una banda de ganancia a 0 dB (o apagada) NO consume CPU. Con el modulo apagado no procesa nada.
//  ON/OFF del modulo y HP/LP de cada banda se conectan/desconectan con crossfade de 10-20 ms.
// ============================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstring>

#include "DistortionDsp.h"   // reutiliza los filtros half-band (sobremuestreo 2x)

namespace eq
{
inline constexpr double kPiD = 3.14159265358979323846;
inline constexpr int kNumBands = 8;
inline constexpr int kMaxSections = 4;
inline constexpr int kChunk = 32;

enum class BandKind { HighPass, LowShelf, Bell, HighShelf, LowPass };
enum class ChannelMode : int { Stereo = 0, Mid, Side };

inline BandKind bandKind (int band) noexcept
{
    if (band == 0) return BandKind::HighPass;
    if (band == 1) return BandKind::LowShelf;
    if (band == kNumBands - 2) return BandKind::HighShelf;
    if (band == kNumBands - 1) return BandKind::LowPass;
    return BandKind::Bell;
}

inline bool hasGain (BandKind k) noexcept { return k == BandKind::LowShelf || k == BandKind::Bell || k == BandKind::HighShelf; }

inline float defaultFreq (int band) noexcept
{
    static constexpr float f[kNumBands] = { 30.0f, 120.0f, 250.0f, 1000.0f, 3500.0f, 8000.0f, 10000.0f, 18000.0f };
    return f[std::clamp (band, 0, kNumBands - 1)];
}

inline float defaultQ (int band) noexcept
{
    const auto k = bandKind (band);
    return k == BandKind::Bell ? 1.0f : 0.707f;
}

struct BandSettings
{
    bool on = true;
    float freq = 1000.0f;     // 20..20000
    float gainDb = 0.0f;      // -24..24
    float q = 1.0f;           // 0.1..18
    int mode = 0;             // ChannelMode
    int slope = 0;            // 0..3 -> 12, 24, 36, 48 dB/oct (solo HP / LP)
};

struct Settings
{
    bool on = false;
    int quality = 1;                 // 0 = Standard (1x, latencia cero), 1 = High (2x, respuesta sin "cramping")
    float mix = 1.0f;
    float outputDb = 0.0f;
    std::array<BandSettings, kNumBands> bands;

    Settings()
    {
        for (int i = 0; i < kNumBands; ++i)
        {
            bands[(size_t) i].freq = defaultFreq (i);
            bands[(size_t) i].q = defaultQ (i);
            bands[(size_t) i].on = hasGain (bandKind (i));   // HP y LP nacen apagados
        }
    }
};

// ---------------------------------------------------------------------------
//  Diseño de coeficientes (double). a0 = 1.
// ---------------------------------------------------------------------------
struct Coefs { double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0; };

struct Cascade
{
    int n = 0;                       // 0 = transparente
    Coefs c[kMaxSections];
};

inline Coefs normalised (double b0, double b1, double b2, double a0, double a1, double a2) noexcept
{
    const double inv = 1.0 / a0;
    return { b0 * inv, b1 * inv, b2 * inv, a1 * inv, a2 * inv };
}

inline Cascade design (BandKind kind, double sr, double freq, double gainDb, double q, int slope) noexcept
{
    Cascade out;
    const double f = std::clamp (freq, 10.0, 0.49 * sr);
    const double w0 = 2.0 * kPiD * f / sr;
    const double cw = std::cos (w0), sw = std::sin (w0);
    const double qq = std::clamp (q, 0.05, 40.0);

    switch (kind)
    {
        case BandKind::Bell:
        {
            if (std::fabs (gainDb) < 1.0e-4) return out;
            const double A = std::pow (10.0, gainDb / 40.0);
            const double al = sw / (2.0 * qq);
            out.n = 1;
            out.c[0] = normalised (1.0 + al * A, -2.0 * cw, 1.0 - al * A, 1.0 + al / A, -2.0 * cw, 1.0 - al / A);
            break;
        }
        case BandKind::LowShelf:
        {
            if (std::fabs (gainDb) < 1.0e-4) return out;
            const double A = std::pow (10.0, gainDb / 40.0);
            const double al = sw / (2.0 * qq);
            const double t = 2.0 * std::sqrt (A) * al;
            out.n = 1;
            out.c[0] = normalised (A * ((A + 1.0) - (A - 1.0) * cw + t),
                                   2.0 * A * ((A - 1.0) - (A + 1.0) * cw),
                                   A * ((A + 1.0) - (A - 1.0) * cw - t),
                                   (A + 1.0) + (A - 1.0) * cw + t,
                                   -2.0 * ((A - 1.0) + (A + 1.0) * cw),
                                   (A + 1.0) + (A - 1.0) * cw - t);
            break;
        }
        case BandKind::HighShelf:
        {
            if (std::fabs (gainDb) < 1.0e-4) return out;
            const double A = std::pow (10.0, gainDb / 40.0);
            const double al = sw / (2.0 * qq);
            const double t = 2.0 * std::sqrt (A) * al;
            out.n = 1;
            out.c[0] = normalised (A * ((A + 1.0) + (A - 1.0) * cw + t),
                                   -2.0 * A * ((A - 1.0) + (A + 1.0) * cw),
                                   A * ((A + 1.0) + (A - 1.0) * cw - t),
                                   (A + 1.0) - (A - 1.0) * cw + t,
                                   2.0 * ((A - 1.0) - (A + 1.0) * cw),
                                   (A + 1.0) - (A - 1.0) * cw - t);
            break;
        }
        case BandKind::HighPass:
        case BandKind::LowPass:
        {
            // Butterworth: Q de cada seccion segun el orden
            static constexpr double kQ2[1] = { 0.70710678118654752 };
            static constexpr double kQ4[2] = { 0.54119610014619698, 1.3065629648763766 };
            static constexpr double kQ6[3] = { 0.51763809020504152, 0.70710678118654752, 1.9318516525781366 };
            static constexpr double kQ8[4] = { 0.50979557910415917, 0.60134488693504529, 0.89997622313641570, 2.5629154477415055 };
            const double* qs = kQ2;
            int sections = 1;
            switch (std::clamp (slope, 0, 3))
            {
                case 1: qs = kQ4; sections = 2; break;
                case 2: qs = kQ6; sections = 3; break;
                case 3: qs = kQ8; sections = 4; break;
                default: break;
            }

            out.n = sections;
            for (int i = 0; i < sections; ++i)
            {
                const double al = sw / (2.0 * qs[i]);
                if (kind == BandKind::HighPass)
                    out.c[i] = normalised ((1.0 + cw) * 0.5, -(1.0 + cw), (1.0 + cw) * 0.5, 1.0 + al, -2.0 * cw, 1.0 - al);
                else
                    out.c[i] = normalised ((1.0 - cw) * 0.5, 1.0 - cw, (1.0 - cw) * 0.5, 1.0 + al, -2.0 * cw, 1.0 - al);
            }
            break;
        }
    }
    return out;
}

// Respuesta en magnitud (dB) de una cascada a una frecuencia
inline double magnitudeDb (const Cascade& cas, double freq, double sr) noexcept
{
    const double w = 2.0 * kPiD * std::min (freq, 0.499 * sr) / sr;
    const std::complex<double> z1 = std::polar (1.0, -w);
    const std::complex<double> z2 = z1 * z1;

    double db = 0.0;
    for (int i = 0; i < cas.n; ++i)
    {
        const auto& c = cas.c[i];
        const auto num = c.b0 + c.b1 * z1 + c.b2 * z2;
        const auto den = 1.0 + c.a1 * z1 + c.a2 * z2;
        db += 20.0 * std::log10 (std::max (std::abs (num) / std::max (std::abs (den), 1.0e-30), 1.0e-30));
    }
    return db;
}

// Respuesta de una banda segun sus ajustes (0 dB si esta apagada). Para la interfaz.
inline double bandResponseDb (int band, const BandSettings& s, double freq, double sr) noexcept
{
    if (! s.on)
        return 0.0;
    return magnitudeDb (design (bandKind (band), sr, s.freq, s.gainDb, s.q, s.slope), freq, sr);
}

inline double totalResponseDb (const Settings& st, double freq, double sr) noexcept
{
    double db = 0.0;
    for (int i = 0; i < kNumBands; ++i)
        db += bandResponseDb (i, st.bands[(size_t) i], freq, sr);
    return db;
}

// ---------------------------------------------------------------------------
//  Procesador
// ---------------------------------------------------------------------------
class Processor
{
public:
    static constexpr int kHighLatency = distortion::kHb1C;

    void prepare (double sampleRate)
    {
        sr = sampleRate;
        smoothA = 1.0 - std::exp (-(double) kChunk / (0.012 * sr));
        bandRampStep = (double) kChunk / (0.015 * sr);
        enableStep = 1.0 / std::max (1.0, 0.01 * sr);
        mixA = 1.0 - std::exp (-(double) kChunk / (0.015 * sr));
        outA = 1.0 - std::exp (-(double) kChunk / (0.015 * sr));
        for (int c = 0; c < 2; ++c)
        {
            up[c].q = distortion::kHb1Q;
            dn[c].p = distortion::kHb1P;
        }
        applyQuality();
        reset();
    }

    void reset() noexcept
    {
        clearAll();
        eCur = 0.0;
        idle = true;
    }

    void setSettings (const Settings& s) noexcept { settings = s; }
    bool isIdle() const noexcept { return idle; }
    int getLatency() const noexcept { return os == 2 ? kHighLatency : 0; }

    void process (float* left, float* right, int numSamples) noexcept
    {
        if (idle)
        {
            if (! settings.on)
                return;

            applyQuality();
            clearAll();
            eCur = 0.0;
            idle = false;
        }
        else if ((settings.quality > 0 ? 2 : 1) != os)
        {
            // cambio de calidad en marcha: se reinicia todo y el efecto entra con rampa
            applyQuality();
            clearAll();
            eCur = 0.0;
        }

        int pos = 0;
        while (pos < numSamples)
        {
            const int n = std::min (kChunk, numSamples - pos);
            processChunk (left + pos, right + pos, n);
            pos += n;
        }

        if (! settings.on && eCur <= 0.0)
            idle = true;
    }

private:
    struct Section { double z1 = 0.0, z2 = 0.0; };

    struct BandState
    {
        double lf = 0.0, gain = 0.0, lq = 0.0, am = 0.0;
        bool active = false, designed = false;
        int mode = 0, slope = 0;
        double dLf = 0.0, dGain = 0.0, dLq = 0.0;
        Cascade cas;
        Section st[2][kMaxSections];

        void clearStates() noexcept
        {
            for (auto& ch : st)
                for (auto& s : ch)
                    s = Section();
        }
        void clear() noexcept { clearStates(); active = false; designed = false; }
    };

    static inline double filt (const Cascade& cas, Section* st, double x) noexcept
    {
        for (int k = 0; k < cas.n; ++k)
        {
            const Coefs& c = cas.c[k];
            const double y = c.b0 * x + st[k].z1;
            st[k].z1 = c.b1 * x - c.a1 * y + st[k].z2;
            st[k].z2 = c.b2 * x - c.a2 * y;
            x = y;
        }
        return x;
    }

    void applyQuality() noexcept
    {
        os = settings.quality > 0 ? 2 : 1;
        srEff = sr * (double) os;
    }

    void clearAll() noexcept
    {
        for (auto& b : bands)
            b.clear();
        for (int c = 0; c < 2; ++c)
        {
            up[c].reset();
            dn[c].reset();
        }
        std::memset (histL, 0, sizeof (histL));
        std::memset (histR, 0, sizeof (histR));
        wp = 0;
        snapSmoothers();
    }

    double clampFreq (double f) const noexcept { return std::clamp (f, 10.0, 0.49 * srEff); }

    void snapSmoothers() noexcept
    {
        for (int i = 0; i < kNumBands; ++i)
        {
            auto& b = bands[(size_t) i];
            const auto& s = settings.bands[(size_t) i];
            const bool g = hasGain (bandKind (i));
            b.lf = std::log (clampFreq (s.freq));
            b.lq = std::log (std::clamp ((double) s.q, 0.05, 40.0));
            b.gain = g && s.on ? (double) s.gainDb : 0.0;
            b.am = (! g && s.on) ? 1.0 : 0.0;
            b.mode = s.mode;
            b.slope = s.slope;
            b.designed = false;
        }
        mixCur = settings.mix;
        outCur = std::pow (10.0, (double) settings.outputDb / 20.0);
    }

    // Suaviza una banda, decide si trabaja y recalcula coeficientes si cambio algo.
    bool updateBand (int i, double& am0, double& am1) noexcept
    {
        auto& b = bands[(size_t) i];
        const auto& s = settings.bands[(size_t) i];
        const BandKind kind = bandKind (i);
        const bool g = hasGain (kind);

        const double lfT = std::log (clampFreq (s.freq));
        const double lqT = std::log (std::clamp ((double) s.q, 0.05, 40.0));
        const double gT = (g && s.on) ? (double) s.gainDb : 0.0;

        b.lf += (lfT - b.lf) * smoothA;
        b.lq += (lqT - b.lq) * smoothA;
        b.gain += (gT - b.gain) * smoothA;
        if (std::fabs (b.lf - lfT) < 1.0e-5) b.lf = lfT;
        if (std::fabs (b.lq - lqT) < 1.0e-5) b.lq = lqT;
        if (std::fabs (b.gain - gT) < 1.0e-4) b.gain = gT;

        am0 = b.am;
        if (! g)
        {
            const double amT = s.on ? 1.0 : 0.0;
            b.am += std::clamp (amT - b.am, -bandRampStep, bandRampStep);
        }
        am1 = b.am;

        const bool wantActive = g ? (std::fabs (b.gain) > 0.0 || std::fabs (gT) > 0.0) : (b.am > 0.0 || s.on);
        if (! wantActive)
        {
            if (b.active)
                b.clear();
            return false;
        }

        // cambio de canal o de pendiente: estados limpios
        if (s.mode != b.mode || s.slope != b.slope)
        {
            b.mode = s.mode;
            b.slope = s.slope;
            b.clearStates();
            b.designed = false;
        }

        b.active = true;

        if (! b.designed || b.lf != b.dLf || b.lq != b.dLq || b.gain != b.dGain)
        {
            b.cas = design (kind, srEff, std::exp (b.lf), b.gain, std::exp (b.lq), b.slope);
            b.dLf = b.lf;  b.dLq = b.lq;  b.dGain = b.gain;
            b.designed = true;
        }
        return true;
    }

    void runBand (BandState& b, double am0, double am1, bool gainKind, double* l, double* r, int n) noexcept
    {
        if (b.cas.n == 0 && gainKind)
            return;

        const double inv = 1.0 / (double) n;
        const auto mode = (ChannelMode) std::clamp (b.mode, 0, 2);

        for (int i = 0; i < n; ++i)
        {
            const double a = gainKind ? 1.0 : am0 + (am1 - am0) * (double) (i + 1) * inv;

            if (mode == ChannelMode::Stereo)
            {
                const double yl = filt (b.cas, b.st[0], l[i]);
                const double yr = filt (b.cas, b.st[1], r[i]);
                l[i] += a * (yl - l[i]);
                r[i] += a * (yr - r[i]);
            }
            else
            {
                const double m = 0.5 * (l[i] + r[i]);
                const double s = 0.5 * (l[i] - r[i]);
                double m2 = m, s2 = s;
                if (mode == ChannelMode::Mid)
                    m2 = m + a * (filt (b.cas, b.st[0], m) - m);
                else
                    s2 = s + a * (filt (b.cas, b.st[1], s) - s);
                l[i] = m2 + s2;
                r[i] = m2 - s2;
            }
        }
    }

    void processChunk (float* L, float* R, int n) noexcept
    {
        const int m = n * os;                       // muestras a la frecuencia de trabajo
        double xl[kChunk * 2], xr[kChunk * 2];
        float dryL[kChunk], dryR[kChunk];

        for (int i = 0; i < n; ++i)
        {
            dryL[i] = L[i];
            dryR[i] = R[i];
            histL[(wp + i) & kHistMask] = L[i];
            histR[(wp + i) & kHistMask] = R[i];
        }

        if (os == 1)
        {
            for (int i = 0; i < n; ++i) { xl[i] = (double) L[i]; xr[i] = (double) R[i]; }
        }
        else
        {
            for (int i = 0; i < n; ++i)
            {
                float a0, a1, b0, b1;
                up[0].process (L[i], a0, a1);
                up[1].process (R[i], b0, b1);
                xl[2 * i] = (double) a0;  xl[2 * i + 1] = (double) a1;
                xr[2 * i] = (double) b0;  xr[2 * i + 1] = (double) b1;
            }
        }

        for (int bi = 0; bi < kNumBands; ++bi)
        {
            double am0 = 1.0, am1 = 1.0;
            if (updateBand (bi, am0, am1))
                runBand (bands[(size_t) bi], am0, am1, hasGain (bandKind (bi)), xl, xr, m);
        }

        // Proteccion NaN/Inf
        double chk = 0.0;
        for (int i = 0; i < m; ++i)
            chk += xl[i] + xr[i];
        if (! std::isfinite (chk))
        {
            for (auto& b : bands)
                b.clear();
            for (int c = 0; c < 2; ++c) { up[c].reset(); dn[c].reset(); }
            for (int i = 0; i < m; ++i)
                xl[i] = xr[i] = 0.0;
        }

        double wetL[kChunk], wetR[kChunk];
        if (os == 1)
        {
            for (int i = 0; i < n; ++i) { wetL[i] = xl[i]; wetR[i] = xr[i]; }
        }
        else
        {
            for (int i = 0; i < n; ++i)
            {
                wetL[i] = (double) dn[0].process ((float) xl[2 * i], (float) xl[2 * i + 1]);
                wetR[i] = (double) dn[1].process ((float) xr[2 * i], (float) xr[2 * i + 1]);
            }
        }

        const double mix0 = mixCur;
        mixCur += ((double) settings.mix - mixCur) * mixA;
        const double out0 = outCur;
        outCur += (std::pow (10.0, (double) settings.outputDb / 20.0) - outCur) * outA;

        const double e0 = eCur;
        const double eT = settings.on ? 1.0 : 0.0;
        const double de = enableStep * (double) n;
        eCur = eT > e0 ? std::min (eT, e0 + de) : std::max (eT, e0 - de);

        const int lat = getLatency();
        const double inv = 1.0 / (double) n;
        for (int i = 0; i < n; ++i)
        {
            const double t = (double) (i + 1) * inv;
            const double mix = mix0 + (mixCur - mix0) * t;
            const double og = out0 + (outCur - out0) * t;
            const double e = e0 + (eCur - e0) * t;

            const int w = wp + i - lat;
            const double dl = (double) dryL[i], dr = (double) dryR[i];
            const double ddl = (double) histL[w & kHistMask], ddr = (double) histR[w & kHistMask];
            const double yl = ddl * (1.0 - mix) + wetL[i] * og * mix;
            const double yr = ddr * (1.0 - mix) + wetR[i] * og * mix;
            L[i] = (float) (dl * (1.0 - e) + yl * e);
            R[i] = (float) (dr * (1.0 - e) + yr * e);
        }

        wp = (wp + n) & kHistMask;
    }

    static constexpr int kHistSize = 128;
    static constexpr int kHistMask = kHistSize - 1;

    double sr = 44100.0, srEff = 44100.0;
    int os = 1;
    double smoothA = 0.05, bandRampStep = 0.05, enableStep = 0.001, mixA = 0.05, outA = 0.05;
    Settings settings;
    std::array<BandState, kNumBands> bands;
    distortion::HbUp<distortion::kHb1C> up[2];
    distortion::HbDown<distortion::kHb1C> dn[2];
    float histL[kHistSize] {};
    float histR[kHistSize] {};
    int wp = 0;
    double eCur = 0.0, mixCur = 1.0, outCur = 1.0;
    bool idle = true;
};

}   // namespace eq
