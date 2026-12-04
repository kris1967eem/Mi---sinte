#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include "FMAlgorithm.h"

namespace fm_synth
{
inline constexpr int kSinTableSize = 4096;
inline constexpr int kSinTableMask = kSinTableSize - 1;

inline const std::array<float, kSinTableSize + 1>& getSinTable()
{
    static const std::array<float, kSinTableSize + 1> table = []
    {
        std::array<float, kSinTableSize + 1> t {};
        constexpr double twoPi = 6.28318530717958647692;
        for (int i = 0; i < kSinTableSize; ++i)
            t[(size_t) i] = static_cast<float> (std::sin (twoPi * static_cast<double> (i) / static_cast<double> (kSinTableSize)));
        t[kSinTableSize] = t[0];
        return t;
    }();
    return table;
}

inline float fastSinCycles (float phaseCycles) noexcept
{
    const auto& table = getSinTable();
    const float x = phaseCycles * static_cast<float> (kSinTableSize);
    const int i0 = static_cast<int> (std::floor (x));
    const float fr = x - static_cast<float> (i0);
    const int idx = i0 & kSinTableMask;
    return table[(size_t) idx] + (table[(size_t) idx + 1] - table[(size_t) idx]) * fr;
}

class OperatorEnv
{
public:
    void setSampleRate (double newRate) noexcept
    {
        if (newRate > 0.0)
        {
            sampleRate = newRate;
            recalculate();
        }
    }

    void setParameters (float a, float d, float s, float r) noexcept
    {
        const float sLim = std::clamp (s, 0.0f, 1.0f);
        if (attack == a && decay == d && sustain == sLim && release == r)
            return;
        attack = a;
        decay = d;
        sustain = sLim;
        release = r;
        recalculate();
    }

    void noteOn() noexcept  { state = State::attack; }
    void noteOff() noexcept { if (state != State::idle) state = State::release; }
    void reset() noexcept   { state = State::idle; level = 0.0f; }
    bool isActive() const noexcept { return state != State::idle; }

    float getNextSample() noexcept
    {
        switch (state)
        {
            case State::idle:
                return 0.0f;
            case State::attack:
                level += attackInc;
                if (level >= 1.0f) { level = 1.0f; state = State::decay; }
                break;
            case State::decay:
                level = sustain + (level - sustain) * decayCoef;
                if (std::abs (level - sustain) <= kSilence) { level = sustain; state = State::sustain; }
                break;
            case State::sustain:
                level += (sustain - level) * sustainSmooth;
                break;
            case State::release:
                level *= releaseCoef;
                if (level <= kSilence) { level = 0.0f; state = State::idle; }
                break;
        }
        return level;
    }

private:
    enum class State { idle, attack, decay, sustain, release };
    static constexpr float kSilence = 0.0001f;

    void recalculate() noexcept
    {
        const double lnSil = std::log (static_cast<double> (kSilence));
        attackInc     = static_cast<float> (1.0 / (static_cast<double> (std::max (attack, 0.0005f)) * sampleRate));
        decayCoef     = static_cast<float> (std::exp (lnSil / (static_cast<double> (std::max (decay, 0.0005f)) * sampleRate)));
        releaseCoef   = static_cast<float> (std::exp (lnSil / (static_cast<double> (std::max (release, 0.0005f)) * sampleRate)));
        sustainSmooth = static_cast<float> (1.0 - std::exp (-1.0 / (0.005 * sampleRate)));
    }

    State  state = State::idle;
    double sampleRate = 44100.0;
    float  level = 0.0f;
    float  attack = 0.005f, decay = 0.4f, sustain = 1.0f, release = 0.3f;
    float  attackInc = 0.01f, decayCoef = 0.999f, releaseCoef = 0.999f, sustainSmooth = 0.01f;
};

class FMOscillator
{
public:
    static constexpr float kMaxModCycles      = 1.60f;   // ~10.05 rad a nivel 100 %
    static constexpr float kMaxFeedbackCycles = 0.45f;   // ~2.83 rad a feedback 100 %

    void prepare (double sr) noexcept
    {
        if (sr > 0.0)
            sampleRate = sr;

        getSinTable();
        onRampStep = static_cast<float> (1.0 / std::max (1.0, 0.005 * sampleRate));
        paramSmooth = static_cast<float> (1.0 - std::exp (-1.0 / (0.005 * sampleRate)));
        incControlCoef = static_cast<float> (1.0 - std::exp (-16.0 / (0.005 * sampleRate)));

        for (auto& o : ops)
            o.env.setSampleRate (sampleRate);

        reset();
    }

    void reset() noexcept
    {
        for (auto& o : ops)
        {
            o.phase = 0.0;
            o.incNow = 0.0f;
            o.incTarget = 0.0f;
            o.onGain = 0.0f;
            o.levelSm = 0.0f;
            o.fbPrev1 = 0.0f;
            o.fbPrev2 = 0.0f;
            o.env.reset();
        }
        fbSm = 0.0f;
        snapPending = true;
    }

    void startNote (const FMEngineParams& p, bool resetPhases, float randomPhase01 = 0.0f) noexcept
    {
        const bool wasInactive = ! isAnyEnvActive();

        for (int k = 0; k < kNumOperators; ++k)
        {
            const auto& opP = p.ops[(size_t) k];
            auto& op = ops[(size_t) k];

            if (resetPhases || wasInactive)
            {
                op.phase = resetPhases ? 0.0 : static_cast<double> (randomPhase01);
                op.fbPrev1 = 0.0f;
                op.fbPrev2 = 0.0f;
            }

            if (wasInactive)
            {
                op.onGain  = opP.on ? 1.0f : 0.0f;
                op.levelSm = opP.level;
            }

            op.env.setParameters (opP.a, opP.d, opP.s, opP.r);
            op.env.noteOn();
        }

        if (wasInactive)
            fbSm = p.feedback;

        snapPending = wasInactive;
    }

    void noteOff (bool allowTailOff) noexcept
    {
        if (allowTailOff)
        {
            for (auto& o : ops)
                o.env.noteOff();
        }
        else
        {
            reset();
        }
    }

    void syncEnvelopesFrom (const FMOscillator& other) noexcept
    {
        for (int k = 0; k < kNumOperators; ++k)
        {
            ops[(size_t) k].env     = other.ops[(size_t) k].env;
            ops[(size_t) k].onGain  = other.ops[(size_t) k].onGain;
            ops[(size_t) k].levelSm = other.ops[(size_t) k].levelSm;
        }
        fbSm = other.fbSm;
    }

    bool isActive (const FMEngineParams& p) const noexcept
    {
        const auto& algo = getFMAlgorithms()[(size_t) std::clamp (p.algo, 0, kNumAlgorithms - 1)];
        for (int k = 0; k < kNumOperators; ++k)
            if (algo.isCarrier[k] && ops[(size_t) k].env.isActive())
                return true;
        return false;
    }

    void updateControl (const FMEngineParams& p, double voiceFreqHz, int stepSamples) noexcept
    {
        const float stepCoef = (stepSamples == 16)
            ? incControlCoef
            : static_cast<float> (1.0 - std::exp (-static_cast<double> (stepSamples) / (0.005 * sampleRate)));

        for (int k = 0; k < kNumOperators; ++k)
        {
            const auto& opP = p.ops[(size_t) k];
            auto& op = ops[(size_t) k];

            op.env.setParameters (opP.a, opP.d, opP.s, opP.r);

            const double fineMul = std::exp2 (static_cast<double> (opP.fineCents) / 1200.0);
            double freqHz = 0.0;
            if (opP.fix)
                freqHz = static_cast<double> (opP.fixFreqHz) * fineMul;
            else
                freqHz = voiceFreqHz * static_cast<double> (coarseIndexToRatio (opP.coarse)) * fineMul;

            op.incTarget = static_cast<float> (std::clamp (freqHz / sampleRate, 0.0, 0.49));

            if (snapPending)
                op.incNow = op.incTarget;
            else
                op.incNow += (op.incTarget - op.incNow) * stepCoef;
        }

        snapPending = false;
    }

    float processSample (const FMEngineParams& p) noexcept
    {
        const auto& algo = getFMAlgorithms()[(size_t) std::clamp (p.algo, 0, kNumAlgorithms - 1)];
        const float carrierNorm = 1.0f / std::sqrt (static_cast<float> (std::max (1, algo.numCarriers)));

        fbSm += (p.feedback - fbSm) * paramSmooth;
        const float fbCycles = fbSm * fbSm * kMaxFeedbackCycles;

        float opOut[kNumOperators] {};
        float carrierSum = 0.0f;

        // Orden topologico: OP4 (3) -> OP3 (2) -> OP2 (1) -> OP1 (0)
        for (int k = kNumOperators - 1; k >= 0; --k)
        {
            const auto& opP = p.ops[(size_t) k];
            auto& op = ops[(size_t) k];

            const float envVal = op.env.getNextSample();

            const float targetOn = opP.on ? 1.0f : 0.0f;
            if (op.onGain < targetOn)
                op.onGain = std::min (targetOn, op.onGain + onRampStep);
            else if (op.onGain > targetOn)
                op.onGain = std::max (targetOn, op.onGain - onRampStep);

            op.levelSm += (opP.level - op.levelSm) * paramSmooth;

            if (op.onGain <= 1.0e-5f && ! opP.on)
            {
                opOut[k] = 0.0f;
                op.fbPrev1 = op.fbPrev2 = 0.0f;
                continue;
            }

            float modCycles = 0.0f;
            for (int src = k + 1; src < kNumOperators; ++src)
                if (algo.modulates[src][k])
                    modCycles += opOut[src];

            if (k == 3 && fbCycles > 1.0e-6f)
                modCycles += fbCycles * 0.5f * (op.fbPrev1 + op.fbPrev2);

            const float raw = fastSinCycles (static_cast<float> (op.phase) + modCycles);

            if (k == 3)
            {
                op.fbPrev2 = op.fbPrev1;
                op.fbPrev1 = raw * envVal * op.onGain;
            }

            const float amp = (op.levelSm * op.levelSm) * envVal * op.onGain;

            if (algo.isCarrier[k])
            {
                carrierSum += raw * amp;
                opOut[k] = 0.0f;
            }
            else
            {
                opOut[k] = raw * amp * kMaxModCycles;
            }

            op.phase += static_cast<double> (op.incNow);
            if (op.phase >= 1.0)
                op.phase -= std::floor (op.phase);
        }

        return carrierSum * carrierNorm;
    }

private:
    struct OpState
    {
        double phase = 0.0;
        float incNow = 0.0f;
        float incTarget = 0.0f;
        float onGain = 0.0f;
        float levelSm = 0.0f;
        float fbPrev1 = 0.0f;
        float fbPrev2 = 0.0f;
        OperatorEnv env;
    };

    bool isAnyEnvActive() const noexcept
    {
        for (const auto& o : ops)
            if (o.env.isActive())
                return true;
        return false;
    }

    double sampleRate = 44100.0;
    std::array<OpState, kNumOperators> ops;
    float fbSm = 0.0f;
    float onRampStep = 0.004f;
    float paramSmooth = 0.004f;
    float incControlCoef = 0.07f;
    bool  snapPending = true;
};
} // namespace fm_synth
