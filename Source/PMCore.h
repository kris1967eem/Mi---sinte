#pragma once

// Motor de modelado fisico (C++ puro, sin JUCE).
//  - Cuerda: guia de ondas con dos lineas de retardo (puente / cejilla)
//  - Tubo:   guia de ondas de una linea con reflexion invertida (cilindrico cerrado)
//  - Barra, membrana, placa y campana: sintesis modal (banco de resonadores)
// Excitadores: pulsar, golpear, arco (friccion no lineal) y soplo (lengueta / ruido).
// No reserva memoria en el hilo de audio: todo se reserva en prepare().

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <vector>

namespace pm
{
inline constexpr int kMaxUnison = 8;
inline constexpr int kNumModes  = 16;
inline constexpr int kDispStages = 4;
inline constexpr double kPi = 3.14159265358979323846;

enum Model   { ModelString = 0, ModelTube, ModelBar, ModelMembrane, ModelPlate, ModelBell,
               ModelMarimba, ModelVibraphone, ModelXylophone, ModelGlockenspiel, kNumModels };

// Mazas: laminas afinadas con tubo resonador (el glockenspiel apenas lo usa)
inline bool isMallet (int model) noexcept { return model >= ModelMarimba && model < kNumModels; }
enum Exciter { ExcPluck = 0, ExcStrike, ExcBow, ExcBlow, kNumExciters };

struct Params
{
    int   model     = ModelString;
    int   exciter   = ExcPluck;
    float position  = 0.25f;   // 0..1  punto de excitacion
    float hardness  = 0.6f;    // 0..1  dureza / brillo del excitador
    float force     = 0.5f;    // 0..1  presion del arco / soplo / fuerza del golpe
    float noise     = 0.2f;    // 0..1  ruido en la excitacion
    float decay     = 3.0f;    // segundos (T60)
    float damping   = 0.3f;    // 0..1  perdida de agudos
    float stiffness = 0.1f;    // 0..1  rigidez / inarmonicidad
    float body      = 0.0f;    // 0..1  en las mazas: nivel del tubo resonador
};

// Datos de cada lamina afinada: frecuencia, amplitud y duracion relativas
struct MalletSpec
{
    int count;
    float ratio[6], amp[6], decay[6];
    float sustain;   // multiplicador de la duracion general
};

inline const MalletSpec& malletSpec (int model) noexcept
{
    static const MalletSpec specs[4] =
    {
        // Marimba: lamina vaciada, parciales 1 : 4 : 10, madera (agudos muy cortos)
        { 5, { 1.0f, 3.99f, 9.9f, 16.9f, 24.2f, 0.0f },  { 1.0f, 0.55f, 0.30f, 0.12f, 0.06f, 0.0f },
             { 1.0f, 0.22f, 0.08f, 0.05f, 0.03f, 0.0f }, 0.8f },
        // Vibrafono: aluminio, 1 : 4 : 10, resonancia larga
        { 5, { 1.0f, 3.99f, 10.0f, 17.9f, 27.0f, 0.0f }, { 1.0f, 0.45f, 0.20f, 0.08f, 0.04f, 0.0f },
             { 1.0f, 0.35f, 0.14f, 0.08f, 0.05f, 0.0f }, 2.2f },
        // Xilofono: 1 : 3 (duodecima), seco y brillante
        { 5, { 1.0f, 3.0f, 6.1f, 10.2f, 15.1f, 0.0f },   { 1.0f, 0.75f, 0.40f, 0.20f, 0.10f, 0.0f },
             { 1.0f, 0.40f, 0.16f, 0.09f, 0.06f, 0.0f }, 0.3f },
        // Glockenspiel: barra de acero libre
        { 5, { 1.0f, 2.756f, 5.404f, 8.933f, 13.344f, 0.0f }, { 1.0f, 0.60f, 0.40f, 0.22f, 0.10f, 0.0f },
             { 1.0f, 0.50f, 0.28f, 0.16f, 0.10f, 0.0f }, 1.6f }
    };
    const int i = model - ModelMarimba;
    return specs[i < 0 ? 0 : (i > 3 ? 3 : i)];
}

inline int modeCount (int model) noexcept { return isMallet (model) ? malletSpec (model).count : kNumModes; }

// Relaciones de frecuencia de los modos (respecto a la nota tocada)
inline const float* modeRatios (int model) noexcept
{
    static const float bar[kNumModes] =        // barra libre
        { 1.0f, 2.756f, 5.404f, 8.933f, 13.344f, 18.638f, 24.814f, 31.87f,
          39.81f, 48.63f, 58.34f, 68.94f, 80.42f, 92.78f, 106.0f, 120.2f };
    static const float membrane[kNumModes] =   // membrana circular ideal
        { 1.0f, 1.594f, 2.136f, 2.296f, 2.653f, 2.918f, 3.156f, 3.501f,
          3.600f, 3.652f, 4.060f, 4.154f, 4.230f, 4.601f, 4.610f, 4.832f };
    static const float plate[kNumModes] =      // placa rectangular
        { 1.0f, 1.6f, 2.4f, 2.8f, 3.6f, 4.0f, 4.8f, 5.0f,
          5.8f, 6.8f, 7.0f, 7.6f, 8.8f, 9.4f, 10.0f, 11.2f };
    static const float bell[kNumModes] =       // campana (hum, prima, tercera, quinta, nominal...)
        { 0.5f, 1.0f, 1.183f, 1.506f, 2.0f, 2.514f, 2.662f, 3.011f,
          4.166f, 5.433f, 6.796f, 8.215f, 9.68f, 11.18f, 12.70f, 14.25f };

    if (isMallet (model))
        return malletSpec (model).ratio;

    switch (model)
    {
        case ModelBar:      return bar;
        case ModelMembrane: return membrane;
        case ModelPlate:    return plate;
        default:            return bell;
    }
}

// Frecuencia relativa de un modo con la rigidez aplicada
inline float stretchedRatio (float ratio, float stiffness) noexcept
{
    const float b = 0.004f * stiffness * stiffness;
    return ratio * std::sqrt ((1.0f + b * ratio * ratio) / (1.0f + b));
}

// Cuanto excita cada modo segun el punto de golpeo
inline float modeWeight (int mode, float position) noexcept
{
    const float beta = 0.03f + 0.47f * position;
    const float comb = std::abs (std::sin ((float) kPi * (float) (mode + 1) * beta));
    return (0.12f + 0.88f * comb) / (1.0f + 0.12f * (float) mode);
}

class DelayLine
{
public:
    void prepare (int minSize)
    {
        int n = 64;
        while (n < minSize) n <<= 1;
        data.assign ((size_t) n, 0.0f);
        mask = n - 1;
        clear();
    }

    // Limpieza O(1): lo escrito antes de clear() se lee como cero
    void clear() noexcept { writePos = 0; written = 0; }

    void write (float x) noexcept
    {
        data[(size_t) writePos] = x;
        writePos = (writePos + 1) & mask;
        if (written <= mask) ++written;
    }

    // Retardo fraccionario con interpolacion de Lagrange de 3er orden (delay >= 2)
    float read (float delay) const noexcept
    {
        const int di = (int) delay;
        const float f = delay - (float) di;
        const float ym1 = at (di - 1), y0 = at (di), y1 = at (di + 1), y2 = at (di + 2);
        return ym1 * (-f * (f - 1.0f) * (f - 2.0f) / 6.0f)
             + y0  * ((f + 1.0f) * (f - 1.0f) * (f - 2.0f) / 2.0f)
             + y1  * (-(f + 1.0f) * f * (f - 2.0f) / 2.0f)
             + y2  * ((f + 1.0f) * f * (f - 1.0f) / 6.0f);
    }

    int capacity() const noexcept { return mask + 1; }

private:
    float at (int d) const noexcept
    {
        return (d > written || d < 1) ? 0.0f : data[(size_t) ((writePos - d) & mask)];
    }

    std::vector<float> data;
    int mask = 0, writePos = 0, written = 0;
};

class Resonator
{
public:
    void prepare (double sr)
    {
        sampleRate = sr > 0.0 ? sr : 44100.0;
        const int len = (int) (sampleRate / 8.0) + 8;
        bridge.prepare (len);
        neck.prepare (len);
        reset();
    }

    void reset() noexcept
    {
        bridge.clear();
        neck.clear();
        lpState = dcX = dcY = excLp = 0.0f;
        for (int i = 0; i < kDispStages; ++i) apX[i] = apY[i] = 0.0f;
        for (int i = 0; i < kNumModes; ++i) re[i] = im[i] = 0.0f;
        tubeRe = tubeIm = 0.0f;
        env = 0.0f;
        gate = 1.0f;
        age = 0;
        held = false;
        first = true;
    }

    void start (float vel, uint32_t seed) noexcept
    {
        reset();
        velocity = std::clamp (vel, 0.0f, 1.0f);
        rng = seed * 2654435761u + 1u;
        held = true;
    }

    // Al soltar la tecla se retira el arco / soplo y el resonador sigue vibrando solo
    void release() noexcept { held = false; }

    // Se llama cada pocos milisegundos (ritmo de control)
    void updateControl (const Params& p, double freqHz, int numSamples) noexcept
    {
        const float sr = (float) sampleRate;
        const float f0 = std::clamp ((float) freqHz, 8.0f, 0.2f * sr);
        const int newModel = std::clamp (p.model, 0, (int) kNumModels - 1);

        if (newModel != model)
        {
            model = newModel;
            const bool h = held;
            reset();
            held = h;
        }

        exciter  = std::clamp (p.exciter, 0, (int) kNumExciters - 1);
        position = std::clamp (p.position, 0.0f, 1.0f);
        force    = std::clamp (p.force, 0.0f, 1.0f);
        noiseAmt = std::clamp (p.noise, 0.0f, 1.0f);
        hard     = std::clamp (p.hardness + 0.35f * (velocity - 0.6f), 0.0f, 1.0f);

        period = sr / f0;
        excLpCoef = 1.0f - std::exp (-2.0f * (float) kPi * 300.0f * std::pow (60.0f, hard) / sr);

        const float t60 = std::clamp (p.decay, 0.05f, 30.0f);
        const float damping = std::clamp (p.damping, 0.0f, 1.0f);

        if (model == ModelString || model == ModelTube)
            updateWaveguide (f0, t60, damping, std::clamp (p.stiffness, 0.0f, 1.0f), numSamples);
        else
            updateModal (f0, t60, damping, std::clamp (p.stiffness, 0.0f, 1.0f), std::clamp (p.body, 0.0f, 1.0f));

        first = false;
    }

    float process() noexcept
    {
        // Envolvente del arco / soplo (ataque 25 ms, retirada 60 ms)
        const float envTarget = held ? 1.0f : 0.0f;
        env  += (envTarget - env) * (float) ((held ? 40.0 : 16.0) / sampleRate);
        gate += (envTarget - gate) * (float) (60.0 / sampleRate);

        float y;
        if (model == ModelString)    y = processString();
        else if (model == ModelTube) y = processTube();
        else                         y = processModal();

        ++age;

        // Bloqueo de continua en la salida
        const float out = y - dcX + dcR * dcY;
        dcX = y;
        dcY = std::abs (out) < 1.0e-15f ? 0.0f : out;

        if (! (std::abs (dcY) < 50.0f))      // proteccion ante inestabilidad / NaN
        {
            reset();
            return 0.0f;
        }

        const float v = dcY * outGain;
        return std::abs (v) < 1.0f ? v : std::copysign (1.0f + std::tanh (std::abs (v) - 1.0f) * 0.5f, v);
    }

private:
    float white() noexcept
    {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return (float) (int32_t) rng * (1.0f / 2147483648.0f);
    }

    static float friction (float dv, float slope) noexcept
    {
        const float x = std::abs (dv * slope) + 0.75f;
        const float x2 = x * x;
        return std::clamp (1.0f / (x2 * x2), 0.01f, 0.98f);
    }

    // Impulso de excitacion para pulsar / golpear
    float burst() noexcept
    {
        const float t = (float) age;
        float x = 0.0f;

        if (exciter == ExcPluck)
        {
            const float len = std::max (4.0f, period);
            if (t >= len) return 0.0f;
            const float width = std::max (3.0f, len * (0.6f - 0.55f * hard));
            const float pulse = t < width ? std::sin (2.0f * (float) kPi * t / width) : 0.0f;
            excLp += excLpCoef * (white() - excLp);
            x = pulse * (1.0f - noiseAmt) + excLp * noiseAmt * 1.4f;
        }
        else
        {
            const float len = std::max (3.0f, (float) sampleRate * 0.006f * std::pow (0.03f, hard));
            if (t >= len) return 0.0f;
            const float w = 0.5f - 0.5f * std::cos (2.0f * (float) kPi * (t + 0.5f) / len);
            excLp += excLpCoef * (white() - excLp);
            x = w * ((1.0f - noiseAmt) + excLp * noiseAmt * 2.5f);
        }

        return x * (0.4f + 0.6f * force);
    }

    // -------------------------------------------------------------- guia de ondas
    void updateWaveguide (float f0, float t60, float damping, float stiffness, int numSamples) noexcept
    {
        const float sr = (float) sampleRate;
        const float w = 2.0f * (float) kPi * f0 / sr;

        const float fc = std::min (18000.0f * std::pow (0.035f, damping), 0.45f * sr);
        lpCoef = std::exp (-2.0f * (float) kPi * fc / sr);

        const float lpMag = (1.0f - lpCoef) / std::sqrt (1.0f - 2.0f * lpCoef * std::cos (w) + lpCoef * lpCoef);
        const float lpDelay = std::atan2 (lpCoef * std::sin (w), 1.0f - lpCoef * std::cos (w)) / w;

        const bool tube = (model == ModelTube);
        const float tripsPerSecond = tube ? 2.0f * f0 : f0;
        const float g = std::pow (10.0f, -3.0f / (t60 * tripsPerSecond));
        loopGain = std::min (0.99999f, g / std::max (0.05f, lpMag));
        dcR = 1.0f - 2.0f * (float) kPi * std::min (20.0f, f0 * 0.4f) / sr;

        const float total = tube ? period * 0.5f : period;
        beta = 0.03f + 0.47f * position;

        // Dispersion: cascada de pasa-todo; se reduce si el periodo es demasiado corto
        float a = -0.7f * stiffness;
        float apDelay = 0.0f;
        for (int tries = 0; tries < 24; ++tries)
        {
            const std::complex<float> z1 = std::polar (1.0f, -w);
            const std::complex<float> h = (a + z1) / (1.0f + a * z1);
            apDelay = -(float) kDispStages * std::arg (h) / w;
            if (apDelay <= total * 0.3f) break;
            a *= 0.8f;
        }
        apCoef = a;

        const float line = total - lpDelay - apDelay;
        float db, dn;
        if (tube)
        {
            db = std::max (2.0f, line);
            dn = 2.0f;
        }
        else
        {
            db = std::max (2.0f, line * beta);
            dn = std::max (2.0f, line - db);
        }

        const float limit = (float) (bridge.capacity() - 4);
        db = std::min (db, limit);
        dn = std::min (dn, limit);

        if (first) { dBridge = db; dNeck = dn; }
        stepBridge = (db - dBridge) / (float) std::max (1, numSamples);
        stepNeck   = (dn - dNeck)   / (float) std::max (1, numSamples);
        rampLeft = std::max (1, numSamples);

        blowScale = std::sqrt (std::max (1.0e-4f, 1.0f - loopGain * loopGain));

        if (tube) outGain = exciter == ExcBlow ? 0.9f : (exciter == ExcBow ? 1.4f : 1.0f);
        else      outGain = exciter == ExcBow ? 2.2f : (exciter == ExcBlow ? 1.0f : 0.9f);
    }

    void rampDelays() noexcept
    {
        if (rampLeft > 0)
        {
            dBridge += stepBridge;
            dNeck += stepNeck;
            --rampLeft;
        }
    }

    float loopLowpass (float x) noexcept
    {
        lpState = (1.0f - lpCoef) * x + lpCoef * lpState;
        if (std::abs (lpState) < 1.0e-15f) lpState = 0.0f;
        return lpState;
    }

    float dispersion (float x) noexcept
    {
        for (int i = 0; i < kDispStages; ++i)
        {
            float y = apCoef * x + apX[i] - apCoef * apY[i];
            if (std::abs (y) < 1.0e-15f) y = 0.0f;
            apX[i] = x;
            apY[i] = y;
            x = y;
        }
        return x;
    }

    float processString() noexcept
    {
        rampDelays();
        const float bridgeOut = bridge.read (dBridge);
        const float neckOut = neck.read (dNeck);

        const float fromBridge = -loopGain * loopLowpass (bridgeOut);
        const float fromNut = -dispersion (neckOut);

        float inj = 0.0f;
        switch (exciter)
        {
            case ExcBow:
            {
                const float bowVel = env * (0.04f + 0.2f * force) * (1.0f + noiseAmt * 0.25f * white());
                const float dv = bowVel - (fromBridge + fromNut);
                inj = gate * dv * friction (dv, 5.0f - 4.0f * force);
                break;
            }
            case ExcBlow:
            {
                excLp += excLpCoef * (white() - excLp);
                inj = env * excLp * blowScale * (0.3f + force) * (0.5f + noiseAmt)
                      * std::clamp ((float) sampleRate / (period * 220.0f), 1.0f, 6.0f);   // compensa los agudos
                break;
            }
            default:
                inj = burst();
                break;
        }

        neck.write (fromBridge + inj);
        bridge.write (fromNut + inj);
        return bridgeOut;
    }

    float processTube() noexcept
    {
        rampDelays();
        const float boreOut = bridge.read (dBridge);
        const float refl = -loopGain * loopLowpass (dispersion (boreOut));

        float in = refl;
        switch (exciter)
        {
            case ExcBlow:   // lengueta tipo clarinete
            {
                const float breath = env * (0.55f + 0.3f * force) * (1.0f + noiseAmt * 0.3f * white());
                const float diff = refl * 0.95f - breath;
                const float reed = std::clamp (0.7f - (0.28f + 0.2f * hard) * diff, -1.0f, 1.0f);
                in = gate * (breath + diff * reed) + (1.0f - gate) * refl;
                break;
            }
            case ExcBow:
            {
                const float bowVel = env * (0.08f + 0.3f * force) * (1.0f + noiseAmt * 0.25f * white());
                const float dv = bowVel - refl;
                in = refl + gate * dv * friction (dv, 5.0f - 4.0f * force);
                break;
            }
            default:
                in = refl + burst();
                break;
        }

        bridge.write (in);

        // La posicion mezcla un segundo punto de captacion dentro del tubo
        return boreOut - 0.5f * position * bridge.read (std::max (2.0f, dBridge * beta * 2.0f));
    }

    // -------------------------------------------------------------- modal
    void updateModal (float f0, float t60, float damping, float stiffness, float body) noexcept
    {
        const float sr = (float) sampleRate;
        const float* ratios = modeRatios (model);
        activeModes = 0;
        float slowest = 0.999f;
        const bool mallets = isMallet (model);
        const int count = modeCount (model);

        // En las mazas las notas graves duran mas que las agudas
        if (mallets)
            t60 *= malletSpec (model).sustain * std::clamp (std::sqrt (262.0f / f0), 0.35f, 2.0f);

        for (int m = 0; m < count; ++m)
        {
            const float ratio = stretchedRatio (ratios[m], stiffness);
            const float f = f0 * ratio;
            if (f >= 0.45f * sr) break;

            const float loss = (mallets ? 0.25f : 1.5f) * damping * std::max (0.0f, ratio - 1.0f);
            const float t = t60 * (mallets ? malletSpec (model).decay[m] : 1.0f) / (1.0f + loss);
            const float r = std::pow (10.0f, -3.0f / (std::max (0.02f, t) * sr));
            const float w = 2.0f * (float) kPi * f / sr;
            cs[m] = r * std::cos (w);
            sn[m] = r * std::sin (w);
            radius[m] = r;
            weight[m] = modeWeight (m, position) * (mallets ? malletSpec (model).amp[m] : 1.0f);
            if (m == 0 || r > slowest) slowest = r;
            ++activeModes;
        }

        // Los modos que quedan por encima de Nyquist se silencian
        for (int m = activeModes; m < kNumModes; ++m) re[m] = im[m] = 0.0f;

        // Tubo resonador: afinado a la fundamental, aparece de forma progresiva
        tubeAmt = mallets && model != ModelGlockenspiel ? body : 0.0f;
        if (tubeAmt > 0.0f)
        {
            const float r = std::pow (10.0f, -3.0f / (0.35f * std::clamp (std::sqrt (262.0f / f0), 0.5f, 2.0f) * sr));
            const float w = 2.0f * (float) kPi * f0 * stretchedRatio (1.0f, stiffness) / sr;
            tubeCs = r * std::cos (w);
            tubeSn = r * std::sin (w);
            tubeIn = 1.0f - r;
        }

        dcR = 1.0f - 2.0f * (float) kPi * std::min (20.0f, f0 * 0.4f) / sr;
        bowGain = std::clamp (400.0f * (1.0f - slowest), 0.008f, 0.25f);
        blowScale = std::sqrt (std::max (1.0e-6f, 1.0f - slowest * slowest));
        mallet = std::max (3.0f, sr * 0.006f * std::pow (0.03f, hard));
        outGain = exciter == ExcBow ? 0.9f : (exciter == ExcBlow ? 0.55f : 0.6f);
        if (model == ModelBar && exciter == ExcBow) outGain = 2.0f;
        if (mallets)
            outGain = exciter == ExcBow ? 1.0f : (exciter == ExcBlow ? 2.2f : 2.6f);
    }

    float processModal() noexcept
    {
        float x = 0.0f;

        switch (exciter)
        {
            case ExcBow:
            {
                float v = 0.0f;
                for (int m = 0; m < activeModes; ++m) v += re[m] * weight[m];
                const float bowVel = env * (0.1f + 0.4f * force) * (1.0f + noiseAmt * 0.3f * white());
                const float dv = bowVel - v;
                x = gate * dv * friction (dv, 5.0f - 4.0f * force) * bowGain;
                break;
            }
            case ExcBlow:
            {
                excLp += excLpCoef * (white() - excLp);
                x = env * excLp * blowScale * (0.3f + force) * (0.5f + noiseAmt);
                break;
            }
            case ExcStrike:
                x = burst() * 2.0f / mallet;           // area del impulso constante
                break;
            default:
                x = burst() * 11.0f / std::max (4.0f, period);
                break;
        }

        float sum = 0.0f;
        for (int m = 0; m < activeModes; ++m)
        {
            const float nr = cs[m] * re[m] - sn[m] * im[m] + x * weight[m];
            const float ni = sn[m] * re[m] + cs[m] * im[m];
            re[m] = std::abs (nr) < 1.0e-15f ? 0.0f : nr;
            im[m] = std::abs (ni) < 1.0e-15f ? 0.0f : ni;
            sum += im[m] * weight[m];
        }

        if (tubeAmt > 0.0f)
        {
            const float nr = tubeCs * tubeRe - tubeSn * tubeIm + sum * tubeIn;
            const float ni = tubeSn * tubeRe + tubeCs * tubeIm;
            tubeRe = std::abs (nr) < 1.0e-15f ? 0.0f : nr;
            tubeIm = std::abs (ni) < 1.0e-15f ? 0.0f : ni;
            sum += tubeRe * tubeAmt * 1.2f;
        }
        return sum;
    }

    double sampleRate = 44100.0;
    DelayLine bridge, neck;
    int model = ModelString, exciter = ExcPluck, activeModes = 0, age = 0, rampLeft = 0;
    uint32_t rng = 1u;
    bool held = false, first = true;

    float velocity = 0.8f, position = 0.25f, hard = 0.5f, force = 0.5f, noiseAmt = 0.2f;
    float period = 100.0f, excLp = 0.0f, excLpCoef = 0.5f;
    float env = 0.0f, gate = 1.0f;
    float lpCoef = 0.1f, lpState = 0.0f, loopGain = 0.99f, blowScale = 0.1f, beta = 0.2f;
    float apCoef = 0.0f, apX[kDispStages] {}, apY[kDispStages] {};
    float dBridge = 10.0f, dNeck = 40.0f, stepBridge = 0.0f, stepNeck = 0.0f;
    float dcX = 0.0f, dcY = 0.0f, dcR = 0.995f, outGain = 1.0f, bowGain = 0.01f, mallet = 50.0f;
    float tubeAmt = 0.0f, tubeRe = 0.0f, tubeIm = 0.0f, tubeCs = 0.0f, tubeSn = 0.0f, tubeIn = 0.0f;
    float re[kNumModes] {}, im[kNumModes] {}, cs[kNumModes] {}, sn[kNumModes] {};
    float radius[kNumModes] {}, weight[kNumModes] {};
};

// Resonancia de caja: tres formantes fijos en paralelo (estereo)
class Body
{
public:
    void prepare (double sr) noexcept
    {
        const float freqs[3] = { 105.0f, 235.0f, 520.0f };
        const float qs[3] = { 7.0f, 9.0f, 6.0f };
        for (int i = 0; i < 3; ++i)
        {
            const float w = 2.0f * (float) kPi * freqs[i] / (float) (sr > 0.0 ? sr : 44100.0);
            const float alpha = std::sin (w) / (2.0f * qs[i]);
            b0[i] = alpha / (1.0f + alpha);
            a1[i] = -2.0f * std::cos (w) / (1.0f + alpha);
            a2[i] = (1.0f - alpha) / (1.0f + alpha);
        }
        reset();
    }

    void reset() noexcept
    {
        for (auto& ch : z1) for (auto& v : ch) v = 0.0f;
        for (auto& ch : z2) for (auto& v : ch) v = 0.0f;
    }

    void process (double& left, double& right, float amount) noexcept
    {
        if (amount <= 0.0001f) return;
        left  = run (0, (float) left, amount);
        right = run (1, (float) right, amount);
    }

private:
    float run (int ch, float x, float amount) noexcept
    {
        float sum = 0.0f;
        for (int i = 0; i < 3; ++i)
        {
            const float y = b0[i] * x + z1[ch][i];
            z1[ch][i] = -a1[i] * y + z2[ch][i];
            z2[ch][i] = -b0[i] * x - a2[i] * y;
            if (std::abs (z1[ch][i]) < 1.0e-15f) z1[ch][i] = 0.0f;
            if (std::abs (z2[ch][i]) < 1.0e-15f) z2[ch][i] = 0.0f;
            sum += y;
        }
        return x * (1.0f - 0.35f * amount) + sum * amount * 1.6f;
    }

    float b0[3] {}, a1[3] {}, a2[3] {}, z1[2][3] {}, z2[2][3] {};
};
} // namespace pm
