#pragma once

// ============================================================================
//  DistortionDsp.h
//  Nucleo DSP del modulo DISTORSION. C++17 puro: NO depende de JUCE (se puede probar fuera del plugin).
//
//  Tipos (9):  Tube, Tape, Soft Clip, Overdrive, Fuzz, Hard Clip, Wavefold, Rectifier, Bitcrush.
//
//  Calidad:
//    - Cada curva de saturacion usa ADAA de 1er orden (anti-derivative anti-aliasing, calculado en double):
//      reduce mucho el aliasing sin gastar CPU extra.
//    - Calidad Eco = 1x (solo ADAA), Normal = 2x, High = 4x. El sobremuestreo usa filtros half-band FIR de fase lineal
//      (equiripple, ~-70 dB de rechazo) con polifase: solo se calculan las muestras utiles.
//    - Bitcrush NO se sobremuestrea ni usa ADAA (el aliasing es parte del efecto).
//
//  Cadena por canal:  TIGHT (paso alto 2o orden) -> pre-filtro del tipo -> DRIVE -> BIAS -> [OS + ADAA] -> post del tipo
//                     -> bloqueo de DC -> TONE (tilt) -> auto-ganancia + OUTPUT.
//  MIX en paralelo con la senal seca retrasada lo mismo que el sobremuestreo (sin filtro peine).
//  Cambio de TIPO o CALIDAD: crossfade de 15 ms entre dos nucleos. ON/OFF: rampa de 20 ms. Apagado = no procesa.
//  Sin reservas de memoria ni bloqueos en process(). Memoria fija (arrays), tamano de bloque libre.
// ============================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace distortion
{
inline constexpr double kPiD = 3.14159265358979323846;
inline constexpr int kChunk = 32;               // tamano del bloque de control (muestras)
inline constexpr float kBiasScale = 0.6f;       // BIAS = +-1 -> desplazamiento de +-0.6 en la entrada de la curva

enum class Type : int { Tube = 0, Tape, SoftClip, Overdrive, Fuzz, HardClip, Wavefold, Rectifier, Bitcrush };
inline constexpr int kNumTypes = 9;

enum class Quality : int { Eco = 0, Normal, High };   // 1x, 2x, 4x
inline constexpr int kNumQualities = 3;

struct Settings
{
    bool on = false;
    Type type = Type::Tube;
    Quality quality = Quality::Normal;
    bool autoGain = true;
    float drive = 0.35f;      // 0..1
    float bias = 0.0f;        // -1..1
    float shape = 0.5f;       // 0..1 (segun el tipo: asimetria, fold sine->triangle, cantidad de rectificacion)
    float tightHz = 10.0f;    // 10..800 (paso alto previo)
    float tone = 0.0f;        // -1..1 (tilt oscuro <-> brillante)
    float mix = 1.0f;         // 0..1
    float outputDb = 0.0f;    // -24..12
    float bits = 8.0f;        // 1..16 (Bitcrush)
    float rate = 4.0f;        // 1..64 factor de reduccion de frecuencia de muestreo (Bitcrush)
};

// ---------------------------------------------------------------------------
//  Utilidades
// ---------------------------------------------------------------------------
inline double logcosh (double x) noexcept
{
    x = std::fabs (x);
    return x + std::log1p (std::exp (-2.0 * x)) - 0.69314718055994531;
}

inline float onePoleCoef (double fc, double sr) noexcept
{
    fc = std::min (fc, 0.45 * sr);
    return (float) (1.0 - std::exp (-2.0 * kPiD * fc / sr));
}

// ---------------------------------------------------------------------------
//  Half-band FIR (fase lineal). Coeficientes diseñados con Remez, ganancia DC = 1.
//  Etapa 1 (44.1k -> 88.2k): 55 taps. Etapa 2 (88.2k -> 176.4k): 15 taps.
//  Q = 2*h[2i] (interpolador, incluye la ganancia x2), P = h[2i] (diezmador).
// ---------------------------------------------------------------------------
inline constexpr float kHb1Q[14] = {
    -4.689396948e-04f, 1.054975934e-03f, -2.166038068e-03f, 3.961338310e-03f, -6.694267088e-03f, 1.068218816e-02f, -1.633298620e-02f, 2.421691501e-02f, -3.522050034e-02f, 5.093240997e-02f, -7.470176891e-02f, 1.152571811e-01f, -2.048055116e-01f, 6.342850034e-01f};
inline constexpr float kHb1P[14] = {
    -2.344698474e-04f, 5.274879669e-04f, -1.083019034e-03f, 1.980669155e-03f, -3.347133544e-03f, 5.341094082e-03f, -8.166493102e-03f, 1.210845750e-02f, -1.761025017e-02f, 2.546620498e-02f, -3.735088446e-02f, 5.762859056e-02f, -1.024027558e-01f, 3.171425017e-01f};
inline constexpr float kHb2Q[4] = {
    -7.478877153e-03f, 4.115941322e-02f, -1.447128038e-01f, 6.110322677e-01f};
inline constexpr float kHb2P[4] = {
    -3.739438576e-03f, 2.057970661e-02f, -7.235640191e-02f, 3.055161339e-01f};

inline constexpr int kHb1C = 27;
inline constexpr int kHb2C = 7;

template <int C>
struct HbUp
{
    static constexpr int kHist = C + 1;
    static constexpr int kPairs = (C + 1) / 2;
    const float* q = nullptr;
    float buf[2 * kHist] {};
    int pos = 0;

    void reset() noexcept { std::memset (buf, 0, sizeof (buf)); pos = 0; }

    // Entra 1 muestra, salen 2 (la primera y la segunda en el tiempo)
    inline void process (float x, float& first, float& second) noexcept
    {
        pos = (pos == 0) ? kHist - 1 : pos - 1;
        buf[pos] = x;
        buf[pos + kHist] = x;
        const float* w = buf + pos;

        float acc = 0.0f;
        for (int i = 0; i < kPairs; ++i)
            acc += q[i] * (w[i] + w[C - i]);

        first = acc;
        second = w[(C - 1) / 2];
    }
};

template <int C>
struct HbDown
{
    static constexpr int kHist = C + 1;
    static constexpr int kPairs = (C + 1) / 2;
    static constexpr int kDelay = (C + 1) / 2;
    const float* p = nullptr;
    float ebuf[2 * kHist] {};
    float odl[kDelay] {};
    int epos = 0, oi = 0;

    void reset() noexcept { std::memset (ebuf, 0, sizeof (ebuf)); std::memset (odl, 0, sizeof (odl)); epos = 0; oi = 0; }

    // Entran 2 muestras (en orden temporal), sale 1
    inline float process (float first, float second) noexcept
    {
        epos = (epos == 0) ? kHist - 1 : epos - 1;
        ebuf[epos] = first;
        ebuf[epos + kHist] = first;
        const float* w = ebuf + epos;

        float acc = 0.0f;
        for (int i = 0; i < kPairs; ++i)
            acc += p[i] * (w[i] + w[C - i]);

        const float old = odl[oi];
        odl[oi] = second;
        oi = (oi + 1 == kDelay) ? 0 : oi + 1;
        return acc + 0.5f * old;
    }
};

// ---------------------------------------------------------------------------
//  Estado de un canal
// ---------------------------------------------------------------------------
struct Chan
{
    // paso alto TIGHT (biquad TDF2)
    float hz1 = 0.0f, hz2 = 0.0f;

    // sobremuestreo
    HbUp<kHb1C> up1;   HbDown<kHb1C> dn1;
    HbUp<kHb2C> up2;   HbDown<kHb2C> dn2;

    // ADAA
    double xPrev = 0.0, fPrev = 0.0;

    // filtros de un polo de los tipos
    float lpPre = 0.0f;      // Overdrive: separador 720 Hz;  Tape: enfasis
    float lpInv = 0.0f;      // Tape: de-enfasis (inverso exacto)
    float lpBump = 0.0f;     // Tape: head bump
    float lpPost = 0.0f;     // post de cada tipo

    // salida
    float dcX = 0.0f, dcY = 0.0f;
    float toneLp = 0.0f;

    // Bitcrush
    float phase = 1.0f, held = 0.0f;

    Chan()
    {
        up1.q = kHb1Q;  dn1.p = kHb1P;
        up2.q = kHb2Q;  dn2.p = kHb2P;
    }

    void reset() noexcept
    {
        hz1 = hz2 = 0.0f;
        up1.reset(); dn1.reset(); up2.reset(); dn2.reset();
        xPrev = fPrev = 0.0;
        lpPre = lpInv = lpBump = lpPost = 0.0f;
        dcX = dcY = 0.0f;
        toneLp = 0.0f;
        phase = 1.0f; held = 0.0f;
    }
};

// Coeficientes dependientes de la frecuencia de muestreo + parametros del tipo
struct ShaperCtx
{
    float shape = 0.5f;
    float aOd = 0.0f;        // 720 Hz
    float aOdPost = 0.0f;    // 7 kHz
    float aTapePre = 0.0f;   // 3 kHz (enfasis)
    float aTapeBump = 0.0f;  // 80 Hz
    float aTapePost = 0.0f;  // 16 kHz
    float aTubePost = 0.0f;  // 14 kHz
    float aFuzzPost = 0.0f;  // 6.5 kHz
};

// ---------------------------------------------------------------------------
//  Curvas. Cada una tiene f(u) y su primitiva F1(u) (F1(0) = 0) para ADAA.
//  pre(): lo que va antes de la curva (incluye DRIVE).  post(): lo que va despues (a la frecuencia base).
// ---------------------------------------------------------------------------
struct ShTube
{
    double g;       // saturacion del semiciclo negativo (asimetria)
    float aPost;
    explicit ShTube (const ShaperCtx& c) : g (1.0 + 1.6 * (double) c.shape), aPost (c.aTubePost) {}

    static constexpr bool kMonotonic = true;
    inline double f (double u) const noexcept { return u >= 0.0 ? std::tanh (u) : g * std::tanh (u / g); }
    inline double F1 (double u) const noexcept { return u >= 0.0 ? logcosh (u) : g * g * logcosh (u / g); }
    inline float pre (Chan&, float x, float gain) const noexcept { return x * gain; }
    inline float post (Chan& c, float y) const noexcept { c.lpPost += aPost * (y - c.lpPost); return c.lpPost; }
};

struct ShTape
{
    static constexpr float kEmph = 0.9f;
    float aPre, aBump, aPost;
    explicit ShTape (const ShaperCtx& c) : aPre (c.aTapePre), aBump (c.aTapeBump), aPost (c.aTapePost) {}

    static constexpr bool kMonotonic = true;
    inline double f (double u) const noexcept { return u / std::sqrt (1.0 + u * u); }
    inline double F1 (double u) const noexcept { return std::sqrt (1.0 + u * u) - 1.0; }

    inline float pre (Chan& c, float x, float gain) const noexcept
    {
        c.lpPre += aPre * (x - c.lpPre);
        return (x + kEmph * (x - c.lpPre)) * gain;       // enfasis de agudos antes de saturar
    }

    inline float post (Chan& c, float z) const noexcept
    {
        // inverso exacto del enfasis: y + k (y - lp(y)) = z
        const float y = (z + kEmph * (1.0f - aPre) * c.lpInv) / (1.0f + kEmph - kEmph * aPre);
        c.lpInv += aPre * (y - c.lpInv);

        c.lpBump += aBump * (y - c.lpBump);              // head bump: realce suave de graves
        const float w = y + 0.22f * c.lpBump;

        c.lpPost += aPost * (w - c.lpPost);              // perdida de agudos de la cinta
        return c.lpPost;
    }
};

struct ShSoft
{
    explicit ShSoft (const ShaperCtx&) {}
    static constexpr bool kMonotonic = true;
    inline double f (double u) const noexcept { return std::tanh (u); }
    inline double F1 (double u) const noexcept { return logcosh (u); }
    inline float pre (Chan&, float x, float gain) const noexcept { return x * gain; }
    inline float post (Chan&, float y) const noexcept { return y; }
};

struct ShOverdrive
{
    float aSplit, aPost;
    explicit ShOverdrive (const ShaperCtx& c) : aSplit (c.aOd), aPost (c.aOdPost) {}

    static constexpr bool kMonotonic = true;
    inline double f (double u) const noexcept { return std::asinh (u); }
    inline double F1 (double u) const noexcept { return u * std::asinh (u) - std::sqrt (1.0 + u * u) + 1.0; }

    // Graves casi limpios, medios y agudos con toda la ganancia (la "joroba" de medios del overdrive clasico)
    inline float pre (Chan& c, float x, float gain) const noexcept
    {
        c.lpPre += aSplit * (x - c.lpPre);
        const float hp = x - c.lpPre;
        const float gLow = std::sqrt (std::sqrt (gain));   // gain^0.25: algo de cuerpo en graves
        return c.lpPre * gLow + hp * gain;
    }

    inline float post (Chan& c, float y) const noexcept { c.lpPost += aPost * (y - c.lpPost); return c.lpPost; }
};

struct ShFuzz
{
    double h;       // altura del semiciclo negativo
    float aPost;
    explicit ShFuzz (const ShaperCtx& c) : h (1.0 - 0.7 * (double) c.shape), aPost (c.aFuzzPost) {}

    static constexpr bool kMonotonic = true;
    inline double f (double u) const noexcept
    {
        return u >= 0.0 ? 1.0 - std::exp (-u) : -h * (1.0 - std::exp (u / h));
    }
    inline double F1 (double u) const noexcept
    {
        return u >= 0.0 ? u + std::exp (-u) - 1.0 : -h * u + h * h * (std::exp (u / h) - 1.0);
    }
    inline float pre (Chan&, float x, float gain) const noexcept { return x * gain; }
    inline float post (Chan& c, float y) const noexcept { c.lpPost += aPost * (y - c.lpPost); return c.lpPost; }
};

struct ShHard
{
    explicit ShHard (const ShaperCtx&) {}
    static constexpr bool kMonotonic = true;
    inline double f (double u) const noexcept { return std::clamp (u, -1.0, 1.0); }
    inline double F1 (double u) const noexcept { const double a = std::fabs (u); return a <= 1.0 ? 0.5 * u * u : a - 0.5; }
    inline float pre (Chan&, float x, float gain) const noexcept { return x * gain; }
    inline float post (Chan&, float y) const noexcept { return y; }
};

// Wavefolder: mezcla entre pliegue senoidal (shape 0) y triangular (shape 1). Periodo 4, pico 1.
struct ShFold
{
    double s;
    explicit ShFold (const ShaperCtx& c) : s ((double) c.shape) {}

    static constexpr bool kMonotonic = false;

    static inline double wrap4 (double u) noexcept
    {
        double w = u + 1.0;
        w -= 4.0 * std::floor (w * 0.25);
        return w;                                   // 0..4
    }
    inline double f (double u) const noexcept
    {
        const double w = wrap4 (u);
        const double tri = w < 2.0 ? w - 1.0 : 3.0 - w;
        return (1.0 - s) * std::sin (0.5 * kPiD * u) + s * tri;
    }
    inline double F1 (double u) const noexcept
    {
        const double w = wrap4 (u);
        const double H = (w < 2.0 ? 0.5 * w * w - w : 3.0 * w - 0.5 * w * w - 4.0) + 0.5;
        return (1.0 - s) * (2.0 / kPiD) * (1.0 - std::cos (0.5 * kPiD * u)) + s * H;
    }
    // Pendiente en 0 (para compensar el nivel)
    inline double slope0() const noexcept { return (1.0 - s) * 0.5 * kPiD + s; }

    inline float pre (Chan&, float x, float gain) const noexcept { return x * gain; }
    inline float post (Chan&, float y) const noexcept { return y; }
};

// Rectificador: mezcla senal / media onda / onda completa sobre una senal ya saturada con tanh
struct ShRect
{
    double alpha, beta;
    explicit ShRect (const ShaperCtx& c) : alpha (1.0 - (double) c.shape), beta ((double) c.shape) {}

    static constexpr bool kMonotonic = true;
    inline double f (double u) const noexcept { const double t = std::tanh (u); return alpha * t + beta * std::fabs (t); }
    inline double F1 (double u) const noexcept { return logcosh (u) * (alpha + (u >= 0.0 ? beta : -beta)); }
    inline float pre (Chan&, float x, float gain) const noexcept { return x * gain; }
    inline float post (Chan&, float y) const noexcept { return y; }
};

// Escoge la curva segun el tipo y llama a fn(curva). Bitcrush no usa curva (se maneja aparte).
template <class Fn>
inline void withShaper (Type t, const ShaperCtx& ctx, Fn&& fn)
{
    switch (t)
    {
        case Type::Tube:      fn (ShTube (ctx));      break;
        case Type::Tape:      fn (ShTape (ctx));      break;
        case Type::SoftClip:  fn (ShSoft (ctx));      break;
        case Type::Overdrive: fn (ShOverdrive (ctx)); break;
        case Type::Fuzz:      fn (ShFuzz (ctx));      break;
        case Type::HardClip:  fn (ShHard (ctx));      break;
        case Type::Wavefold:  fn (ShFold (ctx));      break;
        case Type::Rectifier: fn (ShRect (ctx));      break;
        case Type::Bitcrush:  break;
    }
}

// Ganancia maxima de DRIVE (dB) segun el tipo; el knob recorre 0..max con curva 0.7
inline float getMaxDriveDb (Type t) noexcept
{
    switch (t)
    {
        case Type::Tube:      return 36.0f;
        case Type::Tape:      return 30.0f;
        case Type::SoftClip:  return 42.0f;
        case Type::Overdrive: return 40.0f;
        case Type::Fuzz:      return 54.0f;
        case Type::HardClip:  return 42.0f;
        case Type::Wavefold:  return 28.0f;
        case Type::Rectifier: return 36.0f;
        case Type::Bitcrush:  return 24.0f;
    }
    return 36.0f;
}

inline float driveToGain (Type t, float drive) noexcept
{
    const float d = std::clamp (drive, 0.0f, 1.0f);
    return std::pow (10.0f, getMaxDriveDb (t) * std::pow (d, 1.4f) / 20.0f);
}

inline float quantize (float x, float bits) noexcept
{
    const float levels = std::exp2 (std::max (bits, 1.0f) - 1.0f);
    return std::floor (x * levels + 0.5f) / levels;
}

// Curva estatica normalizada para dibujarla en la interfaz (entrada -1..1). No incluye filtros ni nivel de salida.
inline float curve (const Settings& s, float x) noexcept
{
    const float g = driveToGain (s.type, s.drive);
    const float u = x * g + s.bias * kBiasScale;

    if (s.type == Type::Bitcrush)
        return quantize (std::clamp (u, -1.0f, 1.0f), s.bits);

    ShaperCtx ctx;
    ctx.shape = s.shape;
    float y = 0.0f;
    withShaper (s.type, ctx, [&] (const auto& sh) { y = (float) sh.f ((double) u); });
    return y;
}

// ---------------------------------------------------------------------------
//  Core: un tipo + una calidad, estereo
// ---------------------------------------------------------------------------
class Core
{
public:
    void prepare (double sampleRate)
    {
        sr = sampleRate;
        ctx.aOd = onePoleCoef (720.0, sr);
        ctx.aOdPost = onePoleCoef (7000.0, sr);
        ctx.aTapePre = onePoleCoef (3000.0, sr);
        ctx.aTapeBump = onePoleCoef (80.0, sr);
        ctx.aTapePost = onePoleCoef (16000.0, sr);
        ctx.aTubePost = onePoleCoef (14000.0, sr);
        ctx.aFuzzPost = onePoleCoef (6500.0, sr);
        toneA = onePoleCoef (900.0, sr);
        dcR = (float) std::exp (-2.0 * kPiD * 8.0 / sr);
        smoothA = 1.0f - (float) std::exp (-(double) kChunk / (0.02 * sr));
        reset();
    }

    // Fija tipo y calidad y borra todos los estados (los parametros continuos saltan a su valor, sin deslizar)
    void configure (Type newType, Quality newQuality) noexcept
    {
        type = newType;
        quality = newQuality;
        reset();
    }

    void reset() noexcept
    {
        for (auto& c : ch)
            c.reset();
        driveS = tgt.drive;  biasS = tgt.bias;  shapeS = tgt.shape;  tightS = tgt.tightHz;
        toneS = tgt.tone;    outS = tgt.outputDb;
        gPrev = driveToGain (type, driveS);
        oPrev = computeOut (gPrev);
    }

    // Parametros continuos (tipo y calidad no se tocan aqui)
    void setSettings (const Settings& s) noexcept { tgt = s; }

    Type getType() const noexcept { return type; }
    Quality getQuality() const noexcept { return quality; }

    // Latencia (muestras a la frecuencia base) de la ruta humeda
    int getLatency() const noexcept
    {
        if (type == Type::Bitcrush) return 0;
        switch (quality)
        {
            case Quality::Eco:    return 0;
            case Quality::Normal: return kHb1C;
            case Quality::High:   return (int) std::lround ((double) kHb1C + 0.5 * (double) kHb2C);
        }
        return 0;
    }

    // n <= kChunk. Solo senal humeda.
    void process (const float* inL, const float* inR, float* outL, float* outR, int n) noexcept
    {
        const float a = smoothA;
        driveS += (tgt.drive - driveS) * a;
        biasS  += (tgt.bias - biasS) * a;
        shapeS += (tgt.shape - shapeS) * a;
        tightS += (tgt.tightHz - tightS) * a;
        toneS  += (tgt.tone - toneS) * a;
        outS   += (tgt.outputDb - outS) * a;

        updateTight();

        const float gNew = driveToGain (type, driveS);
        const float oNew = computeOut (gNew);

        Chunk k;
        k.g0 = gPrev;  k.g1 = gNew;
        k.o0 = oPrev;  k.o1 = oNew;
        k.bias = biasS * kBiasScale;
        const float dB = 9.0f * toneS;
        k.gl = std::pow (10.0f, -dB / 20.0f);
        k.gh = std::pow (10.0f, dB / 20.0f);
        gPrev = gNew;
        oPrev = oNew;

        ctx.shape = shapeS;
        float* const outs[2] = { outL, outR };
        const float* const ins[2] = { inL, inR };

        if (type == Type::Bitcrush)
        {
            for (int c = 0; c < 2; ++c)
                runCrush (ch[c], ins[c], outs[c], n, k);
        }
        else
        {
            withShaper (type, ctx, [&] (const auto& sh)
            {
                for (int c = 0; c < 2; ++c)
                {
                    switch (quality)
                    {
                        case Quality::Eco:    runChan<1> (ch[c], ins[c], outs[c], n, k, sh); break;
                        case Quality::Normal: runChan<2> (ch[c], ins[c], outs[c], n, k, sh); break;
                        case Quality::High:   runChan<4> (ch[c], ins[c], outs[c], n, k, sh); break;
                    }
                }
            });
        }
    }

private:
    struct Chunk { float g0 = 1, g1 = 1, o0 = 1, o1 = 1, bias = 0, gl = 1, gh = 1; };

    // ganancia de salida = compensacion automatica de nivel * OUTPUT
    float computeOut (float g) const noexcept
    {
        float comp = 1.0f;
        if (tgt.autoGain)
        {
            ShaperCtx cx = ctx;
            cx.shape = shapeS;
            switch (type)
            {
                case Type::Wavefold:
                {
                    ShFold sh (cx);
                    comp = (float) (1.0 / sh.slope0());
                    break;
                }
                case Type::Bitcrush:
                    comp = 0.5f / std::max (std::min (0.5f * g, 1.0f), 1.0e-3f);   // el cuantizador recorta a +-1
                    break;
                default:
                    withShaper (type, cx, [&] (const auto& sh)
                    {
                        const float ref = (float) std::fabs (sh.f (0.5 * (double) g));
                        comp = 0.5f / std::max (ref, 1.0e-3f);   // una senal de 0.5 de amplitud sale con ~0.5 a cualquier DRIVE
                    });
                    break;
            }
        }
        return comp * std::pow (10.0f, outS / 20.0f);
    }

    void updateTight() noexcept
    {
        const double fc = std::clamp ((double) tightS, 5.0, 0.45 * sr);
        const double w0 = 2.0 * kPiD * fc / sr;
        const double cw = std::cos (w0), alpha = std::sin (w0) / (2.0 * 0.70710678118654752);
        const double a0 = 1.0 + alpha;
        hb0 = (float) (((1.0 + cw) * 0.5) / a0);
        hb1 = (float) (-(1.0 + cw) / a0);
        ha1 = (float) (-2.0 * cw / a0);
        ha2 = (float) ((1.0 - alpha) / a0);
    }

    inline float tight (Chan& c, float x) const noexcept
    {
        const float y = hb0 * x + c.hz1;
        c.hz1 = hb1 * x - ha1 * y + c.hz2;
        c.hz2 = hb0 * x - ha2 * y;       // b2 == b0
        return y;
    }

    // Salida comun: bloqueo de DC + TONE + ganancia
    inline float finish (Chan& c, float y, const Chunk& k, float og) const noexcept
    {
        const float d = y - c.dcX + dcR * c.dcY;
        c.dcX = y;
        c.dcY = d;

        c.toneLp += toneA * (d - c.toneLp);
        const float t = k.gl * c.toneLp + k.gh * (d - c.toneLp);
        return std::clamp (t * og, -16.0f, 16.0f);
    }

    template <class Sh>
    static inline float adaa (const Sh& sh, Chan& c, double u) noexcept
    {
        const double F = sh.F1 (u);
        const double d = u - c.xPrev;
        const double y = std::fabs (d) < 1.0e-6 ? sh.f (0.5 * (u + c.xPrev)) : (F - c.fPrev) / d;
        c.xPrev = u;
        c.fPrev = F;
        return (float) y;
    }

    template <int OS, class Sh>
    void runChan (Chan& c, const float* in, float* out, int n, const Chunk& k, const Sh& sh) const noexcept
    {
        const float inv = 1.0f / (float) n;

        for (int i = 0; i < n; ++i)
        {
            const float t = (float) (i + 1) * inv;
            const float g = k.g0 + (k.g1 - k.g0) * t;
            const float og = k.o0 + (k.o1 - k.o0) * t;

            float x = tight (c, in[i]);
            x = sh.pre (c, x, g) + k.bias;

            float y;
            if constexpr (OS == 1)
            {
                y = adaa (sh, c, (double) x);
            }
            else if constexpr (OS == 2)
            {
                float a0, a1;
                c.up1.process (x, a0, a1);
                const float y0 = adaa (sh, c, (double) a0);
                const float y1 = adaa (sh, c, (double) a1);
                y = c.dn1.process (y0, y1);
            }
            else
            {
                float a0, a1;
                c.up1.process (x, a0, a1);

                float b0, b1, b2, b3;
                c.up2.process (a0, b0, b1);
                c.up2.process (a1, b2, b3);

                const float z0 = adaa (sh, c, (double) b0);
                const float z1 = adaa (sh, c, (double) b1);
                const float z2 = adaa (sh, c, (double) b2);
                const float z3 = adaa (sh, c, (double) b3);

                const float d0 = c.dn2.process (z0, z1);
                const float d1 = c.dn2.process (z2, z3);
                y = c.dn1.process (d0, d1);
            }

            y = sh.post (c, y);
            out[i] = finish (c, y, k, og);
        }
    }

    // Bitcrush: sin sobremuestreo ni ADAA (el aliasing es el caracter del efecto)
    void runCrush (Chan& c, const float* in, float* out, int n, const Chunk& k) const noexcept
    {
        const float inv = 1.0f / (float) n;
        const float step = 1.0f / std::max (tgt.rate, 1.0f);
        const float bits = std::clamp (tgt.bits, 1.0f, 16.0f);

        for (int i = 0; i < n; ++i)
        {
            const float t = (float) (i + 1) * inv;
            const float g = k.g0 + (k.g1 - k.g0) * t;
            const float og = k.o0 + (k.o1 - k.o0) * t;

            const float x = tight (c, in[i]) * g + k.bias;

            c.phase += step;
            if (c.phase >= 1.0f)
            {
                c.phase -= std::floor (c.phase);
                c.held = quantize (std::clamp (x, -1.0f, 1.0f), bits);
            }

            out[i] = finish (c, c.held, k, og);
        }
    }

    double sr = 44100.0;
    ShaperCtx ctx;
    float toneA = 0.1f, dcR = 0.999f, smoothA = 0.05f;
    float hb0 = 1, hb1 = -2, ha1 = 0, ha2 = 0;

    Type type = Type::Tube;
    Quality quality = Quality::Normal;
    Settings tgt;
    float driveS = 0, biasS = 0, shapeS = 0.5f, tightS = 10, toneS = 0, outS = 0;
    float gPrev = 1.0f, oPrev = 1.0f;
    std::array<Chan, 2> ch;
};

// ---------------------------------------------------------------------------
//  Processor: dos nucleos (crossfade al cambiar tipo/calidad), ON/OFF con rampa, MIX con seco alineado
// ---------------------------------------------------------------------------
class Processor
{
public:
    void prepare (double sampleRate)
    {
        sr = sampleRate;
        for (auto& c : cores)
            c.prepare (sr);

        enableStep = 1.0f / (float) std::max (1.0, 0.02 * sr);
        xfadeStep = 1.0f / (float) std::max (1.0, 0.015 * sr);
        mixA = 1.0f - (float) std::exp (-(double) kChunk / (0.015 * sr));
        reset();
    }

    void reset() noexcept
    {
        std::memset (histL, 0, sizeof (histL));
        std::memset (histR, 0, sizeof (histR));
        wp = 0;
        eCur = 0.0f;
        crossfading = false;
        xPos = 0.0f;
        active = 0;
        idle = true;
        mixCur = settings.mix;
        cores[0].setSettings (settings);
        cores[1].setSettings (settings);
        cores[0].configure (settings.type, settings.quality);
    }

    void setSettings (const Settings& s) noexcept
    {
        settings = s;
        cores[0].setSettings (s);
        cores[1].setSettings (s);
    }

    bool isIdle() const noexcept { return idle; }

    void process (float* left, float* right, int numSamples) noexcept
    {
        const bool wantActive = settings.on && settings.mix > 0.0005f;

        if (idle)
        {
            if (! wantActive)
                return;

            // Activacion: estados limpios y seco sin historia
            std::memset (histL, 0, sizeof (histL));
            std::memset (histR, 0, sizeof (histR));
            cores[active].configure (settings.type, settings.quality);
            crossfading = false;
            xPos = 0.0f;
            mixCur = settings.mix;
            eCur = 0.0f;
            idle = false;
        }

        // Cambio de tipo o calidad: se prepara el otro nucleo y se hace crossfade
        if (! crossfading && (cores[active].getType() != settings.type || cores[active].getQuality() != settings.quality))
        {
            cores[1 - active].configure (settings.type, settings.quality);
            crossfading = true;
            xPos = 0.0f;
        }

        int pos = 0;
        while (pos < numSamples)
        {
            const int n = std::min (kChunk, numSamples - pos);
            processChunk (left + pos, right + pos, n, wantActive);
            pos += n;
        }

        if (! wantActive && eCur <= 0.0f && ! crossfading)
            idle = true;
    }

private:
    static constexpr int kHistSize = 128;       // potencia de 2 > latencia maxima
    static constexpr int kHistMask = kHistSize - 1;

    void processChunk (float* L, float* R, int n, bool wantActive) noexcept
    {
        float dryL[kChunk] {}, dryR[kChunk] {};
        float aL[kChunk] {}, aR[kChunk] {}, bL[kChunk] {}, bR[kChunk] {};

        for (int i = 0; i < n; ++i)
        {
            dryL[i] = L[i];
            dryR[i] = R[i];
            histL[(wp + i) & kHistMask] = dryL[i];
            histR[(wp + i) & kHistMask] = dryR[i];
        }

        Core& coreA = cores[active];
        Core& coreB = cores[1 - active];
        coreA.process (dryL, dryR, aL, aR, n);
        if (crossfading)
            coreB.process (dryL, dryR, bL, bR, n);

        // NaN/Inf: se vacia el nucleo y se sustituye por silencio humedo
        guard (coreA, aL, aR, n);
        if (crossfading)
            guard (coreB, bL, bR, n);

        const float mix0 = mixCur;
        mixCur += (settings.mix - mixCur) * mixA;
        const float mix1 = mixCur;

        const float e0 = eCur;
        const float eTarget = wantActive ? 1.0f : 0.0f;
        const float de = enableStep * (float) n;
        const float e1 = eTarget > e0 ? std::min (eTarget, e0 + de) : std::max (eTarget, e0 - de);
        eCur = e1;

        const float x0 = xPos;
        const float x1 = crossfading ? std::min (1.0f, xPos + xfadeStep * (float) n) : 0.0f;

        const int dA = coreA.getLatency();
        const int dB = coreB.getLatency();
        const float inv = 1.0f / (float) n;

        for (int i = 0; i < n; ++i)
        {
            const float t = (float) (i + 1) * inv;
            const float mix = mix0 + (mix1 - mix0) * t;
            const float e = e0 + (e1 - e0) * t;

            const int w = wp + i;
            float yL = histL[(w - dA) & kHistMask] * (1.0f - mix) + aL[i] * mix;
            float yR = histR[(w - dA) & kHistMask] * (1.0f - mix) + aR[i] * mix;

            if (crossfading)
            {
                const float x = x0 + (x1 - x0) * t;
                const float yBL = histL[(w - dB) & kHistMask] * (1.0f - mix) + bL[i] * mix;
                const float yBR = histR[(w - dB) & kHistMask] * (1.0f - mix) + bR[i] * mix;
                yL = yL * (1.0f - x) + yBL * x;
                yR = yR * (1.0f - x) + yBR * x;
            }

            L[i] = dryL[i] * (1.0f - e) + yL * e;
            R[i] = dryR[i] * (1.0f - e) + yR * e;
        }

        wp = (wp + n) & kHistMask;

        if (crossfading)
        {
            xPos = x1;
            if (xPos >= 1.0f)
            {
                active = 1 - active;
                crossfading = false;
                xPos = 0.0f;
            }
        }
    }

    static void guard (Core& core, float* l, float* r, int n) noexcept
    {
        float acc = 0.0f;
        for (int i = 0; i < n; ++i)
            acc += l[i] + r[i];

        if (! std::isfinite (acc))
        {
            core.reset();
            for (int i = 0; i < n; ++i)
                l[i] = r[i] = 0.0f;
        }
    }

    double sr = 44100.0;
    Settings settings;
    std::array<Core, 2> cores;
    int active = 0;
    bool crossfading = false, idle = true;
    float xPos = 0.0f, eCur = 0.0f, mixCur = 1.0f;
    float enableStep = 0.001f, xfadeStep = 0.001f, mixA = 0.05f;

    float histL[kHistSize] {};
    float histR[kHistSize] {};
    int wp = 0;
};

}   // namespace distortion
