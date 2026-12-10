#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <algorithm>
#include <atomic>

// ============================================================================
//  RingModParameters
//  IDs del APVTS, rangos, modos y lectura de parametros del modulo RING MOD.
//  Solo cabecera.
// ============================================================================
enum class RingModMode : int
{
    ClassicRing = 0,
    DiodeRing,
    AmTremolo,
    FreqShifter,
    SelfRing,
    Wavefolder,
    LoFiCrush,
    PitchShifter
};
inline constexpr int kNumRingModModes = 8;

enum class RingModWave : int
{
    Sine = 0,
    Triangle,
    Saw,
    Square,
    Harmonic,
    SampleHold
};
inline constexpr int kNumRingModWaves = 6;

namespace RingModParams
{
    // ---- IDs del APVTS (estables) ----
    inline constexpr const char* kOn        = "ringmod_on";
    inline constexpr const char* kMode      = "ringmod_mode";
    inline constexpr const char* kSync      = "ringmod_sync";
    inline constexpr const char* kDiv       = "ringmod_div";
    inline constexpr const char* kKeyTrack  = "ringmod_keytrack";
    inline constexpr const char* kWave      = "ringmod_wave";
    inline constexpr const char* kInvert    = "ringmod_invert";

    inline constexpr const char* kFreq      = "ringmod_freq";
    inline constexpr const char* kRatio     = "ringmod_ratio";
    inline constexpr const char* kDepth     = "ringmod_depth";
    inline constexpr const char* kCharacter = "ringmod_char";
    inline constexpr const char* kSpread    = "ringmod_spread";
    inline constexpr const char* kLowCut    = "ringmod_locut";
    inline constexpr const char* kHighCut   = "ringmod_hicut";
    inline constexpr const char* kMix       = "ringmod_mix";
    inline constexpr const char* kOutput    = "ringmod_output";

    inline constexpr int kNumDivisions = 11;

    inline juce::StringArray getModeNames()
    {
        return {
            "Classic Ring", "Diode Ring", "AM Tremolo",
            "Freq Shifter", "Self-Ring", "Wavefolder",
            "Lo-Fi Crush", "Pitch Shifter"
        };
    }

    inline juce::StringArray getDivisionNames()
    {
        return { "4/1", "2/1", "1/1", "1/2", "1/4", "1/8", "1/16", "1/4T", "1/8T", "1/4D", "1/8D" };
    }

    inline juce::StringArray getWaveNames()
    {
        return { "Sine", "Triangle", "Saw", "Square", "Harmonic", "S&H Smooth" };
    }

    inline double getDivisionBeats (int division) noexcept
    {
        static constexpr double kBeats[kNumDivisions] =
        {
            16.0, 8.0, 4.0, 2.0, 1.0, 0.5, 0.25,
            2.0 / 3.0, 1.0 / 3.0, 1.5, 0.75
        };
        return kBeats[std::clamp (division, 0, kNumDivisions - 1)];
    }

    inline float getSyncedRateHz (int division, double bpm) noexcept
    {
        const double safeBpm = (bpm >= 1.0 && bpm <= 999.0) ? bpm : 120.0;
        const double beats = getDivisionBeats (division);
        const double hz = safeBpm / (60.0 * beats);
        return std::clamp (static_cast<float> (hz), 0.015f, 40.0f);
    }

    inline void addRingModParameters (juce::AudioProcessorValueTreeState::ParameterLayout& layout)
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
            layout.add (std::make_unique<juce::AudioParameterFloat> (
                ParameterID { id, 1 }, name, r, def,
                juce::AudioParameterFloatAttributes().withLabel (label)));
        };

        layout.add (std::make_unique<juce::AudioParameterBool>   (ParameterID { kOn, 1 },       "RingMod On", false));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kMode, 1 },     "RingMod Mode",
                                                                  getModeNames(), static_cast<int> (RingModMode::ClassicRing)));
        layout.add (std::make_unique<juce::AudioParameterBool>   (ParameterID { kSync, 1 },     "RingMod Tempo Sync", false));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kDiv, 1 },      "RingMod Sync Division",
                                                                  getDivisionNames(), 4)); // 1/4
        layout.add (std::make_unique<juce::AudioParameterBool>   (ParameterID { kKeyTrack, 1 }, "RingMod Key Track", false));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kWave, 1 },     "RingMod Carrier Wave",
                                                                  getWaveNames(), static_cast<int> (RingModWave::Sine)));
        layout.add (std::make_unique<juce::AudioParameterBool>   (ParameterID { kInvert, 1 },   "RingMod Invert", false));

        addFloat (kFreq,      "RingMod Frequency", range (0.2f, 4000.0f, 180.0f),   120.0f,   " Hz");
        addFloat (kRatio,     "RingMod Ratio",     range (0.25f, 8.0f, 1.0f),       1.0f,     " x");
        addFloat (kDepth,     "RingMod Depth",     range (0.0f, 1.0f),              1.0f,     "");
        addFloat (kCharacter, "RingMod Character", range (0.0f, 1.0f),              0.25f,    "");
        addFloat (kSpread,    "RingMod Stereo",    range (0.0f, 1.0f),              0.25f,    "");
        addFloat (kLowCut,    "RingMod Low-Cut",   range (20.0f, 1200.0f, 120.0f),  30.0f,    " Hz");
        addFloat (kHighCut,   "RingMod High-Cut",  range (1000.0f, 20000.0f, 6000.0f), 14000.0f, " Hz");
        addFloat (kMix,       "RingMod Mix",       range (0.0f, 1.0f),              0.50f,    "");
        addFloat (kOutput,    "RingMod Output",    range (-12.0f, 12.0f),           0.0f,     " dB");
    }

    struct Settings
    {
        bool        on       = false;
        RingModMode mode     = RingModMode::ClassicRing;
        bool        sync     = false;
        int         division = 4;
        bool        keyTrack = false;
        RingModWave wave     = RingModWave::Sine;
        bool        invert   = false;

        float freqHz    = 120.0f;
        float ratio     = 1.0f;
        float depth     = 1.0f;
        float character = 0.25f;
        float spread    = 0.25f;
        float lowCutHz  = 30.0f;
        float highCutHz = 14000.0f;
        float mix       = 0.50f;
        float outputDb  = 0.0f;
    };

    struct RawParams
    {
        explicit RawParams (juce::AudioProcessorValueTreeState& apvts)
        {
            auto get = [&apvts] (const char* id)
            {
                auto* p = apvts.getRawParameterValue (id);
                jassert (p != nullptr);
                return p;
            };

            on        = get (kOn);
            mode      = get (kMode);
            sync      = get (kSync);
            div       = get (kDiv);
            keyTrack  = get (kKeyTrack);
            wave      = get (kWave);
            invert    = get (kInvert);
            freq      = get (kFreq);
            ratio     = get (kRatio);
            depth     = get (kDepth);
            character = get (kCharacter);
            spread    = get (kSpread);
            lowCut    = get (kLowCut);
            highCut   = get (kHighCut);
            mix       = get (kMix);
            output    = get (kOutput);
        }

        Settings read() const noexcept
        {
            Settings s;
            s.on        = on->load (std::memory_order_relaxed) > 0.5f;
            s.mode      = static_cast<RingModMode> (std::clamp (static_cast<int> (mode->load (std::memory_order_relaxed)), 0, kNumRingModModes - 1));
            s.sync      = sync->load (std::memory_order_relaxed) > 0.5f;
            s.division  = std::clamp (static_cast<int> (div->load (std::memory_order_relaxed)), 0, kNumDivisions - 1);
            s.keyTrack  = keyTrack->load (std::memory_order_relaxed) > 0.5f;
            s.wave      = static_cast<RingModWave> (std::clamp (static_cast<int> (wave->load (std::memory_order_relaxed)), 0, kNumRingModWaves - 1));
            s.invert    = invert->load (std::memory_order_relaxed) > 0.5f;
            s.freqHz    = std::clamp (freq->load (std::memory_order_relaxed), 0.2f, 4000.0f);
            s.ratio     = std::clamp (ratio->load (std::memory_order_relaxed), 0.25f, 8.0f);
            s.depth     = std::clamp (depth->load (std::memory_order_relaxed), 0.0f, 1.0f);
            s.character = std::clamp (character->load (std::memory_order_relaxed), 0.0f, 1.0f);
            s.spread    = std::clamp (spread->load (std::memory_order_relaxed), 0.0f, 1.0f);
            s.lowCutHz  = std::clamp (lowCut->load (std::memory_order_relaxed), 20.0f, 1200.0f);
            s.highCutHz = std::clamp (highCut->load (std::memory_order_relaxed), 1000.0f, 20000.0f);
            s.mix       = std::clamp (mix->load (std::memory_order_relaxed), 0.0f, 1.0f);
            s.outputDb  = std::clamp (output->load (std::memory_order_relaxed), -12.0f, 12.0f);
            return s;
        }

        std::atomic<float>* on        = nullptr;
        std::atomic<float>* mode      = nullptr;
        std::atomic<float>* sync      = nullptr;
        std::atomic<float>* div       = nullptr;
        std::atomic<float>* keyTrack  = nullptr;
        std::atomic<float>* wave      = nullptr;
        std::atomic<float>* invert    = nullptr;
        std::atomic<float>* freq      = nullptr;
        std::atomic<float>* ratio     = nullptr;
        std::atomic<float>* depth     = nullptr;
        std::atomic<float>* character = nullptr;
        std::atomic<float>* spread    = nullptr;
        std::atomic<float>* lowCut    = nullptr;
        std::atomic<float>* highCut   = nullptr;
        std::atomic<float>* mix       = nullptr;
        std::atomic<float>* output    = nullptr;
    };
}
