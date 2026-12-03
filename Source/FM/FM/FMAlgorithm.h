#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>

namespace fm_synth
{
inline constexpr int kNumOperators  = 4;
inline constexpr int kNumAlgorithms = 11;

struct FMAlgoDef
{
    const char* name;
    const char* shortDesc;
    bool isCarrier[kNumOperators];                 // true = contribuye a la salida
    int  numCarriers;
    bool modulates[kNumOperators][kNumOperators];  // [src][dst] (siempre src > dst: orden DAG 4->3->2->1)
    float nodeX[kNumOperators];                    // coordenadas normalizadas [0..1] para el diagrama
    float nodeY[kNumOperators];
};

inline const std::array<FMAlgoDef, kNumAlgorithms>& getFMAlgorithms()
{
    static const std::array<FMAlgoDef, kNumAlgorithms> algos = {{
        // 1: 4 -> 3 -> 2 -> 1 (Serie completa)
        {
            "1: 4>3>2>1", "1 CAR",
            { true, false, false, false }, 1,
            {
                { false, false, false, false },
                { true,  false, false, false },
                { false, true,  false, false },
                { false, false, true,  false }
            },
            { 0.84f, 0.61f, 0.39f, 0.16f },
            { 0.50f, 0.50f, 0.50f, 0.50f }
        },
        // 2: (4 + 3) -> 2 -> 1
        {
            "2: (4+3)>2>1", "1 CAR",
            { true, false, false, false }, 1,
            {
                { false, false, false, false },
                { true,  false, false, false },
                { false, true,  false, false },
                { false, true,  false, false }
            },
            { 0.82f, 0.50f, 0.18f, 0.18f },
            { 0.50f, 0.50f, 0.74f, 0.26f }
        },
        // 3: 4 -> 3 -> 1, 2 -> 1
        {
            "3: 4>3>1 + 2>1", "1 CAR",
            { true, false, false, false }, 1,
            {
                { false, false, false, false },
                { true,  false, false, false },
                { true,  false, false, false },
                { false, false, true,  false }
            },
            { 0.82f, 0.50f, 0.50f, 0.18f },
            { 0.50f, 0.74f, 0.26f, 0.26f }
        },
        // 4: 4 -> (3 + 2) -> 1 (Diamante)
        {
            "4: 4>(3+2)>1", "1 CAR",
            { true, false, false, false }, 1,
            {
                { false, false, false, false },
                { true,  false, false, false },
                { true,  false, false, false },
                { false, true,  true,  false }
            },
            { 0.82f, 0.50f, 0.50f, 0.18f },
            { 0.50f, 0.74f, 0.26f, 0.50f }
        },
        // 5: (4 + 3 + 2) -> 1 (3 moduladores paralelos)
        {
            "5: (4+3+2)>1", "1 CAR",
            { true, false, false, false }, 1,
            {
                { false, false, false, false },
                { true,  false, false, false },
                { true,  false, false, false },
                { true,  false, false, false }
            },
            { 0.74f, 0.26f, 0.26f, 0.26f },
            { 0.50f, 0.80f, 0.50f, 0.20f }
        },
        // 6: 4 -> 3, 2 -> 1 (Dos pares de 2 operadores)
        {
            "6: 4>3 + 2>1", "2 CAR",
            { true, false, true, false }, 2,
            {
                { false, false, false, false },
                { true,  false, false, false },
                { false, false, false, false },
                { false, false, true,  false }
            },
            { 0.70f, 0.30f, 0.70f, 0.30f },
            { 0.73f, 0.73f, 0.27f, 0.27f }
        },
        // 7: 4 -> 3 -> 2 + 1 (Pila de 3 + Carrier limpio)
        {
            "7: 4>3>2 + 1", "2 CAR",
            { true, true, false, false }, 2,
            {
                { false, false, false, false },
                { false, false, false, false },
                { false, true,  false, false },
                { false, false, true,  false }
            },
            { 0.80f, 0.80f, 0.50f, 0.20f },
            { 0.74f, 0.28f, 0.28f, 0.28f }
        },
        // 8: 4 -> (3 + 2 + 1) (Abanico 1 mod -> 3 carriers)
        {
            "8: 4>(3+2+1)", "3 CAR",
            { true, true, true, false }, 3,
            {
                { false, false, false, false },
                { false, false, false, false },
                { false, false, false, false },
                { true,  true,  true,  false }
            },
            { 0.74f, 0.74f, 0.74f, 0.24f },
            { 0.80f, 0.50f, 0.20f, 0.50f }
        },
        // 9: 4 -> (2 + 1) + 3
        {
            "9: 4>(2+1) + 3", "3 CAR",
            { true, true, true, false }, 3,
            {
                { false, false, false, false },
                { false, false, false, false },
                { false, false, false, false },
                { true,  true,  false, false }
            },
            { 0.74f, 0.74f, 0.74f, 0.26f },
            { 0.82f, 0.50f, 0.18f, 0.66f }
        },
        // 10: 4 + 3 + (2 -> 1)
        {
            "10: 4 + 3 + 2>1", "3 CAR",
            { true, false, true, true }, 3,
            {
                { false, false, false, false },
                { true,  false, false, false },
                { false, false, false, false },
                { false, false, false, false }
            },
            { 0.74f, 0.26f, 0.64f, 0.26f },
            { 0.74f, 0.74f, 0.24f, 0.24f }
        },
        // 11: 4 + 3 + 2 + 1 (Aditivo: 4 carriers)
        {
            "11: 4+3+2+1", "4 CAR",
            { true, true, true, true }, 4,
            {
                { false, false, false, false },
                { false, false, false, false },
                { false, false, false, false },
                { false, false, false, false }
            },
            { 0.84f, 0.61f, 0.39f, 0.16f },
            { 0.50f, 0.50f, 0.50f, 0.50f }
        }
    }};
    return algos;
}

inline juce::StringArray getFMAlgorithmNames()
{
    juce::StringArray names;
    for (const auto& a : getFMAlgorithms())
        names.add (a.name);
    return names;
}

inline float coarseIndexToRatio (int index) noexcept
{
    if (index <= 0)
        return 0.5f;
    return static_cast<float> (std::clamp (index, 1, 32));
}

inline juce::NormalisableRange<float> makeFineRange()
{
    return juce::NormalisableRange<float> (
        -1200.0f, 1200.0f,
        [] (float, float, float n)
        {
            const float u = 2.0f * std::clamp (n, 0.0f, 1.0f) - 1.0f;
            return 1200.0f * u * u * u;
        },
        [] (float, float, float v)
        {
            const float clamped = std::clamp (v, -1200.0f, 1200.0f);
            return 0.5f * (1.0f + std::cbrt (clamped / 1200.0f));
        });
}

inline juce::String formatCoarseOrHz (bool fix, float val)
{
    if (! fix)
    {
        const int idx = juce::roundToInt (val);
        return (idx <= 0) ? "x0.5" : ("x" + juce::String (idx));
    }
    if (val >= 1000.0f)
        return juce::String (val / 1000.0f, 2) + "k";
    if (val >= 100.0f)
        return juce::String (juce::roundToInt (val)) + "Hz";
    return juce::String (val, 1) + "Hz";
}

inline juce::String formatFineCents (float cents)
{
    const int c = juce::roundToInt (cents);
    if (c == 0)
        return "0c";
    return (c > 0 ? "+" : "") + juce::String (c) + "c";
}

struct FMOpParams
{
    bool  on        = true;
    int   coarse    = 1;
    float fineCents = 0.0f;
    bool  fix       = false;
    float fixFreqHz = 440.0f;
    float level     = 0.0f;
    float a         = 0.005f;
    float d         = 0.400f;
    float s         = 1.0f;
    float r         = 0.300f;
};

struct FMEngineParams
{
    int   algo     = 0;
    float feedback = 0.0f;
    std::array<FMOpParams, kNumOperators> ops;
};

struct FMOpParamPtrs
{
    std::atomic<float>* on      = nullptr;
    std::atomic<float>* coarse  = nullptr;
    std::atomic<float>* fine    = nullptr;
    std::atomic<float>* fix     = nullptr;
    std::atomic<float>* fixFreq = nullptr;
    std::atomic<float>* level   = nullptr;
    std::atomic<float>* a       = nullptr;
    std::atomic<float>* d       = nullptr;
    std::atomic<float>* s       = nullptr;
    std::atomic<float>* r       = nullptr;
};

struct FMUnitParamPtrs
{
    std::atomic<float>* algo     = nullptr;
    std::atomic<float>* feedback = nullptr;
    std::array<FMOpParamPtrs, kNumOperators> ops;

    void bind (juce::AudioProcessorValueTreeState& apvts, const juce::String& unitPrefix)
    {
        algo     = apvts.getRawParameterValue (unitPrefix + "fm_algo");
        feedback = apvts.getRawParameterValue (unitPrefix + "fm_fb");

        for (int k = 0; k < kNumOperators; ++k)
        {
            const juce::String opP = unitPrefix + "op" + juce::String (k + 1) + "_";
            auto& o = ops[(size_t) k];
            o.on      = apvts.getRawParameterValue (opP + "on");
            o.coarse  = apvts.getRawParameterValue (opP + "coarse");
            o.fine    = apvts.getRawParameterValue (opP + "fine");
            o.fix     = apvts.getRawParameterValue (opP + "fix");
            o.fixFreq = apvts.getRawParameterValue (opP + "fixfreq");
            o.level   = apvts.getRawParameterValue (opP + "level");
            o.a       = apvts.getRawParameterValue (opP + "a");
            o.d       = apvts.getRawParameterValue (opP + "d");
            o.s       = apvts.getRawParameterValue (opP + "s");
            o.r       = apvts.getRawParameterValue (opP + "r");
        }
    }

    FMEngineParams read() const noexcept
    {
        FMEngineParams p;
        if (algo != nullptr)
            p.algo = std::clamp ((int) algo->load (std::memory_order_relaxed), 0, kNumAlgorithms - 1);
        if (feedback != nullptr)
            p.feedback = std::clamp (feedback->load (std::memory_order_relaxed), 0.0f, 1.0f);

        for (int k = 0; k < kNumOperators; ++k)
        {
            const auto& ptr = ops[(size_t) k];
            auto& dst = p.ops[(size_t) k];
            if (ptr.on != nullptr)      dst.on        = ptr.on->load (std::memory_order_relaxed) > 0.5f;
            if (ptr.coarse != nullptr)  dst.coarse    = std::clamp ((int) ptr.coarse->load (std::memory_order_relaxed), 0, 32);
            if (ptr.fine != nullptr)    dst.fineCents = std::clamp (ptr.fine->load (std::memory_order_relaxed), -1200.0f, 1200.0f);
            if (ptr.fix != nullptr)     dst.fix       = ptr.fix->load (std::memory_order_relaxed) > 0.5f;
            if (ptr.fixFreq != nullptr) dst.fixFreqHz = std::clamp (ptr.fixFreq->load (std::memory_order_relaxed), 1.0f, 20000.0f);
            if (ptr.level != nullptr)   dst.level     = std::clamp (ptr.level->load (std::memory_order_relaxed), 0.0f, 1.0f);
            if (ptr.a != nullptr)       dst.a         = ptr.a->load (std::memory_order_relaxed);
            if (ptr.d != nullptr)       dst.d         = ptr.d->load (std::memory_order_relaxed);
            if (ptr.s != nullptr)       dst.s         = ptr.s->load (std::memory_order_relaxed);
            if (ptr.r != nullptr)       dst.r         = ptr.r->load (std::memory_order_relaxed);
        }
        return p;
    }
};
} // namespace fm_synth
