#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "ReverbDsp.h"

// ============================================================================
//  GrainCloud
//  Nube de granos para el algoritmo Clouds (reverb granular). Solo cabecera, sin JUCE, sin asignar memoria
//  al procesar (todo se reserva en prepare()).
//
//  Funcionamiento (el esquema clasico de Mutable Instruments Clouds / Audiority GrainSpace / Unfiltered SILO):
//    1. La entrada se graba sin parar en un buffer circular estereo (~5 s).
//    2. Un planificador lanza granos: trozos cortos del buffer con ventana Hann, que se leen a otra velocidad
//       (= otro tono) y desde otro punto del pasado (POSITION).
//    3. DISTANCE fija la separacion entre inicios de grano: con granos muy solapados es una nube densa y continua;
//       con granos muy separados se oyen como particulas sueltas.
//    4. STRETCH mueve despacio el punto de lectura por el audio grabado (0 = tiempo real, 1 = lectura parada).
//    5. FREEZE deja de grabar: los granos siguen sacando sonido del buffer congelado, de forma indefinida.
//    6. Los granos se suman, pasan por una saturacion y un filtro multimodo, y el resultado alimenta la cola
//       de reverb (FDN) y la salida directa.
//
//  Contra el efecto "filtro de peine": si todos los granos fueran copias identicas a intervalos regulares, la nube
//  sonaria a peine. Por eso SIEMPRE hay un poco de azar en el instante de inicio, la posicion, el tono (centesimas)
//  y el panorama de cada grano; SCATTER lo sube.
// ============================================================================
namespace Granular
{
    inline float fastTanh (float x) noexcept
    {
        x = std::clamp (x, -3.0f, 3.0f);
        const float x2 = x * x;
        return x * (27.0f + x2) / (27.0f + 9.0f * x2);
    }

    struct Params
    {
        float sizeMs   = 100.0f;    // 10 .. 1000
        float distance = 0.35f;     // 0 .. 1
        float pitchSt  = 12.0f;     // -24 .. 24
        float position = 0.45f;     // 0 .. 1
        float stretch  = 0.0f;      // 0 .. 1
        float scatter  = 0.4f;      // 0 .. 1
        bool  freeze   = false;

        int   filterType = 0;       // 0 LP12, 1 LP24, 2 HP, 3 BP, 4 Notch, 5 Comb
        float cutoffHz   = 14000.0f;
        float reso       = 0.15f;   // 0 .. 1
        float sat        = 0.0f;    // 0 .. 1
    };

    // ---- Filtro multimodo (TPT / ZDF) -------------------------------------------------------------------------
    struct SvfMulti
    {
        float s1 = 0.0f, s2 = 0.0f, g = 0.1f, r2 = 1.4f, h = 1.0f;

        void set (float fc, float q, double sampleRate) noexcept
        {
            fc = std::clamp (fc, 20.0f, (float) (0.45 * sampleRate));
            g = std::tan (ReverbDsp::kPi * fc / (float) sampleRate);
            r2 = 1.0f / std::max (q, 0.3f);
            h = 1.0f / (1.0f + r2 * g + g * g);
        }

        inline void process (float x, float& lp, float& bp, float& hp) noexcept
        {
            hp = h * (x - s1 * (g + r2) - s2);
            bp = g * hp + s1;
            s1 = g * hp + bp;
            lp = g * bp + s2;
            s2 = g * bp + lp;
        }

        void reset() noexcept { s1 = s2 = 0.0f; }
    };

    // Filtro estereo con saturacion previa. Tipos: LP12, LP24, HP12, BP, Notch y Comb (resonador de peine).
    class GrainFilter
    {
    public:
        void prepare (double newSampleRate)
        {
            sampleRate = newSampleRate;
            for (auto& d : combLine)
                d.prepare ((int) std::ceil (sampleRate * 0.03));
            reset();
        }

        void reset() noexcept
        {
            for (int c = 0; c < 2; ++c)
            {
                stageA[c].reset();
                stageB[c].reset();
                combLine[c].reset();
                combLp[c] = 0.0f;
            }
        }

        // Una vez por bloque
        void set (int newType, float cutoffHz, float reso01, float sat01) noexcept
        {
            type = std::clamp (newType, 0, 5);
            const float fc = std::clamp (cutoffHz, 20.0f, (float) (0.45 * sampleRate));
            reso01 = std::clamp (reso01, 0.0f, 1.0f);
            const float q = 0.7071f * std::pow (14.0f, reso01);          // 0.71 .. 9.9

            for (int c = 0; c < 2; ++c)
            {
                if (type == 1)
                {
                    stageA[c].set (fc, 0.7071f, sampleRate);              // LP24: dos etapas, la segunda resuena
                    stageB[c].set (fc, q, sampleRate);
                }
                else
                {
                    stageA[c].set (fc, q, sampleRate);
                }
            }

            bpNorm = 1.0f / std::max (q, 0.3f);                           // BP con pico unitario

            const float comb = std::clamp ((float) sampleRate / std::max (fc, 40.0f), 2.5f, (float) (0.028 * sampleRate));
            combDelay = comb;
            combFb = reso01 * 0.93f;
            combGain = std::sqrt (1.0f - combFb * combFb);                // mantiene la potencia del ruido blanco

            sat01 = std::clamp (sat01, 0.0f, 1.0f);
            satOn = sat01 > 0.001f;
            drive = 1.0f + 15.0f * sat01 * sat01;
            satNorm = 0.3f / fastTanh (drive * 0.3f);                     // 0.3 de nivel entra y sale igual
        }

        inline void process (float& l, float& r) noexcept
        {
            float x[2] = { l, r };
            for (int c = 0; c < 2; ++c)
            {
                float v = x[c];
                if (satOn)
                    v = fastTanh (v * drive) * satNorm;

                float lp = 0.0f, bp = 0.0f, hp = 0.0f;
                switch (type)
                {
                    case 0:  stageA[c].process (v, lp, bp, hp);  v = lp;  break;
                    case 1:
                    {
                        stageA[c].process (v, lp, bp, hp);
                        float lp2 = 0.0f, bp2 = 0.0f, hp2 = 0.0f;
                        stageB[c].process (lp, lp2, bp2, hp2);
                        v = lp2;
                        break;
                    }
                    case 2:  stageA[c].process (v, lp, bp, hp);  v = hp;  break;
                    case 3:  stageA[c].process (v, lp, bp, hp);  v = bp * bpNorm;  break;
                    case 4:  stageA[c].process (v, lp, bp, hp);  v = hp + lp;  break;
                    default:
                    {
                        const float fed = combLine[c].readFrac (combDelay);
                        combLp[c] += 0.45f * (fed - combLp[c]);
                        const float y = v + combFb * combLp[c];
                        combLine[c].write (y);
                        v = y * combGain;
                        break;
                    }
                }

                x[c] = v;
            }

            l = x[0];
            r = x[1];
        }

    private:
        double sampleRate = 44100.0;
        int type = 0;
        SvfMulti stageA[2], stageB[2];
        ReverbDsp::Delay combLine[2];
        float combLp[2] = { 0.0f, 0.0f };
        float bpNorm = 1.0f, combDelay = 100.0f, combFb = 0.0f, combGain = 1.0f;
        bool satOn = false;
        float drive = 1.0f, satNorm = 1.0f;
    };

    // Buffer circular estereo ENTRELAZADO (L y R contiguos en memoria): una lectura cubica de Hermite calcula los
    // pesos una sola vez y los aplica a los dos canales; son 8 lecturas contiguas en vez de 8 dispersas.
    struct StereoRing
    {
        std::vector<float> data;
        std::uint32_t mask = 0, w = 0;

        void prepare (int maxSamples)
        {
            std::uint32_t n = 1;
            while (n < (std::uint32_t) maxSamples + 8u)
                n <<= 1;
            data.assign ((size_t) n * 2, 0.0f);
            mask = n - 1;
            w = 0;
        }

        void reset() noexcept
        {
            std::fill (data.begin(), data.end(), 0.0f);
            w = 0;
        }

        inline void write (float l, float r) noexcept
        {
            data[(size_t) w * 2] = l;
            data[(size_t) w * 2 + 1] = r;
            w = (w + 1u) & mask;
        }

        // Retardo fraccionario d >= 2. Mismos pesos que ReverbDsp::Delay::readFrac (Hermite de 4 puntos)
        inline void readFrac (float d, float& outL, float& outR) const noexcept
        {
            const int i = (int) d;
            const float f = d - (float) i;
            const float f2 = f * f, f3 = f2 * f;
            const float wm1 = -0.5f * f3 + f2 - 0.5f * f;
            const float w0  =  1.5f * f3 - 2.5f * f2 + 1.0f;
            const float w1  = -1.5f * f3 + 2.0f * f2 + 0.5f * f;
            const float w2  =  0.5f * f3 - 0.5f * f2;

            const std::uint32_t b = w - (std::uint32_t) i;               // posicion de x0
            const float* pm1 = &data[(size_t) ((b + 1u) & mask) * 2];
            const float* p0  = &data[(size_t) (b & mask) * 2];
            const float* p1  = &data[(size_t) ((b - 1u) & mask) * 2];
            const float* p2  = &data[(size_t) ((b - 2u) & mask) * 2];

            outL = wm1 * pm1[0] + w0 * p0[0] + w1 * p1[0] + w2 * p2[0];
            outR = wm1 * pm1[1] + w0 * p0[1] + w1 * p1[1] + w2 * p2[1];
        }
    };

    // ---- La nube ---------------------------------------------------------------------------------------------
    class GrainCloud
    {
    public:
        static constexpr int kMaxGrains = 40;
        static constexpr int kBlock = 32;                    // updateBlock() se llama cada 32 muestras
        static constexpr float kMaxPositionSeconds = 4.0f;   // POSITION al maximo = 4 s atras
        static constexpr float kMinPositionSeconds = 0.012f;
        static constexpr float kMaxOverlap = 12.0f;          // DISTANCE = 0: 12 granos superpuestos
        static constexpr float kMinOverlap = 0.4f;           // DISTANCE = 1: granos separados por huecos

        void prepare (double newSampleRate)
        {
            sampleRate = newSampleRate;
            buf.prepare ((int) std::ceil (sampleRate * 4.2));
            usable = (float) (buf.mask + 1u) - 16.0f;
            filter.prepare (sampleRate);
            blockCoef = 1.0f - std::exp (-(float) kBlock / (0.06f * (float) sampleRate));
            reset();
        }

        void reset() noexcept
        {
            buf.reset();
            numActive = 0;

            filter.reset();
            spawnCountdown = 0.0f;
            scan = 0.0f;
            frozen = false;
            snapPending = true;
        }

        bool isFrozen() const noexcept { return frozen; }

        // Cada 32 muestras: suaviza y deriva los valores de trabajo
        void updateBlock (const Params& p) noexcept
        {
            const float sr = (float) sampleRate;

            const float size = std::clamp (p.sizeMs, 10.0f, 1000.0f) * 0.001f * sr;
            const float dist = std::clamp (p.distance, 0.0f, 1.0f);
            overlapTarget = kMaxOverlap * std::pow (kMinOverlap / kMaxOverlap, dist);
            const float ratio = std::exp2 (std::clamp (p.pitchSt, -24.0f, 24.0f) / 12.0f);
            const float pos = std::clamp (p.position, 0.0f, 1.0f);
            const float base = kMinPositionSeconds * std::pow (kMaxPositionSeconds / kMinPositionSeconds, pos) * sr;
            const float k = std::clamp (p.stretch, 0.0f, 1.0f);
            scatter = std::clamp (p.scatter, 0.0f, 1.0f);

            if (p.freeze != frozen)
            {
                frozen = p.freeze;
                scan = 0.0f;
            }

            sizeSlew.target = size;
            ratioSlew.target = ratio;
            baseSlew.target = base;
            sigmaSlew.target = (1.0f - k) * (1.0f - k);
            overlapSlew.target = overlapTarget;
            cutoffSlew.target = std::log2 (std::clamp (p.cutoffHz, 40.0f, 20000.0f));

            if (snapPending)
            {
                sizeSlew.snap (size);
                ratioSlew.snap (ratio);
                baseSlew.snap (base);
                sigmaSlew.snap (sigmaSlew.target);
                overlapSlew.snap (overlapTarget);
                cutoffSlew.snap (cutoffSlew.target);
                snapPending = false;
            }

            sizeNow = sizeSlew.step (blockCoef);
            ratioNow = ratioSlew.step (blockCoef);
            baseNow = baseSlew.step (blockCoef);
            const float sigma = sigmaSlew.step (blockCoef);
            overlapNow = overlapSlew.step (blockCoef);
            spacingNow = std::max (1.0f, sizeNow / overlapNow);

            // Velocidad de cambio del retardo del centro de lectura (muestras por muestra):
            //   en directo el buffer avanza 1 y el punto de lectura avanza sigma  -> el retardo crece 1 - sigma
            //   congelado el buffer no avanza                                      -> el retardo decrece sigma
            scanRate = (frozen ? 0.0f : 1.0f) - sigma;

            // Normalizacion del nivel: potencia media constante sea cual sea el solapamiento
            grainAmp = kNorm / std::sqrt (std::max (overlapNow * 0.375f, 0.18f));

            filter.set (p.filterType, std::exp2 (cutoffSlew.step (blockCoef)), p.reso, p.sat);
        }

        inline void process (float inL, float inR, float& outL, float& outR) noexcept
        {
            if (! frozen)
                buf.write (inL, inR);

            // El punto de lectura recorre el audio grabado
            if (scanRate != 0.0f)
            {
                scan += scanRate;
                if (scanRate > 0.0f)
                {
                    if (baseNow + scan > kMaxPositionSeconds * (float) sampleRate)
                        scan = 0.0f;
                }
                else if (baseNow + scan < kMinPositionSeconds * (float) sampleRate)
                {
                    scan = 0.0f;
                }
            }

            // Planificador de granos
            spawnCountdown -= 1.0f;
            int guard = 0;
            while (spawnCountdown <= 0.0f && guard++ < 8)
            {
                spawnGrain();
                const float jitter = 0.2f + 0.6f * scatter;
                spawnCountdown += std::max (1.0f, spacingNow * (1.0f + jitter * rng.next()));
            }

            // Suma de granos (solo los activos). Ventana Hann = sin^2(pi phase), por rotacion: sin coste de seno
            const float hs = frozen ? 0.0f : 1.0f;
            float accL = 0.0f, accR = 0.0f;

            for (int n = 0; n < numActive;)
            {
                Grain& g = grains[(size_t) n];

                const float d = std::clamp (g.delay, 3.0f, usable);
                float xl, xr;
                buf.readFrac (d, xl, xr);

                const float w = g.sn * g.sn;
                accL += g.gL * w * xl;
                accR += g.gR * w * xr;

                const float sn = g.sn * g.cd + g.cs * g.sd;
                g.cs = g.cs * g.cd - g.sn * g.sd;
                g.sn = sn;
                g.delay += hs - g.ratio;

                if (--g.remaining <= 0)
                    grains[(size_t) n] = grains[(size_t) --numActive];     // el ultimo ocupa el hueco; no se avanza
                else
                    ++n;
            }

            filter.process (accL, accR);
            outL = DelayDsp::softLimit (accL);
            outR = DelayDsp::softLimit (accR);
        }

    private:
        // Ajuste fino del nivel (calibrado con ruido y senoides, ver banco de pruebas)
        static constexpr float kNorm = 1.1f;

        struct Grain
        {
            float sn = 0.0f, cs = 1.0f, sd = 0.0f, cd = 1.0f;     // seno/coseno de la fase de ventana y de su incremento
            float delay = 0.0f, ratio = 1.0f, gL = 0.0f, gR = 0.0f;
            int remaining = 0;
        };

        void spawnGrain() noexcept
        {
            // Sin hueco: se sustituye el grano mas antiguo de la lista (el de menos tiempo restante)
            int slot = numActive;
            if (numActive >= kMaxGrains)
            {
                slot = 0;
                for (int n = 1; n < numActive; ++n)
                    if (grains[(size_t) n].remaining < grains[(size_t) slot].remaining)
                        slot = n;
            }
            else
            {
                ++numActive;
            }

            Grain* g = &grains[(size_t) slot];

            // Micro-azar de tono (centesimas): evita el peine; SCATTER lo amplia
            const float cents = (4.0f + 36.0f * scatter) * rng.next();
            const float r = ratioNow * std::exp2 (cents / 1200.0f);

            const float hs = frozen ? 0.0f : 1.0f;
            const float delta = hs - r;                    // cambio de retardo por muestra
            const float a = std::abs (delta);

            float len = sizeNow;
            if (a > 1.0e-3f)
                len = std::min (len, 0.9f * (usable - 16.0f) / a);       // el grano tiene que caber en el buffer
            len = std::max (len, 32.0f);

            // Posicion: centro + azar. Nunca se cruza la cabeza de escritura ni se sale del buffer durante el grano
            const float jitter = len * (0.1f + 1.0f * scatter) * rng.next();
            const float lo = 4.0f + (delta < 0.0f ? -delta * len : 0.0f);
            const float hi = usable - 4.0f - (delta > 0.0f ? delta * len : 0.0f);
            const float d = std::clamp (baseNow + scan + jitter, lo, std::max (lo, hi));

            // Panorama aleatorio (potencia constante)
            const float pan = 0.85f * scatter * rng.next();
            const float theta = (pan + 1.0f) * 0.78539816f;
            const float amp = grainAmp * 1.41421356f;

            const float step = 3.14159265f / len;          // la ventana recorre medio ciclo de seno en 'len' muestras
            g->sn = 0.0f;
            g->cs = 1.0f;
            g->sd = std::sin (step);
            g->cd = std::cos (step);
            g->remaining = std::max (2, (int) len);
            g->delay = d;
            g->ratio = r;
            g->gL = amp * std::cos (theta);
            g->gR = amp * std::sin (theta);
        }

        double sampleRate = 44100.0;
        StereoRing buf;
        float usable = 200000.0f;

        std::array<Grain, kMaxGrains> grains;
        int numActive = 0;
        ReverbDsp::Rng rng { 0x7f4a7c15u };

        ReverbDsp::Slew sizeSlew, ratioSlew, baseSlew, sigmaSlew, overlapSlew, cutoffSlew;
        float blockCoef = 0.01f;
        float sizeNow = 4800.0f, ratioNow = 1.0f, baseNow = 8000.0f, overlapNow = 4.0f, overlapTarget = 4.0f;
        float spacingNow = 1000.0f, grainAmp = 0.5f, scatter = 0.4f;
        float spawnCountdown = 0.0f, scan = 0.0f, scanRate = 0.0f;
        bool frozen = false, snapPending = true;

        GrainFilter filter;
    };
}
