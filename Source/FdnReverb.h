#pragma once

#include "GrainCloud.h"
#include "IReverbAlgorithm.h"
#include "ReverbDsp.h"

// ============================================================================
//  FdnReverb
//  Motor de reverberacion por red de retardos realimentados (FDN): 4, 8 o 16 lineas mezcladas con una
//  matriz de Hadamard (ortogonal: no anade ni quita energia), con perdidas por linea (decaimiento exacto
//  segun RT60 y paso bajo por linea para el amortiguamiento de agudos), difusion de entrada con allpass
//  en serie, lineas moduladas con interpolacion cubica, y reflexiones tempranas con un patron propio.
//
//  Sirve a 8 algoritmos, cada uno con su propia "voz" (numero de lineas, rango de longitudes, etapas de
//  difusion, modulacion, curva de agudos y patron de reflexiones tempranas):
//    Room      8 lineas cortas (4-22 ms), reflexiones tempranas dominantes, sin modulacion.
//    Hall      8 lineas (22-90 ms), difusion en 4 etapas, modulacion lenta, cola oscura y ancha.
//    Chamber   8 lineas (12-48 ms), 5 etapas de difusion, calida (agudos caen antes).
//    Cathedral 16 lineas (35-190 ms), reflexiones tempranas muy espaciadas, cola larguisima y oscura.
//    Ambience  4 lineas (3-11 ms), reflexiones densas con cola casi inexistente.
//    Gate      8 lineas cortas y brillantes (la puerta la aplica el ReverbEngine).
//    Shimmer   8 lineas + cambio de tono DENTRO del lazo de realimentacion, con filtro resonante.
//    Clouds    REVERB GRANULAR: la entrada se graba en un buffer y una nube de granos (GrainCloud: tamano, distancia,
//              tono, posicion, stretch, freeze) pasa por un filtro con saturacion y alimenta 8 lineas muy largas
//              y moduladas (8 lineas: los granos ya aportan la densidad y asi cuesta la mitad de CPU).
//              TAIL reparte el nivel entre los granos directos y la cola.
//
//  Nivel: la entrada de la cola se normaliza con sqrt(1 - g^2) para que el nivel de salida no dependa del
//  tiempo de decaimiento. Los coeficientes se actualizan cada 32 muestras (suavizados).
// ============================================================================
class FdnReverb final : public IReverbAlgorithm
{
public:
    static constexpr int kMaxLines = 16;
    static constexpr int kMaxDiffusers = 6;
    static constexpr int kMaxErTaps = 24;
    static constexpr int kBlock = 32;
    static constexpr float kRtCalibration = 1.2f;   // compensa las perdidas del paso bajo de cada linea (medido)
    static constexpr float kGrainDirect = 1.0f;          // nivel de los granos directos con TAIL = 0
    static constexpr float kLongTailRefSeconds = 3.0f;   // por debajo de este RT60 el amortiguamiento no se toca

    // Shimmer: nivel de la voz con el tono aplicado directamente a la entrada y ganancia del lazo de realimentacion
    static constexpr float kShimDirect   = 0.9f;
    static constexpr float kShimLoopBase = 0.8f;    // ganancia del lazo con DECAY = 0
    static constexpr float kShimLoopSpan = 0.5f;    // y lo que suma hasta DECAY = 1
    static constexpr float kShimExtTrim  = 0.27f;   // recorte de la entrada externa cuando hay tono (compensa la voz directa)

    void prepare (double newSampleRate, int) override
    {
        sampleRate = newSampleRate;

        const int maxLine = (int) std::ceil (sampleRate * 0.30);
        for (auto& l : lines)
            l.prepare (maxLine);

        for (auto& a : diffL) a.prepare ((int) std::ceil (sampleRate * 0.06));
        for (auto& a : diffR) a.prepare ((int) std::ceil (sampleRate * 0.06));

        erLine.prepare ((int) std::ceil (sampleRate * 0.26));
        grain.prepare (sampleRate);
        shifter.prepare (sampleRate);
        inShifter.prepare (sampleRate, 0.06);   // voz directa: ventana mas corta = entra antes
        shimHp.setCutoff (110.0f, sampleRate);

        blockCoef = 1.0f - std::exp (-(float) kBlock / (0.12f * (float) sampleRate));
        sizeCoef  = 1.0f - std::exp (-(float) kBlock / (0.35f * (float) sampleRate));

        setAlgorithm (algo);
    }

    void setAlgorithm (ReverbAlgo newAlgo) override
    {
        algo = newAlgo;
        voicing = getVoicing (algo);
        numLines = voicing.lines;
        outScaleCached = 1.0f / std::sqrt (0.5f * (float) numLines);
        const float n = (float) numLines;

        // Longitudes base (en muestras, numeros primos, crecientes)
        int previous = 0;
        for (int i = 0; i < numLines; ++i)
        {
            const float t = numLines > 1 ? (float) i / (n - 1.0f) : 0.0f;
            const float ms = voicing.minMs * std::pow (voicing.maxMs / voicing.minMs, t);
            int len = nextPrimeAbove ((int) std::lround (ms * 0.001 * sampleRate), previous);
            baseLen[i] = len;
            previous = len;
        }

        // Signos de entrada y de salida (patrones distintos para decorrelar L y R)
        for (int i = 0; i < kMaxLines; ++i)
        {
            inSign[i]  = (((i * 7 + 3) % 5) < 2) ? -1.0f : 1.0f;
            outSign[i] = (((i * 5 + 1) % 3) == 0) ? -1.0f : 1.0f;
        }

        // Difusores de entrada (retardos primos)
        static constexpr float kDiffMs[kMaxDiffusers] = { 4.77f, 3.59f, 12.7f, 9.31f, 17.3f, 6.13f };
        const float diffScale = (algo == ReverbAlgo::Cathedral || algo == ReverbAlgo::Clouds) ? 1.7f
                              : (algo == ReverbAlgo::Ambience ? 0.5f : 1.0f);
        for (int s = 0; s < kMaxDiffusers; ++s)
        {
            const int len = std::max (2, nextPrimeAbove ((int) std::lround (kDiffMs[s] * diffScale * 0.001 * sampleRate), 0));
            diffL[s].len = len;
            diffR[s].len = nextPrimeAbove (len + 3 + s, len);   // el canal R usa longitudes distintas
        }

        buildEarlyReflections();
        reset();
        snapPending = true;
    }

    void reset() override
    {
        for (auto& l : lines) l.reset();
        for (auto& d : damp) d.reset();
        for (auto& a : diffL) a.reset();
        for (auto& a : diffR) a.reset();
        erLine.reset();
        if (algo == ReverbAlgo::Clouds)        // el buffer granular (~2 MB) solo se borra cuando se va a usar
            grain.reset();
        shifter.reset();
        inShifter.reset();
        shimFilter.reset();
        shimFilterIn.reset();
        shimHp.reset();
        prevMono = 0.0f;
        blockPos = 0;

        for (int i = 0; i < kMaxLines; ++i)
        {
            modPhase[i] = (float) i * 0.37f;
            modValue[i] = modTarget[i] = modStep[i] = 0.0f;
            noiseState[i] = 0.0f;
        }

        snapPending = true;
    }

    void setParameters (const ReverbSettings& s) override
    {
        float rt60 = std::max (0.05f, s.getDecaySeconds());
        if (algo == ReverbAlgo::Shimmer)
            rt60 *= 0.85f;      // el lazo del Shimmer alarga la cola ~15 %: asi el RT60 medido coincide con el pedido

        // En Clouds no hay knob DAMPING: el tono lo da la seccion FILTER; la cola usa un amortiguamiento fijo brillante
        const float dampNorm = (algo == ReverbAlgo::Clouds) ? 0.2f : s.damping;
        float dampFc = voicing.dampBright * std::pow (voicing.dampDark / voicing.dampBright, std::clamp (dampNorm, 0.0f, 1.0f));
        float diffusionGain = voicing.diffGLo + (voicing.diffGHi - voicing.diffGLo) * s.diffusion;
        float modMs = voicing.modMs;
        float noiseAmount = 0.0f;
        float sizeScale = 1.0f;
        float erLevel = voicing.erLevel;
        int diffusers = voicing.diffusers;

        shimmerOn = false;
        granularOn = false;
        extTrim = 1.0f;

        if (algo == ReverbAlgo::Shimmer)
        {
            sizeScale = 0.35f + 0.65f * s.shimSize;
            shimmerOn = true;
            shimRatio.target = std::exp2 (std::clamp (s.shimPitch, -12.0f, 12.0f) / 12.0f);
            shimCutoff = std::clamp (s.shimCutoff, 200.0f, 20000.0f);
            // Ganancia del lazo: crece con el decaimiento. Con el tono transpuesto la energia sube de octava en cada
            // vuelta y sale de banda, asi que admite ganancias altas (probado estable hasta 1.4). Con tono casi cero
            // el lazo es una realimentacion normal, inestable por encima de 0.3: ahi se limita a 0.28.
            const float baseGain = kShimLoopBase + kShimLoopSpan * s.decayNorm;
            const float shifted = std::min (1.0f, std::abs (s.shimPitch) / 0.3f);
            shimGain = 0.28f + (baseGain - 0.28f) * shifted;
            shimDirect = kShimDirect * shifted;      // con tono ~0 la voz directa desaparece (evita filtro de peine)
            extTrim = 1.0f - kShimExtTrim * shifted; // la voz directa suma energia: se baja la entrada para no subir el volumen general
            shimQ = std::min (0.7071f + s.shimReso * 5.3f, ReverbDsp::stableQLimit (1.1f / std::max (shimGain, 0.1f)));
        }
        else if (algo == ReverbAlgo::Clouds)
        {
            granularOn = true;
            diffusers = 2 + (int) std::lround (4.0f * std::clamp (s.diffusion, 0.0f, 1.0f));   // DIFFUSION (antes LUSH)
            modMs = 1.5f;
            noiseAmount = 0.3f;
            erLevel = 0.0f;                    // sin reflexiones tempranas: el caracter lo ponen los granos
            erScale = 1.0f;

            gp.sizeMs     = s.grainSizeMs;
            gp.distance   = s.grainDistance;
            gp.pitchSt    = s.grainPitch;
            gp.position   = s.grainPosition;
            gp.stretch    = s.grainStretch;
            gp.scatter    = s.grainScatter;
            gp.freeze     = s.grainFreeze;
            gp.filterType = s.gfType;
            gp.cutoffHz   = s.gfCutoff;
            gp.reso       = s.gfReso;
            gp.sat        = s.gfSat;

            // TAIL reparte con potencia constante entre granos directos y envio a la cola
            const float t = std::clamp (s.grainTail, 0.0f, 1.0f) * 1.5707963f;
            directSlew.target = std::cos (t) * kGrainDirect;
            sendSlew.target = std::sin (t);
        }
        else
        {
            erScale = 1.0f;
        }

        // Colas largas (Shimmer y Clouds): el paso bajo de cada linea resta una cantidad fija de dB por segundo,
        // asi que con RT60 de decenas de segundos se comia los agudos casi de inmediato (con Clouds al maximo y
        // DAMPING al 50 %, los 4 kHz duraban ~2 s). Se sube el corte con la raiz del RT60: el DAMPING pasa a
        // controlar la PROPORCION entre lo que dura el agudo y lo que dura el grave, y la cola larga se oye larga.
        if (algo == ReverbAlgo::Shimmer || algo == ReverbAlgo::Clouds)
            dampFc *= std::sqrt (std::max (1.0f, rt60 / kLongTailRefSeconds));

        activeDiffusers = std::clamp (diffusers, 0, kMaxDiffusers);
        modDepthSamples = modMs * 0.001f * (float) sampleRate;
        noiseDepth = noiseAmount * modDepthSamples;
        useMod = (modDepthSamples > 0.02f) || sizeScale != 1.0f || algo == ReverbAlgo::Shimmer || algo == ReverbAlgo::Clouds;

        rt60Slew.target = rt60;
        dampSlew.target = dampFc;
        diffSlew.target = diffusionGain;
        sizeSlew.target = sizeScale;
        erSlew.target = erLevel;

        if (snapPending)
        {
            rt60Slew.snap (rt60);
            dampSlew.snap (dampFc);
            diffSlew.snap (diffusionGain);
            sizeSlew.snap (sizeScale);
            erSlew.snap (erLevel);
            directSlew.snap (directSlew.target);
            sendSlew.snap (sendSlew.target);
            shimRatio.snap (shimRatio.target);
            for (int i = 0; i < numLines; ++i)
                curLen[i] = (float) baseLen[i] * sizeScale;
            snapPending = false;
            blockPos = 0;
        }
    }

    void process (const float* inL, const float* inR, float* outL, float* outR, int numSamples) noexcept override
    {
        int pos = 0;
        while (pos < numSamples)
        {
            if (blockPos == 0)
                startBlock();

            const int chunk = std::min (kBlock - blockPos, numSamples - pos);
            for (int s = 0; s < chunk; ++s)
                tick (inL[pos + s], inR[pos + s], outL[pos + s], outR[pos + s]);

            blockPos = (blockPos + chunk) % kBlock;
            pos += chunk;
        }
    }

private:
    struct Voicing
    {
        int lines;
        float minMs, maxMs;
        int diffusers;
        float diffGLo, diffGHi;
        float modMs, modHz;
        float dampBright, dampDark;
        float erMs;
        int erTaps;
        float erLevel;
        float trim;
    };

    static Voicing getVoicing (ReverbAlgo a) noexcept
    {
        //                          lineas  min   max   dif  gLo   gHi    mod   Hz    brillo oscuro  erMs taps  erNivel trim
        switch (a)
        {
            case ReverbAlgo::Room:      return { 16,  4.0f,  30.0f, 3, 0.30f, 0.60f, 0.25f, 0.40f, 14000.0f, 3500.0f,  30.0f, 14, 0.90f, 0.82f };
            case ReverbAlgo::Chamber:   return {  8, 12.0f,  48.0f, 5, 0.45f, 0.75f, 0.40f, 0.50f,  8000.0f, 1600.0f,  38.0f,  8, 0.50f, 1.20f };
            case ReverbAlgo::Cathedral: return { 16, 35.0f, 190.0f, 4, 0.35f, 0.70f, 1.20f, 0.22f,  7000.0f, 1200.0f, 140.0f, 12, 0.55f, 1.23f };
            case ReverbAlgo::Ambience:  return {  8,  3.0f,  14.0f, 2, 0.30f, 0.60f, 0.12f, 0.30f, 16000.0f, 5000.0f,  45.0f, 24, 1.00f, 0.74f };
            case ReverbAlgo::Gate:      return {  8,  6.0f,  30.0f, 3, 0.35f, 0.65f, 0.20f, 0.40f, 15000.0f, 4000.0f,  28.0f, 16, 0.80f, 0.90f };
            case ReverbAlgo::Shimmer:   return {  8, 25.0f, 110.0f, 4, 0.45f, 0.75f, 1.00f, 0.30f, 14000.0f, 3000.0f,  40.0f,  6, 0.25f, 1.60f };
            case ReverbAlgo::Clouds:    return {  8, 30.0f, 260.0f, 4, 0.35f, 0.78f, 1.00f, 0.15f, 10000.0f, 1500.0f,  80.0f, 12, 0.40f, 1.70f };
            case ReverbAlgo::Hall:
            default:                    return {  8, 22.0f,  90.0f, 4, 0.40f, 0.72f, 0.80f, 0.35f, 12000.0f, 2200.0f,  55.0f, 10, 0.45f, 1.27f };
        }
    }

    static int nextPrimeAbove (int n, int previous) noexcept
    {
        return ReverbDsp::nextPrime (std::max (n, previous + 1));
    }

    // Patron de reflexiones tempranas: tiempos que se densifican (potencia 1.5), ganancias que decaen,
    // signos alternos; L y R con semillas distintas. Energia total normalizada a 1.
    void buildEarlyReflections()
    {
        const int taps = std::min (voicing.erTaps, kMaxErTaps);
        erTapCount = taps;
        erScaleApplied = -1.0f;

        for (int ch = 0; ch < 2; ++ch)
        {
            ReverbDsp::Rng rng (0x9e3779b9u * (std::uint32_t) (ch + 1) + (std::uint32_t) algo * 7919u);
            float energy = 0.0f;

            for (int k = 0; k < taps; ++k)
            {
                const float frac = (float) (k + 1) / (float) taps;
                const float ms = std::max (1.2f, voicing.erMs * std::pow (frac, 1.5f) + 0.7f * rng.next());
                const float gain = std::pow (1.0f - 0.85f * frac, 1.3f) * (0.55f + 0.45f * std::abs (rng.next()))
                                 * ((k & 1) ? -1.0f : 1.0f);

                erTime[ch][k] = std::max (2, (int) std::lround (ms * 0.001 * sampleRate));
                erGain[ch][k] = gain;
                energy += gain * gain;
            }

            const float norm = energy > 0.0f ? 1.0f / std::sqrt (energy) : 0.0f;
            for (int k = 0; k < taps; ++k)
                erGain[ch][k] *= norm;
        }
    }

    // Cada 32 muestras: suaviza los parametros y recalcula perdidas, filtros y modulacion
    void startBlock() noexcept
    {
        const float rt60 = rt60Slew.step (blockCoef);
        const float dampFc = dampSlew.step (blockCoef);
        const float diffG = diffSlew.step (blockCoef);
        const float size = sizeSlew.step (sizeCoef);
        erLevelNow = erSlew.step (blockCoef);

        // Tiempos de las reflexiones tempranas escalados (solo se recalculan si cambia la escala)
        if (erScale != erScaleApplied)
        {
            for (int ch = 0; ch < 2; ++ch)
                for (int k = 0; k < erTapCount; ++k)
                    erTimeNow[ch][k] = std::max (2, (int) ((float) erTime[ch][k] * erScale));
            erScaleApplied = erScale;
        }
        shimRatioNow = shimRatio.step (blockCoef);

        if (granularOn)
        {
            directNow = directSlew.step (blockCoef);
            sendNow = sendSlew.step (blockCoef);
            grain.updateBlock (gp);
        }

        for (int s = 0; s < activeDiffusers; ++s)
            diffL[s].g = diffR[s].g = diffG;

        // Longitud media para repartir el amortiguamiento entre lineas
        float sumG2 = 0.0f;
        float avgLen = 0.0f;
        for (int i = 0; i < numLines; ++i)
            avgLen += (float) baseLen[i];
        avgLen /= (float) numLines;

        const float invSqrtN = 1.0f / std::sqrt ((float) numLines);

        for (int i = 0; i < numLines; ++i)
        {
            const float target = (float) baseLen[i] * size;
            curLen[i] += sizeCoef * (target - curLen[i]);

            // Perdida por pasada: 60 dB en rt60 segundos (9.9658 = 3 log2 10)
            const float g = std::exp2 (-9.9658f * curLen[i] / ((float) sampleRate * rt60 * kRtCalibration));
            gain[i] = g * invSqrtN;
            sumG2 += g * g;

            // Los agudos caen mas por pasada en las lineas cortas: se compensa subiendo su corte
            damp[i].setCutoff (dampFc * std::sqrt ((float) baseLen[i] / avgLen), sampleRate);
        }

        // Normalizacion del nivel de la cola: la salida no depende del tiempo de decaimiento.
        // inputGain es la ganancia de entrada "matematica" (tambien la usa el lazo del Shimmer: no se toca);
        // la entrada externa ademas lleva el ajuste de nivel del algoritmo y una compensacion suave por la
        // energia que el amortiguamiento le quita a las colas largas.
        const float g2 = sumG2 / (float) numLines;
        inputGain = std::sqrt (std::max (1.0f - g2, 0.0005f));
        const auto range = ReverbParams::getDecayRange (algo);
        const float rtRef = std::sqrt (range.lo * range.hi) * (algo == ReverbAlgo::Shimmer ? 0.85f : 1.0f);
        inputGainExt = inputGain * voicing.trim * extTrim * std::pow (rt60 / rtRef, 0.15f);

        // Modulacion: nuevos objetivos para estos 32 muestras (interpolacion lineal dentro del bloque)
        if (useMod)
        {
            for (int i = 0; i < numLines; ++i)
            {
                const float rate = (algo == ReverbAlgo::Clouds ? 0.15f : voicing.modHz) * (0.7f + 0.09f * (float) (i % 7));
                modPhase[i] += rate * (float) kBlock / (float) sampleRate;
                modPhase[i] -= std::floor (modPhase[i]);

                noiseState[i] += 0.02f * (rng.next() - noiseState[i]);
                const float next = modDepthSamples * DelayDsp::fastSinTurns (modPhase[i]) + noiseDepth * 3.0f * noiseState[i];

                modStep[i] = (next - modValue[i]) / (float) kBlock;
            }
        }

        // Filtro resonante del Shimmer (una vez por bloque)
        if (shimmerOn)
        {
            shimFilter.set (shimCutoff, shimQ, sampleRate);
            shimFilterIn.set (shimCutoff, shimQ, sampleRate);
        }
    }

    inline float shifterIn (float x) noexcept
    {
        return inShifter.process (shimFilterIn.process (x), shimRatioNow);
    }

    inline void tick (float inL, float inR, float& outL, float& outR) noexcept
    {
        // ---- Clouds: la entrada se convierte en una nube de granos; la cola se alimenta de los granos ----
        float cloudL = 0.0f, cloudR = 0.0f;
        if (granularOn)
        {
            grain.process (inL, inR, cloudL, cloudR);
            inL = cloudL * sendNow;
            inR = cloudR * sendNow;
        }

        // ---- Reflexiones tempranas (desde la suma mono de la entrada) ----
        erLine.write (0.5f * (inL + inR));
        float erL = 0.0f, erR = 0.0f;
        if (erLevelNow > 1.0e-5f)
        {
            for (int k = 0; k < erTapCount; ++k)
            {
                erL += erGain[0][k] * erLine.read (erTimeNow[0][k]);
                erR += erGain[1][k] * erLine.read (erTimeNow[1][k]);
            }
        }

        // ---- Difusion de entrada ----
        float xl = inL, xr = inR;
        for (int s = 0; s < activeDiffusers; ++s)
        {
            xl = diffL[s].process (xl);
            xr = diffR[s].process (xr);
        }

        // ---- Shimmer: la salida de la cola, filtrada y transpuesta, vuelve a la entrada ----
        float inject = 0.0f;
        if (shimmerOn)
        {
            // Se quita lo grave (la red tiene mucha ganancia cerca de continua) antes de filtrar y transponer
            const float fb = prevMono - shimHp.process (prevMono);
            const float shifted = shifter.process (shimFilter.process (fb), shimRatioNow);
            inject = DelayDsp::softLimit (shifted) * shimGain;
        }

        // Voz directa: la propia entrada, filtrada y transpuesta, entra ya en la primera pasada de la cola
        // (sin esperar a que el lazo de realimentacion la haga dar la vuelta)
        float direct = 0.0f;
        if (shimmerOn)
            direct = shimDirect * shifterIn (0.5f * (inL + inR));

        // ---- Lineas ----
        float d[kMaxLines];
        if (useMod)
        {
            for (int i = 0; i < numLines; ++i)
            {
                modValue[i] += modStep[i];
                d[i] = lines[i].readFrac (std::max (2.0f, curLen[i] + modValue[i]));
            }
        }
        else
        {
            for (int i = 0; i < numLines; ++i)
                d[i] = lines[i].read (baseLen[i]);
        }

        // Salida estereo: lineas pares a L, impares a R
        float tailL = 0.0f, tailR = 0.0f;
        for (int i = 0; i < numLines; ++i)
        {
            const float t = d[i] * outSign[i];
            if (i & 1) tailR += t; else tailL += t;
        }
        const float outScale = outScaleCached;
        tailL *= outScale;
        tailR *= outScale;
        prevMono = 0.5f * (tailL + tailR);

        // Perdidas, mezcla (Hadamard) y realimentacion
        float f[kMaxLines];
        for (int i = 0; i < numLines; ++i)
            f[i] = damp[i].process (d[i]) * gain[i];

        ReverbDsp::hadamard (f, numLines);

        for (int i = 0; i < numLines; ++i)
            lines[i].write (f[i] + inSign[i] * (inputGainExt * (((i & 1) ? xr : xl) + direct) + inputGain * inject));

        outL = tailL + erLevelNow * erL + directNow * cloudL;
        outR = tailR + erLevelNow * erR + directNow * cloudR;
    }

    double sampleRate = 44100.0;
    ReverbAlgo algo = ReverbAlgo::Hall;
    Voicing voicing = getVoicing (ReverbAlgo::Hall);
    int numLines = 8;

    std::array<ReverbDsp::Delay, kMaxLines> lines;
    std::array<ReverbDsp::Lp1, kMaxLines> damp;
    std::array<int, kMaxLines> baseLen {};
    std::array<float, kMaxLines> curLen {}, gain {}, inSign {}, outSign {};
    std::array<float, kMaxLines> modPhase {}, modValue {}, modTarget {}, modStep {}, noiseState {};

    std::array<ReverbDsp::Allpass, kMaxDiffusers> diffL, diffR;
    int activeDiffusers = 4;

    ReverbDsp::Delay erLine;
    int erTapCount = 0;
    int erTime[2][kMaxErTaps] {}, erTimeNow[2][kMaxErTaps] {};
    float erScaleApplied = -1.0f;
    float erGain[2][kMaxErTaps] {};
    float erScale = 1.0f, erLevelNow = 0.5f;

    // Shimmer
    ReverbDsp::PitchShifter shifter, inShifter;
    ReverbDsp::SvfLp shimFilter, shimFilterIn;
    ReverbDsp::Lp1 shimHp;
    ReverbDsp::Slew shimRatio;
    bool shimmerOn = false;
    float shimRatioNow = 1.0f, shimCutoff = 5000.0f, shimQ = 0.7071f, shimGain = 0.5f, shimDirect = 0.0f, extTrim = 1.0f, prevMono = 0.0f;

    float outScaleCached = 0.35f;     // 1 / sqrt(numLines / 2), calculado al elegir el numero de lineas (no por muestra)

    // Clouds (granular)
    Granular::GrainCloud grain;
    Granular::Params gp;
    bool granularOn = false;
    ReverbDsp::Slew directSlew, sendSlew;
    float directNow = 0.0f, sendNow = 1.0f;

    // Parametros suavizados
    ReverbDsp::Slew rt60Slew, dampSlew, diffSlew, sizeSlew, erSlew;
    float blockCoef = 0.01f, sizeCoef = 0.002f;
    float inputGain = 0.1f, inputGainExt = 0.1f;
    float modDepthSamples = 0.0f, noiseDepth = 0.0f;
    bool useMod = false;
    bool snapPending = true;
    int blockPos = 0;

    ReverbDsp::Rng rng { 0x1badb002u };
};
