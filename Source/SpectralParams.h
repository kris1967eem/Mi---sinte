#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "SpectralCore.h"
#include "SpectralResynth.h"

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

    // --- Modo RESYNTH (resintesis de una muestra) ---
    layout.add (std::make_unique<AudioParameterChoice> (ParameterID { p + "sp_mode", 1 }, label + "SP Mode",
                                                        StringArray { "Harmonic", "Resynth" }, 0));
    add ("sp_rpos",   "SP R Position", 0.0f, 1.0f, 0.0f);
    add ("sp_rspeed", "SP R Speed",   -1.0f, 1.0f, 0.5f);
    add ("sp_rcoh",   "SP R Coherence", 0.0f, 1.0f, 0.3f);
    add ("sp_rtilt",  "SP R Tilt",    -1.0f, 1.0f, 0.0f);
    add ("sp_rblur",  "SP R Blur",     0.0f, 1.0f, 0.0f);
    add ("sp_rshift", "SP R Shift",   -1.0f, 1.0f, 0.0f);
    StringArray filters;
    for (int i = 0; i < resynth::kNumFilterTypes; ++i)
        filters.add (resynth::filterNames()[i]);
    layout.add (std::make_unique<AudioParameterChoice> (ParameterID { p + "sp_ftype", 1 }, label + "SP Filter", filters, 0));
    add ("sp_fcut",   "SP Filter Cutoff", 0.0f, 1.0f, 1.0f);
    add ("sp_fwid",   "SP Filter Width",  0.0f, 1.0f, 0.3f);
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
    std::atomic<float>* mode = nullptr;
    std::atomic<float>* rpos = nullptr;
    std::atomic<float>* rspeed = nullptr;
    std::atomic<float>* rcoh = nullptr;
    std::atomic<float>* rtilt = nullptr;
    std::atomic<float>* rblur = nullptr;
    std::atomic<float>* rshift = nullptr;
    std::atomic<float>* ftype = nullptr;
    std::atomic<float>* fcut = nullptr;
    std::atomic<float>* fwid = nullptr;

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
        mode    = s.getRawParameterValue (p + "sp_mode");
        rpos    = s.getRawParameterValue (p + "sp_rpos");
        rspeed  = s.getRawParameterValue (p + "sp_rspeed");
        rcoh    = s.getRawParameterValue (p + "sp_rcoh");
        rtilt   = s.getRawParameterValue (p + "sp_rtilt");
        rblur   = s.getRawParameterValue (p + "sp_rblur");
        rshift  = s.getRawParameterValue (p + "sp_rshift");
        ftype   = s.getRawParameterValue (p + "sp_ftype");
        fcut    = s.getRawParameterValue (p + "sp_fcut");
        fwid    = s.getRawParameterValue (p + "sp_fwid");
    }

    bool isResynth() const noexcept { return mode != nullptr && mode->load (std::memory_order_relaxed) > 0.5f; }

    double readPos() const noexcept   { return rpos != nullptr ? (double) rpos->load (std::memory_order_relaxed) : 0.0; }
    double readSpeed() const noexcept { return rspeed != nullptr ? (double) rspeed->load (std::memory_order_relaxed) : 0.5; }

    resynth::Controls readControls() const noexcept
    {
        resynth::Controls c;
        if (rcoh == nullptr)
            return c;

        auto get = [] (const std::atomic<float>* a) { return a->load (std::memory_order_relaxed); };
        c.coherence  = get (rcoh);
        c.tilt       = get (rtilt);
        c.blur       = get (rblur);
        c.shift      = get (rshift);
        c.filterType = std::clamp ((int) get (ftype), 0, (int) resynth::kNumFilterTypes - 1);
        c.cutoff     = get (fcut);
        c.width      = get (fwid);
        return c;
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
