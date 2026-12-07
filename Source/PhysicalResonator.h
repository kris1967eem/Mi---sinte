#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

// Per-voice modal resonator. No allocation, locks or parameter-tree access in the audio loop.
struct PhysicalResonatorParams
{
    std::atomic<float>* on = nullptr;
    std::atomic<float>* model = nullptr;       // 0 string, 1 plate, 2 membrane, 3 free modes
    std::atomic<float>* exciter = nullptr;     // 0 impulse, 1 pluck, 2 bow, 3 noise
    std::atomic<float>* pitch = nullptr;       // semitones
    std::atomic<float>* decay = nullptr;       // seconds
    std::atomic<float>* damping = nullptr;
    std::atomic<float>* material = nullptr;
    std::atomic<float>* stiffness = nullptr;
    std::atomic<float>* position = nullptr;
    std::atomic<float>* tension = nullptr;
    std::atomic<float>* feedback = nullptr;
    std::atomic<float>* mix = nullptr;
    std::array<std::atomic<float>*, 8> modeOn {};
    std::array<std::atomic<float>*, 8> modeFreq {};
    std::array<std::atomic<float>*, 8> modeAmp {};
    std::array<std::atomic<float>*, 8> modeDecay {};
};

class PhysicalResonator
{
public:
    static constexpr int kModes = 8;

    void prepare (double sr) noexcept
    {
        sampleRate = juce::jmax (8000.0, sr);
        reset();
    }

    void reset() noexcept
    {
        for (auto& m : modes)
            m = {};
        previousInputL = previousInputR = 0.0f;
        inputEnvelopeL = inputEnvelopeR = 0.0f;
        noiseState = 0x6d2b79f5u;
        controlCounter = 0;
        wasEnabled = false;
        lastExciter = -1;
        excitationTriggeredL = excitationTriggeredR = false;
        burstSamplesL = burstSamplesR = 0;
    }

    bool isActive() const noexcept
    {
        for (const auto& m : modes)
            if (std::abs (m.y1L) + std::abs (m.y2L)
                + std::abs (m.y1R) + std::abs (m.y2R) > 0.00004f)
                return true;
        return false;
    }

    void process (float& left, float& right, const PhysicalResonatorParams& p,
                  double midiNote) noexcept
    {
        if (p.on == nullptr || p.on->load (std::memory_order_relaxed) < 0.5f)
        {
            if (wasEnabled)
                reset();
            return;
        }

        const float mix = p.mix != nullptr ? p.mix->load (std::memory_order_relaxed) : 0.5f;
        if (mix <= 1.0e-5f)
        {
            if (wasEnabled)
                reset();
            return;
        }
        const int model = p.model != nullptr
            ? juce::jlimit (0, 3, (int) p.model->load (std::memory_order_relaxed)) : 0;
        const int exciter = p.exciter != nullptr
            ? juce::jlimit (0, 3, (int) p.exciter->load (std::memory_order_relaxed)) : 1;

        wasEnabled = true;
        if (exciter != lastExciter)
        {
            excitationTriggeredL = excitationTriggeredR = false;
            burstSamplesL = burstSamplesR = 0;
            controlCounter = 0; // refresh excitation gain immediately on mode changes
            lastExciter = exciter;
        }

        const float pitch = p.pitch != nullptr ? p.pitch->load (std::memory_order_relaxed) : 0.0f;
        const float globalDecay = p.decay != nullptr ? p.decay->load (std::memory_order_relaxed) : 2.0f;
        const float damping = p.damping != nullptr ? p.damping->load (std::memory_order_relaxed) : 0.25f;
        const float material = p.material != nullptr ? p.material->load (std::memory_order_relaxed) : 0.5f;
        const float stiffness = p.stiffness != nullptr ? p.stiffness->load (std::memory_order_relaxed) : 0.2f;
        const float position = p.position != nullptr ? p.position->load (std::memory_order_relaxed) : 0.25f;
        const float tension = p.tension != nullptr ? p.tension->load (std::memory_order_relaxed) : 0.5f;
        const float feedback = p.feedback != nullptr ? p.feedback->load (std::memory_order_relaxed) : 0.0f;

        const float dryL = left;
        const float dryR = right;
        const float excitationL = shapeExciter (dryL, previousInputL, inputEnvelopeL,
                                                excitationTriggeredL, burstSamplesL, exciter);
        const float excitationR = shapeExciter (dryR, previousInputR, inputEnvelopeR,
                                                excitationTriggeredR, burstSamplesR, exciter);
        previousInputL = dryL;
        previousInputR = dryR;

        static constexpr double stringRatios[kModes] =
            { 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0 };
        static constexpr double plateRatios[kModes] =
            { 1.0, 2.756, 5.404, 8.933, 9.667, 13.32, 16.71, 19.41 };
        static constexpr double membraneRatios[kModes] =
            { 1.0, 1.593, 2.135, 2.296, 2.653, 2.917, 3.155, 3.501 };

        const bool updateCoefficients = (controlCounter++ & 15u) == 0u;
        const double baseHz = updateCoefficients
            ? juce::jlimit (12.0, sampleRate * 0.40,
                440.0 * (0.5 + (double) tension)
                * std::exp2 ((midiNote - 69.0 + (double) pitch) / 12.0))
            : 0.0;

        float wetL = 0.0f;
        float wetR = 0.0f;
        float sumGainSq = 0.0f;

        for (int i = 0; i < kModes; ++i)
        {
            auto& m = modes[(size_t) i];

            if (updateCoefficients)
            {
                const bool enabled = model != 3
                    || (p.modeOn[(size_t) i] != nullptr
                        && p.modeOn[(size_t) i]->load (std::memory_order_relaxed) > 0.5f);

                if (! enabled)
                {
                    m.gain = 0.0f;
                    m.y1L = m.y2L = m.y1R = m.y2R = 0.0f;
                    continue;
                }

                double hz = baseHz;
                float amp = 1.0f;
                float decaySec = globalDecay;

                if (model == 3)
                {
                    hz = p.modeFreq[(size_t) i] != nullptr
                        ? p.modeFreq[(size_t) i]->load (std::memory_order_relaxed) : 440.0f;
                    amp = p.modeAmp[(size_t) i] != nullptr
                        ? p.modeAmp[(size_t) i]->load (std::memory_order_relaxed) : 0.0f;
                    decaySec = p.modeDecay[(size_t) i] != nullptr
                        ? p.modeDecay[(size_t) i]->load (std::memory_order_relaxed) : globalDecay;
                }
                else
                {
                    const double ratio = model == 0 ? stringRatios[i]
                                        : model == 1 ? plateRatios[i] : membraneRatios[i];
                    const double stiff = 1.0 + (double) stiffness * (double) i * (double) i * 0.018;
                    hz = baseHz * ratio * stiff;
                    const double modalTilt = std::pow (0.72 + (double) material * 0.45, i);
                    const double node = std::sin (juce::MathConstants<double>::pi
                                                  * (double) (i + 1) * (double) position);
                    amp = (float) (modalTilt * (0.25 + 0.75 * std::abs (node)));
                    if (model == 0)
                        amp *= (float) (1.0 / (1.0 + 0.12 * i));
                    decaySec = globalDecay * (1.0f - damping * (float) i * 0.075f);
                }

                hz = juce::jlimit (12.0, sampleRate * 0.40, hz);
                decaySec = juce::jlimit (0.025f, 30.0f,
                    decaySec * (0.55f + tension * 0.9f) * (1.0f + feedback * 1.5f));

                const double radius = std::exp (-6.90775527898 / (decaySec * sampleRate));
                const double omega = juce::MathConstants<double>::twoPi * hz / sampleRate;
                const float r = (float) juce::jlimit (0.0, 0.99997, radius);
                const float c1 = 2.0f * r * (float) std::cos (omega);
                const float c2 = -r * r;

                // Transient strikes use impulse-energy scaling; continuous exciters
                // use a unity-peak resonator gain to avoid runaway sustained feedback.
                const float sine = (float) std::sin (omega);
                const float exciteGain = (exciter == 0 || exciter == 1)
                    ? juce::jmax (1.0e-6f, sine)                  // transient impulse / pluck burst
                    : juce::jmax (1.0e-6f, 2.0f * (1.0f - r) * sine); // continuous bow / noise

                m.c1 = c1;
                m.c2 = c2;
                m.excite = exciteGain;
                m.gain = juce::jlimit (0.0f, 1.0f, amp);
            }

            if (m.gain <= 1.0e-8f)
                continue;

            const float yL = m.excite * excitationL + m.c1 * m.y1L + m.c2 * m.y2L;
            const float yR = m.excite * excitationR + m.c1 * m.y1R + m.c2 * m.y2R;
            m.y2L = m.y1L;
            m.y1L = flushDenormal (yL);
            m.y2R = m.y1R;
            m.y1R = flushDenormal (yR);

            wetL += yL * m.gain;
            wetR += yR * m.gain;
            sumGainSq += m.gain * m.gain;
        }

        // Keep the combined level stable when several modes are enabled.
        const float wetScale = 1.0f / std::sqrt (juce::jmax (1.0f, sumGainSq));
        wetL *= wetScale;
        wetR *= wetScale;

        left  = dryL + (wetL - dryL) * mix;
        right = dryR + (wetR - dryR) * mix;
    }

private:
    struct ModeState
    {
        float c1 = 0.0f, c2 = 0.0f, excite = 0.0f, gain = 0.0f;
        float y1L = 0.0f, y2L = 0.0f, y1R = 0.0f, y2R = 0.0f;
    };

    float nextNoise() noexcept
    {
        noiseState ^= noiseState << 13;
        noiseState ^= noiseState >> 17;
        noiseState ^= noiseState << 5;
        return (float) (noiseState & 0x00ffffffu) / 8388608.0f - 1.0f;
    }

    float shapeExciter (float x, float previous, float& envelope,
                        bool& triggered, int& burstSamples, int type) noexcept
    {
        const float magnitude = std::abs (x);
        const float attack = 1.0f - std::exp (-1.0f / (0.004f * (float) sampleRate));
        const float release = 1.0f - std::exp (-1.0f / (0.075f * (float) sampleRate));
        const float coef = magnitude > envelope ? attack : release;
        envelope += (magnitude - envelope) * coef;

        // Detect the first real peak of the incoming note. This avoids firing at
        // the first near-zero sample of a sine oscillator.
        const float previousMagnitude = std::abs (previous);
        const bool reachedFirstPeak = previousMagnitude > 1.0e-5f
                                   && magnitude < previousMagnitude
                                   && previousMagnitude > envelope * 0.65f;

        switch (type)
        {
            case 0: // IMPULSE: one broadband strike, then let the modal bank ring.
                if (! triggered && reachedFirstPeak)
                {
                    triggered = true;
                    return (previous < 0.0f ? -1.0f : 1.0f) * previousMagnitude * 0.85f;
                }
                return 0.0f;

            case 1: // PLUCK: short noise burst at the first peak, then free decay.
                if (! triggered && reachedFirstPeak)
                {
                    triggered = true;
                    burstSamples = juce::jmax (1, (int) (sampleRate * 0.001));
                }
                if (burstSamples > 0)
                {
                    --burstSamples;
                    return nextNoise() * juce::jmax (0.012f, envelope * 2.0f);
                }
                return 0.0f;

            case 2: // BOW: continuous friction excitation with restrained drive.
                return std::tanh (x * 5.0f) * 0.25f;

            case 3: // NOISE: continuous, amplitude-following noise excitation.
            default:
                return nextNoise() * envelope * 80.0f + x * 0.02f;
        }
    }

    static float flushDenormal (float x) noexcept
    {
        return std::abs (x) < 1.0e-20f ? 0.0f : x;
    }

    std::array<ModeState, kModes> modes {};
    double sampleRate = 44100.0;
    float previousInputL = 0.0f, previousInputR = 0.0f;
    float inputEnvelopeL = 0.0f, inputEnvelopeR = 0.0f;
    uint32_t noiseState = 0x6d2b79f5u;
    uint32_t controlCounter = 0;
    bool wasEnabled = false;
    int lastExciter = -1;
    bool excitationTriggeredL = false, excitationTriggeredR = false;
    int burstSamplesL = 0, burstSamplesR = 0;
};
