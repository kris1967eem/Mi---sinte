#pragma once

#include "IReverbAlgorithm.h"
#include "ReverbDsp.h"

class FdnReverb final : public IReverbAlgorithm
{
public:
    static constexpr int kMaxLines = 16;
    static constexpr int kMaxDiffusers = 6;
    static constexpr int kMaxErTaps = 24;
    static constexpr int kBlock = 32;
    static constexpr float kRtCalibration = 1.2f;

    void prepare (double newSampleRate, int) override
    {
        sampleRate = newSampleRate;

        const int maxLine = (int) std::ceil (sampleRate * 0.30);
        for (auto& l : lines)
            l.prepare (maxLine);

        for (auto& a : diffL) a.prepare ((int) std::ceil (sampleRate * 0.06));
        for (auto& a : diffR) a.prepare ((int) std::ceil (sampleRate * 0.06));

        erLine.prepare ((int) std::ceil (sampleRate * 0.26));
        shifter.prepare (sampleRate);
        shimHp.setCutoff (95.0f, sampleRate);
        shimApR.prepare ((int) std::ceil (sampleRate * 0.02));
        shimApR.len = ReverbDsp::nextPrime (std::max (7, (int) std::lround (0.011 * sampleRate)));
        shimApR.g = 0.6f;

        blockCoef = 1.0f - std::exp (-(float) kBlock / (0.12f * (float) sampleRate));
        sizeCoef  = 1.0f - std::exp (-(float) kBlock / (0.35f * (float) sampleRate));

        setAlgorithm (algo);
    }

    void setAlgorithm (ReverbAlgo newAlgo) override
    {
        algo = newAlgo;
        voicing = getVoicing (algo);
        numLines = voicing.lines;
        const float n = (float) numLines;

        int previous = 0;
        for (int i = 0; i < numLines; ++i)
        {
            const float t = numLines > 1 ? (float) i / (n - 1.0f) : 0.0f;
            const float ms = voicing.minMs * std::pow (voicing.maxMs / voicing.minMs, t);
            int len = nextPrimeAbove ((int) std::lround (ms * 0.001 * sampleRate), previous);
            baseLen[i] = len;
            previous = len;
        }

        for (int i = 0; i < kMaxLines; ++i)
        {
            inSign[i]  = (((i * 7 + 3) % 5) < 2) ? -1.0f : 1.0f;
            outSign[i] = (((i * 5 + 1) % 3) == 0) ? -1.0f : 1.0f;
        }

        static constexpr float kDiffMs[kMaxDiffusers] = { 4.77f, 3.59f, 12.7f, 9.31f, 17.3f, 6.13f };
        const float diffScale = (algo == ReverbAlgo::Cathedral || algo == ReverbAlgo::Clouds) ? 1.7f
                              : (algo == ReverbAlgo::Ambience ? 0.5f : 1.0f);
        for (int s = 0; s < kMaxDiffusers; ++s)
        {
            const int len = std::max (2, nextPrimeAbove ((int) std::lround (kDiffMs[s] * diffScale * 0.001 * sampleRate), 0));
            diffL[s].len = len;
            diffR[s].len = nextPrimeAbove (len + 3 + s, len);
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
        shifter.reset();
        shimFilter.reset();
        shimHp.reset();
        shimApR.reset();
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
        float dampFc = voicing.dampBright * std::pow (voicing.dampDark / voicing.dampBright, std::clamp (s.damping, 0.0f, 1.0f));
        float diffusionGain = voicing.diffGLo + (voicing.diffGHi - voicing.diffGLo) * s.diffusion;
        float modMs = voicing.modMs;
        float noiseAmount = 0.0f;
        float sizeScale = 1.0f;
        float erLevel = voicing.erLevel;
        int diffusers = voicing.diffusers;

        shimmerOn = false;

        if (algo == ReverbAlgo::Shimmer)
        {
            sizeScale = 0.35f + 0.65f * s.shimSize;
            shimmerOn = true;
            const float pitchSt = std::round (std::clamp (s.shimPitch, -12.0f, 12.0f));
            shimRatio.target = std::exp2 (pitchSt / 12.0f);
            shimCutoff = std::clamp (s.shimCutoff, 200.0f, 20000.0f);

            const float baseGain = 0.55f + 0.38f * s.decayNorm;
            const bool isZeroPitch = (std::abs (pitchSt) < 0.5f);
            shimGain = isZeroPitch ? 0.20f : baseGain;
            shimDirectMix = isZeroPitch ? 0.0f : 0.32f;
            shimQ = std::min (0.7071f + s.shimReso * 2.5f, ReverbDsp::stableQLimit (1.1f / std::max (shimGain, 0.1f)));
        }
        else if (algo == ReverbAlgo::Clouds)
        {
            // CLOUDS: intacto sin cambios
            const float lush = std::clamp (s.cloudsLush, 0.0f, 1.0f);
            const float space = std::clamp (s.cloudsSpace, 0.0f, 1.0f);
            sizeScale = 0.25f + 0.75f * std::clamp (s.cloudsSize, 0.0f, 1.0f);
            diffusers = 2 + (int) std::lround (4.0f * lush);
            diffusionGain = 0.35f + 0.43f * lush;
            modMs = 0.3f + 4.7f * lush;
            noiseAmount = 0.15f + 0.55f * lush;
            dampFc *= 1.0f - 0.45f * space;
            erLevel = 0.9f * std::clamp (s.cloudsEarly, 0.0f, 1.0f);
            erScale = 0.5f + 1.2f * space * (0.4f + 0.6f * sizeScale);
        }
        else
        {
            erScale = 1.0f;
        }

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
            case ReverbAlgo::Room:      return { 16,  4.0f,  30.0f, 3, 0.30f, 0.60f, 0.14f, 0.40f, 14000.0f, 3500.0f,  30.0f, 14, 0.90f, 0.82f };
            case ReverbAlgo::Chamber:   return {  8, 12.0f,  48.0f, 5, 0.45f, 0.75f, 0.14f, 0.45f,  8000.0f, 1600.0f,  38.0f,  8, 0.50f, 1.20f };
            case ReverbAlgo::Cathedral: return { 16, 35.0f, 190.0f, 4, 0.35f, 0.70f, 0.20f, 0.22f,  7500.0f, 1400.0f, 140.0f, 12, 0.55f, 1.23f };
            case ReverbAlgo::Ambience:  return {  8,  3.0f,  14.0f, 2, 0.30f, 0.60f, 0.10f, 0.30f, 16000.0f, 5000.0f,  45.0f, 24, 1.00f, 0.74f };
            case ReverbAlgo::Gate:      return {  8,  6.0f,  30.0f, 3, 0.35f, 0.65f, 0.12f, 0.40f, 15000.0f, 4000.0f,  28.0f, 16, 0.80f, 0.90f };
            // Shimmer: modulacion minima (0.08 ms) para evitar desafinaciones en colas largas
            case ReverbAlgo::Shimmer:   return {  8, 12.0f,  95.0f, 4, 0.45f, 0.75f, 0.08f, 0.25f, 15000.0f, 3200.0f,  35.0f,  6, 0.22f, 1.60f };
            // Clouds: intacto
            case ReverbAlgo::Clouds:    return { 16, 30.0f, 260.0f, 4, 0.35f, 0.78f, 1.00f, 0.15f, 10000.0f, 1500.0f,  80.0f, 12, 0.40f, 1.70f };
            case ReverbAlgo::Hall:
            default:                    return {  8, 22.0f,  90.0f, 4, 0.40f, 0.72f, 0.18f, 0.32f, 12000.0f, 2200.0f,  55.0f, 10, 0.45f, 1.27f };
        }
    }

    static int nextPrimeAbove (int n, int previous) noexcept
    {
        return ReverbDsp::nextPrime (std::max (n, previous + 1));
    }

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

    void startBlock() noexcept
    {
        const float rt60 = rt60Slew.step (blockCoef);
        const float dampFc = dampSlew.step (blockCoef);
        const float diffG = diffSlew.step (blockCoef);
        const float size = sizeSlew.step (sizeCoef);
        erLevelNow = erSlew.step (blockCoef);

        if (erScale != erScaleApplied)
        {
            for (int ch = 0; ch < 2; ++ch)
                for (int k = 0; k < erTapCount; ++k)
                    erTimeNow[ch][k] = std::max (2, (int) ((float) erTime[ch][k] * erScale));
            erScaleApplied = erScale;
        }
        shimRatioNow = shimRatio.step (blockCoef);

        for (int s = 0; s < activeDiffusers; ++s)
            diffL[s].g = diffR[s].g = diffG;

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

            const float g = std::min (0.9994f, std::exp2 (-9.9658f * curLen[i] / ((float) sampleRate * rt60 * kRtCalibration)));
            gain[i] = g * invSqrtN;
            sumG2 += g * g;

            damp[i].setCutoff (dampFc * std::sqrt ((float) baseLen[i] / avgLen), sampleRate);
        }

        const float g2 = sumG2 / (float) numLines;
        inputGain = std::sqrt (std::max (1.0f - g2, 0.0005f));
        const auto range = ReverbParams::getDecayRange (algo);
        const float rtRef = std::sqrt (range.lo * range.hi);
        inputGainExt = inputGain * voicing.trim * std::pow (rt60 / rtRef, 0.15f);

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

        if (shimmerOn)
            shimFilter.set (shimCutoff, shimQ, sampleRate);
    }

    inline void tick (float inL, float inR, float& outL, float& outR) noexcept
    {
        erLine.write (0.5f * (inL + inR));
        float erL = 0.0f, erR = 0.0f;
        for (int k = 0; k < erTapCount; ++k)
        {
            erL += erGain[0][k] * erLine.read (erTimeNow[0][k]);
            erR += erGain[1][k] * erLine.read (erTimeNow[1][k]);
        }

        float xl = inL, xr = inR;
        for (int s = 0; s < activeDiffusers; ++s)
        {
            xl = diffL[s].process (xl);
            xr = diffR[s].process (xr);
        }

        // ---- Shimmer mejorado: entra desde el primer instante y se inyecta con presencia real ----
        float inject = 0.0f;
        float shimDirect = 0.0f;
        if (shimmerOn)
        {
            const float diffIn = 0.5f * (xl + xr);
            const float rawSrc = diffIn * 0.70f + prevMono * 0.85f;
            const float fb = rawSrc - shimHp.process (rawSrc);
            const float shifted = DelayDsp::softLimit (shifter.process (shimFilter.process (fb), shimRatioNow));
            inject = shifted * shimGain;
            shimDirect = shifted * shimDirectMix;
        }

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

        float tailL = 0.0f, tailR = 0.0f;
        for (int i = 0; i < numLines; ++i)
        {
            const float t = d[i] * outSign[i];
            if (i & 1) tailR += t; else tailL += t;
        }
        const float outScale = 1.0f / std::sqrt (0.5f * (float) numLines);
        tailL *= outScale;
        tailR *= outScale;
        prevMono = 0.5f * (tailL + tailR);

        float f[kMaxLines];
        for (int i = 0; i < numLines; ++i)
            f[i] = damp[i].process (d[i]) * gain[i];

        ReverbDsp::hadamard (f, numLines);

        // En Shimmer equilibramos la inyeccion del pitch con inputGainExt para que no quede tapado en colas largas
        const float shimWriteGain = inputGainExt * 0.90f;
        for (int i = 0; i < numLines; ++i)
            lines[i].write (f[i] + inSign[i] * (inputGainExt * ((i & 1) ? xr : xl) + shimWriteGain * inject));

        if (shimmerOn && shimDirectMix > 0.001f)
        {
            tailL += shimDirect;
            tailR += shimApR.process (shimDirect);
        }

        outL = tailL + erLevelNow * erL;
        outR = tailR + erLevelNow * erR;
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

    ReverbDsp::PitchShifter shifter;
    ReverbDsp::SvfLp shimFilter;
    ReverbDsp::Lp1 shimHp;
    ReverbDsp::Allpass shimApR;
    ReverbDsp::Slew shimRatio;
    bool shimmerOn = false;
    float shimRatioNow = 1.0f, shimCutoff = 8000.0f, shimQ = 0.7071f, shimGain = 0.5f, shimDirectMix = 0.32f, prevMono = 0.0f;

    ReverbDsp::Slew rt60Slew, dampSlew, diffSlew, sizeSlew, erSlew;
    float blockCoef = 0.01f, sizeCoef = 0.002f;
    float inputGain = 0.1f, inputGainExt = 0.1f;
    float modDepthSamples = 0.0f, noiseDepth = 0.0f;
    bool useMod = false;
    bool snapPending = true;
    int blockPos = 0;

    ReverbDsp::Rng rng { 0x1badb002u };
};
