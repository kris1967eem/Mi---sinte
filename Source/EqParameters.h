#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <algorithm>
#include <array>
#include <atomic>

#include "EqDsp.h"

// ============================================================================
//  EqParameters
//  IDs del APVTS, rangos y lectura de los parametros del modulo EQUALIZER (eq::Settings). Solo cabecera.
//
//  Globales:  eq_on, eq_quality, eq_mix, eq_output
//  Por banda (1..8):  eq_bN_on, eq_bN_freq, eq_bN_gain, eq_bN_q, eq_bN_mode
//                     (gain y q solo en las bandas 2-7; eq_bN_slope solo en la 1 (Low Cut) y la 8 (High Cut))
// ============================================================================
namespace EqParams
{
    inline constexpr const char* kOn      = "eq_on";
    inline constexpr const char* kQuality = "eq_quality";
    inline constexpr const char* kMix     = "eq_mix";
    inline constexpr const char* kOutput  = "eq_output";

    // band: 0..7.  suffix: "on", "freq", "gain", "q", "mode", "slope"
    inline juce::String bandId (int band, const char* suffix)
    {
        return "eq_b" + juce::String (band + 1) + "_" + suffix;
    }

    inline const char* getBandName (int band) noexcept
    {
        static constexpr const char* names[eq::kNumBands] = { "LOW CUT", "LOW SHELF", "BELL 1", "BELL 2", "BELL 3", "BELL 4", "HIGH SHELF", "HIGH CUT" };
        return names[std::clamp (band, 0, eq::kNumBands - 1)];
    }

    inline const char* getBandShortName (int band) noexcept
    {
        static constexpr const char* names[eq::kNumBands] = { "LC", "LS", "B1", "B2", "B3", "B4", "HS", "HC" };
        return names[std::clamp (band, 0, eq::kNumBands - 1)];
    }

    inline juce::StringArray getQualityNames() { return { "Standard", "High (2x)" }; }
    inline juce::StringArray getModeNames()    { return { "Stereo", "Mid", "Side" }; }
    inline juce::StringArray getSlopeNames()   { return { "12 dB/oct", "24 dB/oct", "36 dB/oct", "48 dB/oct" }; }

    inline juce::StringArray getAllIds()
    {
        juce::StringArray ids { kOn, kQuality, kMix, kOutput };
        for (int b = 0; b < eq::kNumBands; ++b)
        {
            const auto kind = eq::bandKind (b);
            ids.add (bandId (b, "on"));
            ids.add (bandId (b, "freq"));
            if (eq::hasGain (kind))
            {
                ids.add (bandId (b, "gain"));
                ids.add (bandId (b, "q"));
            }
            else
            {
                ids.add (bandId (b, "slope"));
            }
            ids.add (bandId (b, "mode"));
        }
        return ids;
    }

    inline void addEqParameters (juce::AudioProcessorValueTreeState::ParameterLayout& layout)
    {
        using juce::ParameterID;

        auto skewed = [] (float lo, float hi, float centre)
        {
            juce::NormalisableRange<float> r (lo, hi);
            r.setSkewForCentre (centre);
            return r;
        };

        layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { kOn, 1 }, "EQ On", false));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kQuality, 1 }, "EQ Quality", getQualityNames(), 1));
        layout.add (std::make_unique<juce::AudioParameterFloat> (ParameterID { kMix, 1 }, "EQ Mix",
                                                                 juce::NormalisableRange<float> (0.0f, 1.0f), 1.0f));
        layout.add (std::make_unique<juce::AudioParameterFloat> (ParameterID { kOutput, 1 }, "EQ Output",
                                                                 juce::NormalisableRange<float> (-24.0f, 24.0f, 0.1f), 0.0f,
                                                                 juce::AudioParameterFloatAttributes().withLabel (" dB")));

        for (int b = 0; b < eq::kNumBands; ++b)
        {
            const auto kind = eq::bandKind (b);
            const juce::String n = "EQ Band " + juce::String (b + 1) + " ";
            const bool on = eq::hasGain (kind);   // Low Cut y High Cut nacen apagados

            layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { bandId (b, "on"), 1 }, n + "On", on));
            layout.add (std::make_unique<juce::AudioParameterFloat> (ParameterID { bandId (b, "freq"), 1 }, n + "Freq",
                                                                     skewed (20.0f, 20000.0f, 1000.0f), eq::defaultFreq (b),
                                                                     juce::AudioParameterFloatAttributes().withLabel (" Hz")));
            if (eq::hasGain (kind))
            {
                layout.add (std::make_unique<juce::AudioParameterFloat> (ParameterID { bandId (b, "gain"), 1 }, n + "Gain",
                                                                         juce::NormalisableRange<float> (-24.0f, 24.0f, 0.1f), 0.0f,
                                                                         juce::AudioParameterFloatAttributes().withLabel (" dB")));
                layout.add (std::make_unique<juce::AudioParameterFloat> (ParameterID { bandId (b, "q"), 1 }, n + "Q",
                                                                         skewed (0.1f, 18.0f, 1.0f), eq::defaultQ (b)));
            }
            else
            {
                layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { bandId (b, "slope"), 1 }, n + "Slope",
                                                                          getSlopeNames(), 0));
            }
            layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { bandId (b, "mode"), 1 }, n + "Channel",
                                                                      getModeNames(), 0));
        }
    }

    // Punteros a los valores atomicos del APVTS (motor en el hilo de audio e interfaz)
    struct RawParams
    {
        explicit RawParams (juce::AudioProcessorValueTreeState& apvts)
        {
            auto get = [&apvts] (const juce::String& id)
            {
                auto* p = apvts.getRawParameterValue (id);
                jassert (p != nullptr);
                return p;
            };

            on = get (kOn);  quality = get (kQuality);  mix = get (kMix);  output = get (kOutput);

            for (int b = 0; b < eq::kNumBands; ++b)
            {
                const auto i = (size_t) b;
                bandOn[i] = get (bandId (b, "on"));
                freq[i] = get (bandId (b, "freq"));
                mode[i] = get (bandId (b, "mode"));
                if (eq::hasGain (eq::bandKind (b)))
                {
                    gain[i] = get (bandId (b, "gain"));
                    q[i] = get (bandId (b, "q"));
                }
                else
                {
                    slope[i] = get (bandId (b, "slope"));
                }
            }
        }

        eq::Settings read() const noexcept
        {
            eq::Settings s;
            s.on = on->load() > 0.5f;
            s.quality = std::clamp ((int) quality->load(), 0, 1);
            s.mix = std::clamp (mix->load(), 0.0f, 1.0f);
            s.outputDb = std::clamp (output->load(), -24.0f, 24.0f);

            for (int b = 0; b < eq::kNumBands; ++b)
            {
                const auto i = (size_t) b;
                auto& d = s.bands[i];
                d.on = bandOn[i]->load() > 0.5f;
                d.freq = std::clamp (freq[i]->load(), 20.0f, 20000.0f);
                d.mode = std::clamp ((int) mode[i]->load(), 0, 2);
                if (gain[i] != nullptr)  d.gainDb = std::clamp (gain[i]->load(), -24.0f, 24.0f);
                if (q[i] != nullptr)     d.q = std::clamp (q[i]->load(), 0.1f, 18.0f);
                if (slope[i] != nullptr) d.slope = std::clamp ((int) slope[i]->load(), 0, 3);
            }
            return s;
        }

        std::atomic<float>* on = nullptr;
        std::atomic<float>* quality = nullptr;
        std::atomic<float>* mix = nullptr;
        std::atomic<float>* output = nullptr;
        std::array<std::atomic<float>*, eq::kNumBands> bandOn {}, freq {}, gain {}, q {}, mode {}, slope {};
    };
}
