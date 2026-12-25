#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <algorithm>
#include <cmath>

// ============================================================================
//  ReverbParameters
//  IDs del APVTS, rangos, algoritmos y la estructura de parametros ya resueltos de la Reverb.
//  Solo cabecera.
// ============================================================================
enum class ReverbAlgo : int
{
    Room = 0,
    Hall,
    Chamber,
    Plate,
    Spring,
    Ambience,
    Cathedral,
    Gate,
    Shimmer,
    Clouds,
    Reverse
};
inline constexpr int kNumReverbAlgos = 11;

namespace ReverbParams
{
    // ---- IDs del APVTS (estables: no renombrar sin avisar) ----
    inline constexpr const char* kOn        = "reverb_on";
    inline constexpr const char* kAlgo      = "reverb_algo";
    inline constexpr const char* kPreDelay  = "reverb_predelay";
    inline constexpr const char* kDecay     = "reverb_decay";       // 0..1, se traduce a segundos segun el algoritmo
    inline constexpr const char* kDamping   = "reverb_damping";
    inline constexpr const char* kDiffusion = "reverb_diffusion";
    inline constexpr const char* kWidth     = "reverb_width";
    inline constexpr const char* kMix       = "reverb_mix";
    inline constexpr const char* kOutput    = "reverb_output";      // dB sobre la senal humeda

    inline constexpr const char* kGateThreshold = "reverb_gate_thresh";
    inline constexpr const char* kGateHold      = "reverb_gate_hold";
    inline constexpr const char* kGateRelease   = "reverb_gate_release";

    inline constexpr const char* kShimSize   = "reverb_shim_size";
    inline constexpr const char* kShimPitch  = "reverb_shim_pitch";
    inline constexpr const char* kShimCutoff = "reverb_shim_cutoff";
    inline constexpr const char* kShimReso   = "reverb_shim_reso";

    // Clouds (reverb granular): seccion GRAIN
    inline constexpr const char* kGrainSize    = "reverb_grain_size";      // ms
    inline constexpr const char* kGrainDist    = "reverb_grain_dist";      // separacion entre granos: 0 = nube densa, 1 = granos sueltos
    inline constexpr const char* kGrainPitch   = "reverb_grain_pitch";     // semitonos
    inline constexpr const char* kGrainPos     = "reverb_grain_pos";       // hasta donde atras en el tiempo se toman los granos
    inline constexpr const char* kGrainStretch = "reverb_grain_stretch";   // 0 = tiempo real ... 1 = congelado en un instante
    inline constexpr const char* kGrainScatter = "reverb_grain_scatter";   // azar de posicion, tono y panorama por grano
    inline constexpr const char* kGrainTail    = "reverb_grain_tail";      // 0 = solo granos ... 1 = todo a la cola de reverb
    inline constexpr const char* kGrainFreeze  = "reverb_grain_freeze";

    // Clouds: seccion FILTER (filtro + saturacion sobre la nube de granos)
    inline constexpr const char* kGFiltType   = "reverb_gfilt_type";
    inline constexpr const char* kGFiltCutoff = "reverb_gfilt_cutoff";
    inline constexpr const char* kGFiltReso   = "reverb_gfilt_reso";
    inline constexpr const char* kGFiltSat    = "reverb_gfilt_sat";

    inline juce::StringArray getAlgoNames()
    {
        return { "Room", "Hall", "Chamber", "Plate", "Spring", "Ambience", "Cathedral", "Gate", "Shimmer", "Clouds", "Reverse" };
    }

    inline juce::StringArray getGrainFilterNames()
    {
        return { "Low-pass 12", "Low-pass 24", "High-pass", "Band-pass", "Notch", "Comb" };
    }
    inline constexpr int kNumGrainFilters = 6;

    // Rango del tiempo de decaimiento (RT60, segundos) que recorre el knob DECAY en cada algoritmo
    struct DecayRange { float lo, hi; };

    inline DecayRange getDecayRange (ReverbAlgo a) noexcept
    {
        switch (a)
        {
            case ReverbAlgo::Room:      return { 0.15f, 5.0f };
            case ReverbAlgo::Hall:      return { 0.4f, 20.0f };
            case ReverbAlgo::Chamber:   return { 0.2f, 8.0f };
            case ReverbAlgo::Plate:     return { 0.2f, 15.0f };
            case ReverbAlgo::Spring:    return { 0.3f, 8.0f };
            case ReverbAlgo::Ambience:  return { 0.1f, 1.5f };
            case ReverbAlgo::Cathedral: return { 1.0f, 40.0f };
            case ReverbAlgo::Gate:      return { 0.3f, 4.0f };
            case ReverbAlgo::Shimmer:   return { 0.5f, 120.0f };
            case ReverbAlgo::Clouds:    return { 1.0f, 300.0f };
            case ReverbAlgo::Reverse:   return { 0.2f, 3.0f };
        }
        return { 0.2f, 10.0f };
    }

    // RT60 (segundos) para un valor normalizado del knob (escala logaritmica)
    inline float getDecaySeconds (ReverbAlgo a, float norm) noexcept
    {
        const auto r = getDecayRange (a);
        return r.lo * std::pow (r.hi / r.lo, std::clamp (norm, 0.0f, 1.0f));
    }

    inline void addReverbParameters (juce::AudioProcessorValueTreeState::ParameterLayout& layout)
    {
        using juce::ParameterID;
        auto range = [] (float lo, float hi, float centre = 0.0f)
        {
            juce::NormalisableRange<float> r (lo, hi);
            if (centre > lo && centre < hi)
                r.setSkewForCentre (centre);
            return r;
        };
        auto addFloat = [&layout] (const char* id, const char* name, juce::NormalisableRange<float> r, float def, const char* label)
        {
            layout.add (std::make_unique<juce::AudioParameterFloat> (ParameterID { id, 1 }, name, r, def,
                                                                     juce::AudioParameterFloatAttributes().withLabel (label)));
        };

        layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { kOn, 1 }, "Reverb On", false));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kAlgo, 1 }, "Reverb Algorithm",
                                                                  getAlgoNames(), (int) ReverbAlgo::Hall));

        addFloat (kPreDelay,  "Reverb Pre-Delay", range (0.0f, 250.0f, 50.0f), 20.0f, " ms");
        addFloat (kDecay,     "Reverb Decay",     range (0.0f, 1.0f), 0.5f, "");
        addFloat (kDamping,   "Reverb Damping",   range (0.0f, 1.0f), 0.5f, "");
        addFloat (kDiffusion, "Reverb Diffusion", range (0.0f, 1.0f), 0.7f, "");
        addFloat (kWidth,     "Reverb Width",     range (0.0f, 1.5f), 1.0f, "");
        addFloat (kMix,       "Reverb Mix",       range (0.0f, 1.0f), 0.3f, "");
        addFloat (kOutput,    "Reverb Output",    range (-12.0f, 12.0f), 0.0f, " dB");

        addFloat (kGateThreshold, "Reverb Gate Threshold", range (-60.0f, 0.0f), -30.0f, " dB");
        addFloat (kGateHold,      "Reverb Gate Hold",      range (0.0f, 500.0f, 100.0f), 120.0f, " ms");
        addFloat (kGateRelease,   "Reverb Gate Release",   range (5.0f, 1000.0f, 120.0f), 120.0f, " ms");

        addFloat (kShimSize,   "Shimmer Size",   range (0.0f, 1.0f), 0.6f, "");
        addFloat (kShimPitch,  "Shimmer Pitch",  juce::NormalisableRange<float> (-24.0f, 24.0f, 1.0f), 12.0f, " st");
        addFloat (kShimCutoff, "Shimmer Cutoff", range (200.0f, 20000.0f, 2000.0f), 5000.0f, " Hz");
        addFloat (kShimReso,   "Shimmer Reso",   range (0.0f, 1.0f), 0.25f, "");

        addFloat (kGrainSize,    "Grain Size",    range (10.0f, 1000.0f, 100.0f), 100.0f, " ms");
        addFloat (kGrainDist,    "Grain Distance", range (0.0f, 1.0f), 0.35f, "");
        addFloat (kGrainPitch,   "Grain Pitch",   range (-24.0f, 24.0f), 12.0f, " st");
        addFloat (kGrainPos,     "Grain Position", range (0.0f, 1.0f), 0.45f, "");
        addFloat (kGrainStretch, "Grain Stretch", range (0.0f, 1.0f), 0.0f, "");
        addFloat (kGrainScatter, "Grain Scatter", range (0.0f, 1.0f), 0.4f, "");
        addFloat (kGrainTail,    "Grain Tail",    range (0.0f, 1.0f), 0.5f, "");
        layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { kGrainFreeze, 1 }, "Grain Freeze", false));

        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kGFiltType, 1 }, "Grain Filter Type",
                                                                  getGrainFilterNames(), 0));
        addFloat (kGFiltCutoff, "Grain Filter Cutoff", range (40.0f, 20000.0f, 1500.0f), 14000.0f, " Hz");
        addFloat (kGFiltReso,   "Grain Filter Reso",   range (0.0f, 1.0f), 0.15f, "");
        addFloat (kGFiltSat,    "Grain Filter Drive",  range (0.0f, 1.0f), 0.0f, "");
    }
}

// Parametros de la Reverb ya resueltos para un bloque (los rellena el motor)
struct ReverbSettings
{
    ReverbAlgo algo = ReverbAlgo::Hall;

    float preDelayMs = 20.0f;
    float decayNorm  = 0.5f;      // 0..1
    float damping    = 0.5f;      // 0..1
    float diffusion  = 0.7f;      // 0..1
    float width      = 1.0f;      // 0..1.5
    float mix        = 0.3f;
    float outputDb   = 0.0f;

    float gateThresholdDb = -30.0f;
    float gateHoldMs      = 120.0f;
    float gateReleaseMs   = 120.0f;

    float shimSize   = 0.6f;
    float shimPitch  = 12.0f;     // semitonos
    float shimCutoff = 5000.0f;
    float shimReso   = 0.25f;

    // Clouds (granular)
    float grainSizeMs   = 100.0f;
    float grainDistance = 0.35f;
    float grainPitch    = 12.0f;     // semitonos
    float grainPosition = 0.45f;
    float grainStretch  = 0.0f;
    float grainScatter  = 0.4f;
    float grainTail     = 0.5f;
    bool  grainFreeze   = false;

    int   gfType   = 0;              // 0 LP12, 1 LP24, 2 HP, 3 BP, 4 Notch, 5 Comb
    float gfCutoff = 14000.0f;
    float gfReso   = 0.15f;
    float gfSat    = 0.0f;

    // RT60 efectivo (segundos) del algoritmo actual
    float getDecaySeconds() const noexcept { return ReverbParams::getDecaySeconds (algo, decayNorm); }
};
