#pragma once
#include <juce_core/juce_core.h>
#include <juce_graphics/juce_graphics.h>
#include <array>
#include <cstdint>

namespace arp_core
{
    inline constexpr int kNumArps         = 4;
    inline constexpr int kMaxSteps        = 64;
    inline constexpr int kMaxNotesPerStep = 8;
    inline constexpr int kNumPatternSlots = 8;
    inline constexpr int kMaxArpEvents    = 128;
    inline constexpr int kMaxHeldNotes    = 32;
    inline constexpr int kMaxClipNotes    = 1024;

    // 14 unidades de capa (2 x 7) + Noise (14) + Sampler (15)
    inline constexpr int kNoiseRouteIndex   = 14;
    inline constexpr int kSamplerRouteIndex = 15;
    inline constexpr int kNumRoutingUnits   = 16;

    enum class EngineMode : int
    {
        Arp = 0,
        Seq = 1
    };

    enum class PlayMode : int
    {
        Up = 0,
        Down,
        UpDown,
        OneShot,
        Random,
        Chord,
        Playback,
        AsPlayed,
        Converge,
        Diverge,
        PinkyUp,
        Count
    };

    enum class RateDiv : int
    {
        Half = 0,     // 1/2
        Quarter,      // 1/4
        Eighth,       // 1/8
        Sixteenth,    // 1/16
        ThirtySecond, // 1/32
        SixtyFourth,  // 1/64
        Count
    };

    enum class RateFeel : int
    {
        Normal = 0,
        Dotted,
        Triplet,
        Count
    };

    enum class ArpEventType : std::uint8_t
    {
        NoteOn = 0,
        NoteOff,
        Legato,
        AllNotesOff
    };

    // IDs estables listos para conectar a la futura Matriz de Modulacion (page == 4)
    enum class ArpModSource : std::uint8_t
    {
        Arp1Velo1 = 0, Arp1Velo2,
        Arp2Velo1,     Arp2Velo2,
        Arp3Velo1,     Arp3Velo2,
        Arp4Velo1,     Arp4Velo2,
        Count
    };

    struct ArpEvent
    {
        ArpEventType type         = ArpEventType::NoteOn;
        std::int32_t sampleOffset = 0;
        std::uint8_t noteNumber   = 60;
        std::uint8_t channel      = 1;
        float        velocity1    = 1.0f;   // 0..1 (dinamica principal + mod source)
        float        velocity2    = 0.5f;   // 0..1 (mod source secundaria)
        float        slideTimeSec = -1.0f;  // <0 = usar glide del oscilador, >=0 = override de slide
        std::uint8_t arpIndex     = 0;      // 0 = NONE (teclado), 1..4 = ARP 1..4
    };

    struct ArpModOutputs
    {
        float velo1 = 0.0f; // 0..1 suavizado (ideal para destinos globales)
        float velo2 = 0.0f; // 0..1 suavizado
    };

    struct ArpTransportInfo
    {
        double bpm          = 120.0;
        double ppqPosition  = 0.0;
        bool   hasPpq       = false;
        bool   isPlaying    = false;
        bool   isLooping    = false;
        double loopStartPpq = 0.0;
        double loopEndPpq   = 0.0;
    };

    inline juce::String arpPrefix (int arpIdx)
    {
        return "arp" + juce::String (juce::jlimit (0, kNumArps - 1, arpIdx) + 1) + "_";
    }

    inline juce::Colour arpColour (int arpIdx)
    {
        switch (juce::jlimit (0, kNumArps - 1, arpIdx))
        {
            case 0:  return juce::Colour (0xff36d8e6); // ARP 1 - Cian
            case 1:  return juce::Colour (0xfff5a623); // ARP 2 - Ambar
            case 2:  return juce::Colour (0xffe85ca8); // ARP 3 - Magenta
            default: return juce::Colour (0xff8be04e); // ARP 4 - Lima
        }
    }

    inline juce::StringArray getEngineModeNames()
    {
        return { "ARP", "SEQ" };
    }

    inline juce::StringArray getPlayModeNames()
    {
        return { "Up", "Down", "Up & Down", "1 Shot", "Random", "Chord",
                 "Playback", "As Played", "Converge", "Diverge", "Pinky Up" };
    }

    inline juce::StringArray getRateDivNames()
    {
        return { "1/2", "1/4", "1/8", "1/16", "1/32", "1/64" };
    }

    inline juce::StringArray getRateFeelNames()
    {
        return { "Normal", "Dotted", "Triplet" };
    }

    inline double stepLengthPpq (int divIdx, int feelIdx) noexcept
    {
        static constexpr double kBase[6] = { 2.0, 1.0, 0.5, 0.25, 0.125, 0.0625 };
        const int d = (divIdx < 0) ? 0 : (divIdx > 5 ? 5 : divIdx);
        double len = kBase[d];
        if (feelIdx == static_cast<int> (RateFeel::Dotted))       len *= 1.5;
        else if (feelIdx == static_cast<int> (RateFeel::Triplet)) len *= (2.0 / 3.0);
        return len;
    }
}