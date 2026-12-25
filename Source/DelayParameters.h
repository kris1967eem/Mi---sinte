#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>

enum class DelayMode : int
{
    Simple = 0,
    PingPong,
    Tape,
    Filter,
    Reverse,
    Granular,
    Tonal
};
inline constexpr int kNumDelayModes = 7;

enum class DelayFilterMode : int
{
    LowPass = 0,
    BandPass,
    HighPass
};
inline constexpr int kNumDelayFilterModes = 3;

enum class DelayModTarget : int
{
    // Globales
    TimeL = 0,
    TimeR,
    Feedback,
    Mix,
    // Simple
    SimpleStereoOffset,
    SimpleWidth,
    SimpleHighCut,
    SimpleLowCut,
    // Ping-Pong
    PingPongCrossFeedback,
    PingPongPanSpread,
    // Tape
    TapeDrive,
    TapeWowFlutter,
    TapeAge,
    // Filter
    FilterCutoff,
    FilterResonance,
    FilterLfoDepth,
    // Reverse
    ReverseCrossfadeSmoothness,
    ReverseForwardReverseMix,
    ReversePitch,
    // Granular
    GranularGrainSize,
    GranularDensity,
    GranularPitchShift,
    GranularSpray,
    // Tonal
    TonalNote,
    TonalResonance,
    TonalBright,
    TonalAmount,

    Count
};
inline constexpr int kNumDelayModTargets = (int) DelayModTarget::Count;

namespace DelayParams
{
    inline constexpr const char* kOn        = "delay_on";
    inline constexpr const char* kMode      = "delay_mode";
    inline constexpr const char* kLink      = "delay_link";
    inline constexpr const char* kSyncL     = "delay_sync_l";
    inline constexpr const char* kSyncR     = "delay_sync_r";
    inline constexpr const char* kDivL      = "delay_div_l";
    inline constexpr const char* kDivR      = "delay_div_r";
    inline constexpr const char* kModifierL = "delay_mod_l";
    inline constexpr const char* kModifierR = "delay_mod_r";
    inline constexpr const char* kTimeL     = "delay_time_l";
    inline constexpr const char* kTimeR     = "delay_time_r";
    inline constexpr const char* kFeedback  = "delay_feedback";
    inline constexpr const char* kMix       = "delay_mix";

    inline constexpr const char* kSimpleOffset = "delay_simple_offset";
    inline constexpr const char* kSimpleWidth  = "delay_simple_width";
    inline constexpr const char* kSimpleHiCut  = "delay_simple_hicut";
    inline constexpr const char* kSimpleLoCut  = "delay_simple_locut";

    inline constexpr const char* kPingPongCross   = "delay_pp_cross";
    inline constexpr const char* kPingPongSpread  = "delay_pp_spread";
    inline constexpr const char* kPingPongMonoSum = "delay_pp_monosum";

    inline constexpr const char* kTapeDrive = "delay_tape_drive";
    inline constexpr const char* kTapeWow   = "delay_tape_wow";
    inline constexpr const char* kTapeAge   = "delay_tape_age";

    inline constexpr const char* kFilterCutoff = "delay_filt_cutoff";
    inline constexpr const char* kFilterReso   = "delay_filt_reso";
    inline constexpr const char* kFilterMode   = "delay_filt_mode";
    inline constexpr const char* kFilterLfo    = "delay_filt_lfo";

    inline constexpr const char* kReverseSmooth = "delay_rev_smooth";
    inline constexpr const char* kReverseMix    = "delay_rev_mix";
    inline constexpr const char* kReversePitch  = "delay_rev_pitch";

    inline constexpr const char* kGranSize    = "delay_gran_size";
    inline constexpr const char* kGranDensity = "delay_gran_density";
    inline constexpr const char* kGranPitch   = "delay_gran_pitch";
    inline constexpr const char* kGranSpray   = "delay_gran_spray";

    inline constexpr const char* kTonalNote   = "delay_tonal_note";   // 23 = seguir la tecla
    inline constexpr const char* kTonalReso   = "delay_tonal_reso";
    inline constexpr const char* kTonalBright = "delay_tonal_bright";
    inline constexpr const char* kTonalAmount = "delay_tonal_amount";

    struct FloatParamInfo
    {
        const char* id;
        const char* name;
        float min;
        float max;
        float def;
        float centre;
        const char* label;
    };

    inline constexpr FloatParamInfo kDelayFloatParams[kNumDelayModTargets] =
    {
        // Globales
        { kTimeL,    "Delay Time L",        1.0f, 5000.0f,  300.0f,  70.7f, " ms" },
        { kTimeR,    "Delay Time R",        1.0f, 5000.0f,  300.0f,  70.7f, " ms" },
        { kFeedback, "Delay Feedback",      0.0f,    0.95f,   0.35f,  0.0f, "" },
        { kMix,      "Delay Mix",           0.0f,    1.0f,    0.3f,   0.0f, "" },

        // Simple
        { kSimpleOffset, "Simple Stereo Offset", -50.0f,   50.0f,     0.0f,    0.0f, " ms" },
        { kSimpleWidth,  "Simple Width",           0.0f,    2.0f,     1.0f,    0.0f, "" },
        { kSimpleHiCut,  "Simple High-Cut",      200.0f, 20000.0f, 20000.0f, 2000.0f, " Hz" },
        { kSimpleLoCut,  "Simple Low-Cut",        20.0f,  2000.0f,    20.0f,  200.0f, " Hz" },

        // Ping-Pong
        { kPingPongCross,  "Ping-Pong Cross-Feedback", 0.0f, 1.0f, 1.0f, 0.0f, "" },
        { kPingPongSpread, "Ping-Pong Pan Spread",     0.0f, 1.0f, 1.0f, 0.0f, "" },

        // Tape
        { kTapeDrive, "Tape Drive",         0.0f, 1.0f, 0.3f, 0.0f, "" },
        { kTapeWow,   "Tape Wow & Flutter", 0.0f, 1.0f, 0.2f, 0.0f, "" },
        { kTapeAge,   "Tape Age",           0.0f, 1.0f, 0.3f, 0.0f, "" },

        // Filter
        { kFilterCutoff, "Filter Cutoff",    20.0f, 20000.0f, 2000.0f, 1000.0f, " Hz" },
        { kFilterReso,   "Filter Resonance",  0.0f,     1.0f,    0.3f,    0.0f, "" },
        { kFilterLfo,    "Filter LFO Depth",  0.0f,     1.0f,    0.0f,    0.0f, "" },

        // Reverse
        { kReverseSmooth, "Reverse Crossfade Smoothness",   0.0f,  1.0f, 0.5f, 0.0f, "" },
        { kReverseMix,    "Reverse Fwd/Rev Mix",            0.0f,  1.0f, 1.0f, 0.0f, "" },
        { kReversePitch,  "Reverse Pitch",                -12.0f, 12.0f, 0.0f, 0.0f, " st" },

        // Granular
        { kGranSize,    "Grain Size",     10.0f, 500.0f, 100.0f,  80.0f, " ms" },
        { kGranDensity, "Grain Density",   1.0f,  80.0f,  20.0f,  15.0f, " /s" },
        { kGranPitch,   "Grain Pitch",   -12.0f,  12.0f,   0.0f,   0.0f, " st" },
        { kGranSpray,   "Grain Spray",     0.0f,   1.0f,   0.2f,   0.0f, "" },

        // Tonal
        { kTonalNote,   "Tonal Note",      23.0f, 96.0f, 23.0f, 0.0f, "" },
        { kTonalReso,   "Tonal Resonance",  0.0f,  1.0f,  0.8f, 0.0f, "" },
        { kTonalBright, "Tonal Brightness", 0.0f,  1.0f,  0.6f, 0.0f, "" },
        { kTonalAmount, "Tonal Amount",     0.0f,  1.0f,  0.8f, 0.0f, "" }
    };

    static_assert (kDelayFloatParams[kNumDelayModTargets - 1].id != nullptr,
                   "kDelayFloatParams debe tener una entrada por cada DelayModTarget");

    inline const FloatParamInfo& getInfo (DelayModTarget target) noexcept
    {
        return kDelayFloatParams[std::clamp ((int) target, 0, kNumDelayModTargets - 1)];
    }

    inline const char* getId (DelayModTarget target) noexcept
    {
        return getInfo (target).id;
    }

    inline juce::NormalisableRange<float> makeRange (const FloatParamInfo& info)
    {
        // Reverse Pitch por pasos exactos de 1 semitono
        const float step = (std::strcmp (info.id, kReversePitch) == 0 || std::strcmp (info.id, kTonalNote) == 0) ? 1.0f : 0.0f;
        juce::NormalisableRange<float> range (info.min, info.max, step);
        if (info.centre > info.min && info.centre < info.max)
            range.setSkewForCentre (info.centre);
        return range;
    }

    inline juce::StringArray getModeNames()       { return { "Simple", "Ping-Pong", "Tape", "Filter", "Reverse", "Granular", "Tonal" }; }
    inline juce::StringArray getDivisionNames()   { return { "1/1", "1/2", "3/8", "1/4", "3/16", "1/8", "1/16", "1/32" }; }
    inline juce::StringArray getModifierNames()   { return { "Normal", "Dotted", "Triplet" }; }
    inline juce::StringArray getFilterModeNames() { return { "LP", "BP", "HP" }; }

    inline void addDelayParameters (juce::AudioProcessorValueTreeState::ParameterLayout& layout)
    {
        using juce::ParameterID;

        layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { kOn, 1 }, "Delay On", false));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kMode, 1 }, "Delay Mode",
                                                                  getModeNames(), (int) DelayMode::Simple));
        layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { kLink, 1 }, "Delay Link", true));

        layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { kSyncL, 1 }, "Delay Sync L", false));
        layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { kSyncR, 1 }, "Delay Sync R", false));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kDivL, 1 }, "Delay Division L",
                                                                  getDivisionNames(), 3));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kDivR, 1 }, "Delay Division R",
                                                                  getDivisionNames(), 3));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kModifierL, 1 }, "Delay Modifier L",
                                                                  getModifierNames(), 0));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kModifierR, 1 }, "Delay Modifier R",
                                                                  getModifierNames(), 0));

        layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { kPingPongMonoSum, 1 },
                                                                "Ping-Pong Input Mono Sum", false));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kFilterMode, 1 }, "Filter Delay Mode",
                                                                  getFilterModeNames(), (int) DelayFilterMode::LowPass));

        for (int i = 0; i < kNumDelayModTargets; ++i)
        {
            const auto& info = kDelayFloatParams[i];
            layout.add (std::make_unique<juce::AudioParameterFloat> (
                ParameterID { info.id, 1 },
                info.name,
                makeRange (info),
                info.def,
                juce::AudioParameterFloatAttributes().withLabel (info.label)));
        }
    }
}

class DelayModOffsets
{
public:
    DelayModOffsets() noexcept { clear(); }

    void set (DelayModTarget target, float offset) noexcept
    {
        values[index (target)].store (offset, std::memory_order_relaxed);
    }

    float get (DelayModTarget target) const noexcept
    {
        return values[index (target)].load (std::memory_order_relaxed);
    }

    void clear() noexcept
    {
        for (auto& v : values)
            v.store (0.0f, std::memory_order_relaxed);
    }

    float apply (DelayModTarget target, float baseValue) const noexcept
    {
        const auto& info = DelayParams::getInfo (target);
        return std::clamp (baseValue + get (target), info.min, info.max);
    }

private:
    static size_t index (DelayModTarget t) noexcept
    {
        return (size_t) std::clamp ((int) t, 0, kNumDelayModTargets - 1);
    }

    std::array<std::atomic<float>, (size_t) kNumDelayModTargets> values;
};
