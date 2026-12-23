#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <algorithm>
#include <atomic>

#include "DistortionDsp.h"

// ============================================================================
//  DistortionParameters
//  IDs del APVTS, rangos y lectura de los parametros ya resueltos (distortion::Settings) del modulo DISTORTION.
//  Solo cabecera.
// ============================================================================
namespace DistortionParams
{
    // ---- IDs del APVTS (estables: no renombrar sin avisar) ----
    inline constexpr const char* kOn      = "dist_on";
    inline constexpr const char* kType    = "dist_type";
    inline constexpr const char* kQuality = "dist_quality";
    inline constexpr const char* kAuto    = "dist_auto";       // compensacion automatica de nivel
    inline constexpr const char* kDrive   = "dist_drive";
    inline constexpr const char* kBias    = "dist_bias";
    inline constexpr const char* kShape   = "dist_shape";
    inline constexpr const char* kTight   = "dist_tight";      // paso alto previo (Hz)
    inline constexpr const char* kTone    = "dist_tone";
    inline constexpr const char* kMix     = "dist_mix";
    inline constexpr const char* kOutput  = "dist_output";     // dB
    inline constexpr const char* kBits    = "dist_bits";       // Bitcrush
    inline constexpr const char* kRate    = "dist_rate";       // Bitcrush: factor de reduccion de frecuencia de muestreo
    inline constexpr const char* kVinylYear     = "dist_vinyl_year";
    inline constexpr const char* kVinylWear     = "dist_vinyl_wear";
    inline constexpr const char* kVinylMech     = "dist_vinyl_mech";
    inline constexpr const char* kVinylDust     = "dist_vinyl_dust";
    inline constexpr const char* kVinylScratch  = "dist_vinyl_scratch";
    inline constexpr const char* kVinylWarp     = "dist_vinyl_warp";
    inline constexpr const char* kVinylRpm      = "dist_vinyl_rpm";
    inline constexpr const char* kVinylSpinDown = "dist_vinyl_spindown";

    inline juce::StringArray getTypeNames()
    {
        return { "Tube", "Tape", "Soft Clip", "Overdrive", "Fuzz",
                 "Hard Clip", "Wavefold", "Rectifier", "Bitcrush", "Vinyl" };
    }

    inline juce::StringArray getVinylYearNames()
    {
        return { "1930", "1950", "1960", "1970", "1980", "2000" };
    }

    inline juce::StringArray getVinylRpmNames()
    {
        return { "33 RPM", "45 RPM", "78 RPM" };
    }

    inline juce::StringArray getQualityNames()
    {
        return { "Eco (1x)", "Normal (2x)", "High (4x)" };
    }

    inline void addDistortionParameters (juce::AudioProcessorValueTreeState::ParameterLayout& layout)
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

        layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { kOn, 1 }, "Distortion On", false));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kType, 1 }, "Distortion Type",
                                                                  getTypeNames(), (int) distortion::Type::Tube));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kQuality, 1 }, "Distortion Quality",
                                                                  getQualityNames(), (int) distortion::Quality::Normal));
        layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { kAuto, 1 }, "Distortion Auto Gain", true));

        addFloat (kDrive,  "Distortion Drive",  range (0.0f, 1.0f), 0.35f, "");
        addFloat (kBias,   "Distortion Bias",   range (-1.0f, 1.0f), 0.0f, "");
        addFloat (kShape,  "Distortion Shape",  range (0.0f, 1.0f), 0.5f, "");
        addFloat (kTight,  "Distortion Tight",  range (10.0f, 800.0f, 120.0f), 10.0f, " Hz");
        addFloat (kTone,   "Distortion Tone",   range (-1.0f, 1.0f), 0.0f, "");
        addFloat (kMix,    "Distortion Mix",    range (0.0f, 1.0f), 1.0f, "");
        addFloat (kOutput, "Distortion Output", range (-24.0f, 12.0f), 0.0f, " dB");

        addFloat (kBits, "Distortion Bits", juce::NormalisableRange<float> (1.0f, 16.0f, 1.0f), 8.0f, " bit");
        addFloat (kRate, "Distortion Rate", range (1.0f, 64.0f, 8.0f), 4.0f, " x");

        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kVinylYear, 1 }, "Vinyl Year", getVinylYearNames(), 3));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kVinylRpm, 1 },  "Vinyl RPM",  getVinylRpmNames(), 0));
        layout.add (std::make_unique<juce::AudioParameterBool>   (ParameterID { kVinylSpinDown, 1 }, "Vinyl Spin Down", false));

        addFloat (kVinylWear,    "Vinyl Wear",    range (0.0f, 1.0f), 0.25f, "");
        addFloat (kVinylMech,    "Vinyl Mech",    range (0.0f, 1.0f), 0.15f, "");
        addFloat (kVinylDust,    "Vinyl Dust",    range (0.0f, 1.0f), 0.20f, "");
        addFloat (kVinylScratch, "Vinyl Scratch", range (0.0f, 1.0f), 0.15f, "");
        addFloat (kVinylWarp,    "Vinyl Warp",    range (0.0f, 1.0f), 0.20f, "");
    }

    // Punteros a los valores atomicos del APVTS. Lo usan el motor (hilo de audio) y la interfaz (curva de transferencia).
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

            on = get (kOn);         type = get (kType);     quality = get (kQuality);  autoGain = get (kAuto);
            drive = get (kDrive);   bias = get (kBias);     shape = get (kShape);      tight = get (kTight);
            tone = get (kTone);     mix = get (kMix);       output = get (kOutput);
            bits = get (kBits);     rate = get (kRate);
            vinylYear = get (kVinylYear);         vinylWear = get (kVinylWear);
            vinylMech = get (kVinylMech);         vinylDust = get (kVinylDust);
            vinylScratch = get (kVinylScratch);   vinylWarp = get (kVinylWarp);
            vinylRpm = get (kVinylRpm);           vinylSpinDown = get (kVinylSpinDown);
        }

        distortion::Settings read() const noexcept
        {
            distortion::Settings s;
            s.on       = on->load() > 0.5f;
            s.type     = (distortion::Type) std::clamp ((int) type->load(), 0, distortion::kNumTypes - 1);
            s.quality  = (distortion::Quality) std::clamp ((int) quality->load(), 0, distortion::kNumQualities - 1);
            s.autoGain = autoGain->load() > 0.5f;
            s.drive    = std::clamp (drive->load(), 0.0f, 1.0f);
            s.bias     = std::clamp (bias->load(), -1.0f, 1.0f);
            s.shape    = std::clamp (shape->load(), 0.0f, 1.0f);
            s.tightHz  = std::clamp (tight->load(), 10.0f, 800.0f);
            s.tone     = std::clamp (tone->load(), -1.0f, 1.0f);
            s.mix      = std::clamp (mix->load(), 0.0f, 1.0f);
            s.outputDb = std::clamp (output->load(), -24.0f, 12.0f);
            s.bits     = std::clamp (bits->load(), 1.0f, 16.0f);
            s.rate     = std::clamp (rate->load(), 1.0f, 64.0f);
            s.vinylYear     = std::clamp ((int) vinylYear->load(), 0, 5);
            s.vinylWear     = std::clamp (vinylWear->load(), 0.0f, 1.0f);
            s.vinylMech     = std::clamp (vinylMech->load(), 0.0f, 1.0f);
            s.vinylDust     = std::clamp (vinylDust->load(), 0.0f, 1.0f);
            s.vinylScratch  = std::clamp (vinylScratch->load(), 0.0f, 1.0f);
            s.vinylWarp     = std::clamp (vinylWarp->load(), 0.0f, 1.0f);
            s.vinylRpm      = std::clamp ((int) vinylRpm->load(), 0, 2);
            s.vinylSpinDown = vinylSpinDown->load() > 0.5f;
            return s;
        }

        std::atomic<float>* on = nullptr;
        std::atomic<float>* type = nullptr;
        std::atomic<float>* quality = nullptr;
        std::atomic<float>* autoGain = nullptr;
        std::atomic<float>* drive = nullptr;
        std::atomic<float>* bias = nullptr;
        std::atomic<float>* shape = nullptr;
        std::atomic<float>* tight = nullptr;
        std::atomic<float>* tone = nullptr;
        std::atomic<float>* mix = nullptr;
        std::atomic<float>* output = nullptr;
        std::atomic<float>* bits = nullptr;
        std::atomic<float>* rate = nullptr;
        std::atomic<float>* vinylYear = nullptr;
        std::atomic<float>* vinylWear = nullptr;
        std::atomic<float>* vinylMech = nullptr;
        std::atomic<float>* vinylDust = nullptr;
        std::atomic<float>* vinylScratch = nullptr;
        std::atomic<float>* vinylWarp = nullptr;
        std::atomic<float>* vinylRpm = nullptr;
        std::atomic<float>* vinylSpinDown = nullptr;
    };
}
