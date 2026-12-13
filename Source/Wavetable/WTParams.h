#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <iterator>
#include "WTOscillator.h"

namespace wavetable
{

struct WarpModeSpec
{
    int mode;
    const char* paramName;
    const char* menuLabel;
    const char* shortLabel;
};

namespace detail
{
    inline constexpr WarpModeSpec kWarpModeTable[] =
    {
        { WTOscillator::WarpOff,               "Off",             "OFF",             "OFF"   },
        { WTOscillator::WarpBendPlus,          "Bend+",           "BEND+",           "BEND+" },
        { WTOscillator::WarpBendMinus,         "Bend-",           "BEND-",           "BEND-" },
        { WTOscillator::WarpSync,              "Sync",            "SYNC",            "SYNC"  },
        { WTOscillator::WarpSqueeze,           "Squeeze",         "SQUZ",            "SQUZ"  },
        { WTOscillator::WarpInharmonic,        "Inharmonic",      "INHARMONIC",      "INHAR" },
        { WTOscillator::WarpFreqShift,         "Freq Shift",      "FREQ SHIFT",      "F.SHF" },
        { WTOscillator::WarpFold,              "Fold",            "FOLD",            "FOLD"  },
        { WTOscillator::WarpMirror,            "Mirror",          "MIRROR",          "MIRR"  },
        { WTOscillator::WarpPhasePM,           "Phase PM",        "PHASE PM",        "PH.PM" },
        { WTOscillator::WarpVocal,             "Vocal",           "VOCAL",           "VOCAL" },
        { WTOscillator::WarpHarmonicKey,       "Harmonic Key",    "HARMONIC KEY",    "H.KEY" },
        { WTOscillator::WarpStackOctavePlus,   "Stack Octave+",   "STACK OCTAVE+",   "ST.O+" },
        { WTOscillator::WarpStackHarmonicPlus, "Stack Harmonic+", "STACK HARMONIC+", "ST.H+" },
        { WTOscillator::WarpComb3x,            "Comb 3x",         "COMB 3X",         "COMB3" },
        { WTOscillator::WarpSpirit,            "Spirit",          "SPIRIT",          "SPIRT" }
    };

    static_assert (std::size (kWarpModeTable) == static_cast<size_t> (WTOscillator::kNumWarpModes),
                   "kWarpModeTable must match WTOscillator::kNumWarpModes");
}

inline const auto& getWarpModeSpecs() noexcept
{
    return detail::kWarpModeTable;
}

inline const WarpModeSpec& getWarpModeSpec (int modeIndex) noexcept
{
    const int clamped = juce::jlimit (0, WTOscillator::kNumWarpModes - 1, modeIndex);
    return detail::kWarpModeTable[static_cast<size_t> (clamped)];
}

inline juce::StringArray getWarpModeParamNames()
{
    juce::StringArray names;
    for (const auto& spec : detail::kWarpModeTable)
        names.add (spec.paramName);
    return names;
}

inline void addParameters (juce::AudioProcessorValueTreeState::ParameterLayout& layout,
                           const juce::String& p,
                           const juce::String& label)
{
    using namespace juce;

    layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "wtPos", 1 },         label + "Position", NormalisableRange<float> (0.0f, 1.0f), 0.0f));
    layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "wtInterp", 1 },      label + "Interp", NormalisableRange<float> (0.0f, 1.0f), 1.0f));
    layout.add (std::make_unique<AudioParameterChoice> (ParameterID { p + "wtMorphMode", 1 },   label + "Morph", StringArray { "Time", "Spectral" }, 0));
    layout.add (std::make_unique<AudioParameterBool>   (ParameterID { p + "wtOneShot", 1 },     label + "One Shot", false));
    layout.add (std::make_unique<AudioParameterChoice> (ParameterID { p + "wtWarpMode", 1 },    label + "Warp Mode", getWarpModeParamNames(), 0));
    layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "wtWarpAmt", 1 },     label + "Warp", NormalisableRange<float> (0.0f, 1.0f), 0.0f));
    layout.add (std::make_unique<AudioParameterBool>   (ParameterID { p + "wtHighQuality", 1 }, label + "HQ", true));
}

} // namespace wavetable
