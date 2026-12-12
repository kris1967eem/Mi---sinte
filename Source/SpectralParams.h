#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "SpectralCore.h"

// Parametros APVTS del oscilador espectral. No dependen de la capa ni del slot:
// basta con pasar otro prefijo para reutilizarlos.
namespace spectral
{
inline void addParameters (juce::AudioProcessorValueTreeState::ParameterLayout& layout,
                           const juce::String& p, const juce::String& label)
{
    using namespace juce;

    auto add = [&] (const char* id, const char* name, float lo, float hi, float def)
    {
        layout.add (std::make_unique<AudioParameterFloat> (ParameterID { p + id, 1 }, label + name,
                                                           NormalisableRange<float> (lo, hi), def));
    };

    add ("sp_morph",  "SP Morph",    0.0f, 1.0f, 0.0f);
    add ("sp_tilt",   "SP Tilt",    -1.0f, 1.0f, 0.0f);
    add ("sp_fpos",   "SP Formant",  0.0f, 1.0f, 0.4f);
    add ("sp_famt",   "SP Form Amt", 0.0f, 1.0f, 0.0f);
    add ("sp_comb",   "SP Comb",    -1.0f, 1.0f, 0.0f);
    add ("sp_blur",   "SP Blur",     0.0f, 1.0f, 0.0f);
    add ("sp_shift",  "SP Shift",   -1.0f, 1.0f, 0.0f);
    add ("sp_phase",  "SP Phase",    0.0f, 1.0f, 0.0f);
    add ("sp_scan",   "SP Scan",     0.0f, 1.0f, 0.0f);
    layout.add (std::make_unique<AudioParameterBool> (ParameterID { p + "sp_audio", 1 }, label + "SP Audio", false));
}

struct UnitParamPtrs
{
    std::atomic<float>* morph = nullptr;
    std::atomic<float>* tilt = nullptr;
    std::atomic<float>* formPos = nullptr;
    std::atomic<float>* formAmt = nullptr;
    std::atomic<float>* comb = nullptr;
    std::atomic<float>* blur = nullptr;
    std::atomic<float>* shift = nullptr;
    std::atomic<float>* phase = nullptr;
    std::atomic<float>* scan = nullptr;
    std::atomic<float>* audio = nullptr;

    void bind (juce::AudioProcessorValueTreeState& s, const juce::String& p)
    {
        morph   = s.getRawParameterValue (p + "sp_morph");
        tilt    = s.getRawParameterValue (p + "sp_tilt");
        formPos = s.getRawParameterValue (p + "sp_fpos");
        formAmt = s.getRawParameterValue (p + "sp_famt");
        comb    = s.getRawParameterValue (p + "sp_comb");
        blur    = s.getRawParameterValue (p + "sp_blur");
        shift   = s.getRawParameterValue (p + "sp_shift");
        phase   = s.getRawParameterValue (p + "sp_phase");
        scan    = s.getRawParameterValue (p + "sp_scan");
        audio   = s.getRawParameterValue (p + "sp_audio");
    }

    Params read() const noexcept
    {
        Params r;
        if (morph == nullptr)
            return r;

        auto get = [] (const std::atomic<float>* a) { return a->load (std::memory_order_relaxed); };
        r.morph   = get (morph);
        r.tilt    = get (tilt);
        r.formPos = get (formPos);
        r.formAmt = get (formAmt);
        r.comb    = get (comb);
        r.blur    = get (blur);
        r.shift   = get (shift);
        r.phase   = get (phase);
        r.scan    = get (scan);
        r.audio   = get (audio) > 0.5f;
        return r;
    }
};
} // namespace spectral
