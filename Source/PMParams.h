#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "PMCore.h"

// Parametros APVTS del oscilador de modelado fisico. No dependen de la capa ni del
// slot: basta con pasar otro prefijo para reutilizarlos.
namespace pm
{
inline juce::StringArray getModelNames()   { return { "String", "Tube", "Bar", "Membrane", "Plate", "Bell",
                                                     "Marimba", "Vibraphone", "Xylophone", "Glockenspiel" }; }
inline juce::StringArray getExciterNames() { return { "Pluck", "Strike", "Bow", "Blow" }; }

inline void addParameters (juce::AudioProcessorValueTreeState::ParameterLayout& layout,
                           const juce::String& p, const juce::String& label)
{
    using namespace juce;
    const NormalisableRange<float> unit (0.0f, 1.0f);

    auto add = [&] (const char* id, const char* name, NormalisableRange<float> range, float def)
    {
        layout.add (std::make_unique<AudioParameterFloat> (ParameterID { p + id, 1 }, label + name, range, def));
    };

    layout.add (std::make_unique<AudioParameterChoice> (ParameterID { p + "pm_model", 1 },   label + "PM Model",   getModelNames(), 0));
    layout.add (std::make_unique<AudioParameterChoice> (ParameterID { p + "pm_exciter", 1 }, label + "PM Exciter", getExciterNames(), 0));

    add ("pm_pos",   "PM Position",  unit, 0.25f);
    add ("pm_hard",  "PM Hardness",  unit, 0.6f);
    add ("pm_force", "PM Force",     unit, 0.5f);
    add ("pm_noise", "PM Noise",     unit, 0.2f);
    add ("pm_decay", "PM Decay",     NormalisableRange<float> (0.05f, 30.0f, 0.0f, 0.35f), 3.0f);
    add ("pm_damp",  "PM Damping",   unit, 0.3f);
    add ("pm_stiff", "PM Stiffness", unit, 0.1f);
    add ("pm_body",  "PM Body",      unit, 0.0f);
}

struct UnitParamPtrs
{
    std::atomic<float>* model = nullptr;
    std::atomic<float>* exciter = nullptr;
    std::atomic<float>* position = nullptr;
    std::atomic<float>* hardness = nullptr;
    std::atomic<float>* force = nullptr;
    std::atomic<float>* noise = nullptr;
    std::atomic<float>* decay = nullptr;
    std::atomic<float>* damping = nullptr;
    std::atomic<float>* stiffness = nullptr;
    std::atomic<float>* body = nullptr;

    void bind (juce::AudioProcessorValueTreeState& s, const juce::String& p)
    {
        model     = s.getRawParameterValue (p + "pm_model");
        exciter   = s.getRawParameterValue (p + "pm_exciter");
        position  = s.getRawParameterValue (p + "pm_pos");
        hardness  = s.getRawParameterValue (p + "pm_hard");
        force     = s.getRawParameterValue (p + "pm_force");
        noise     = s.getRawParameterValue (p + "pm_noise");
        decay     = s.getRawParameterValue (p + "pm_decay");
        damping   = s.getRawParameterValue (p + "pm_damp");
        stiffness = s.getRawParameterValue (p + "pm_stiff");
        body      = s.getRawParameterValue (p + "pm_body");
    }

    Params read() const noexcept
    {
        Params r;
        if (model == nullptr)
            return r;

        auto get = [] (const std::atomic<float>* a) { return a->load (std::memory_order_relaxed); };
        r.model     = (int) get (model);
        r.exciter   = (int) get (exciter);
        r.position  = get (position);
        r.hardness  = get (hardness);
        r.force     = get (force);
        r.noise     = get (noise);
        r.decay     = get (decay);
        r.damping   = get (damping);
        r.stiffness = get (stiffness);
        r.body      = get (body);
        return r;
    }
};
} // namespace pm
