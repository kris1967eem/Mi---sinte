#pragma once
// ============================================================================
//  GranularParams.h  -  Parametros del oscilador granular (APVTS)
//  Los IDs salen de unitPrefix(capa, OscGRA) + sufijo:  a_gra_pos, b_gra_scan, ...
//  Los controles comunes (on, vol, oct, semi, fine, glide, filtro, ADSR...) ya los crea
//  ParamLayout.h para las cuatro familias de oscilador.
// ============================================================================
#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>
#include "GranularOscillator.h"
#include "GranularAnalysis.h"

namespace granular
{
    inline juce::StringArray getShapeNames() { return { "Hann", "Triangle", "Trapezoid" }; }
    inline juce::StringArray getDivNames()   { return { "1/1", "1/2", "1/4", "1/8", "1/16", "1/32",
                                                        "1/2T", "1/4T", "1/8T", "1/16T", "1/32T" }; }
    inline juce::StringArray getQuantNames() { return { "Off", "Octaves", "Oct+5th", "Pentatonic", "Pent Minor", "Major", "Minor",
                                                        "Dorian", "Phrygian", "Whole Tone", "Chromatic",
                                                        "Maj Chord", "Min Chord", "Maj7 Chord", "Min7 Chord" }; }
    inline juce::StringArray getModeNames()  { return { "Forward", "Backward", "One Shot", "Cycle", "Ping Pong" }; }
    inline juce::StringArray getLinkNames()  { return { "Free", "Pitch", "Tempo" }; }

    inline void addParameters (juce::AudioProcessorValueTreeState::ParameterLayout& layout,
                               const juce::String& p, const juce::String& label)
    {
        using namespace juce;

        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "pos", 1 },    label + "Position",    NormalisableRange<float> (0.0f, 1.0f), 0.3f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "scan", 1 },   label + "Scan Speed",  NormalisableRange<float> (-2.0f, 2.0f), 0.0f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "size", 1 },   label + "Grain Size",  NormalisableRange<float> (5.0f, 500.0f, 0.0f, 0.4f), 120.0f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "dens", 1 },   label + "Density",     NormalisableRange<float> (1.0f, 100.0f, 0.0f, 0.5f), 20.0f));
        layout.add (std::make_unique<AudioParameterBool>   (ParameterID { p + "sync", 1 },   label + "Tempo Sync",  false));
        layout.add (std::make_unique<AudioParameterChoice> (ParameterID { p + "div", 1 },    label + "Sync Division", getDivNames(), 4));
        layout.add (std::make_unique<AudioParameterChoice> (ParameterID { p + "shape", 1 },  label + "Grain Shape", getShapeNames(), 0));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "spray", 1 },  label + "Position Spray", NormalisableRange<float> (0.0f, 1.0f), 0.1f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "pspray", 1 }, label + "Pitch Spray", NormalisableRange<float> (0.0f, 1.0f), 0.0f));
        layout.add (std::make_unique<AudioParameterChoice> (ParameterID { p + "pquant", 1 }, label + "Pitch Quantize", getQuantNames(), 0));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "rev", 1 },    label + "Reverse Prob", NormalisableRange<float> (0.0f, 1.0f), 0.0f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "spread", 1 }, label + "Stereo Spread", NormalisableRange<float> (0.0f, 1.0f), 0.5f));
        layout.add (std::make_unique<AudioParameterBool>   (ParameterID { p + "keytrk", 1 }, label + "Key Track", true));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "jitter", 1 }, label + "Jitter", NormalisableRange<float> (0.0f, 1.0f), 0.0f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "gain", 1 },   label + "Sample Gain", NormalisableRange<float> (-36.0f, 36.0f, 0.1f), 0.0f));
        layout.add (std::make_unique<AudioParameterChoice> (ParameterID { p + "mode", 1 },   label + "Play Mode", getModeNames(), 0));
        layout.add (std::make_unique<AudioParameterChoice> (ParameterID { p + "link", 1 },   label + "Scan Link", getLinkNames(), 0));
    }

    struct GranularUnitParamPtrs
    {
        std::atomic<float>* pos = nullptr;
        std::atomic<float>* scan = nullptr;
        std::atomic<float>* size = nullptr;
        std::atomic<float>* dens = nullptr;
        std::atomic<float>* sync = nullptr;
        std::atomic<float>* div = nullptr;
        std::atomic<float>* shape = nullptr;
        std::atomic<float>* spray = nullptr;
        std::atomic<float>* pspray = nullptr;
        std::atomic<float>* pquant = nullptr;
        std::atomic<float>* rev = nullptr;
        std::atomic<float>* spread = nullptr;
        std::atomic<float>* keytrk = nullptr;
        std::atomic<float>* jitter = nullptr;
        std::atomic<float>* gain = nullptr;
        std::atomic<float>* mode = nullptr;
        std::atomic<float>* link = nullptr;

        void bind (juce::AudioProcessorValueTreeState& apvts, const juce::String& p)
        {
            pos    = apvts.getRawParameterValue (p + "pos");
            scan   = apvts.getRawParameterValue (p + "scan");
            size   = apvts.getRawParameterValue (p + "size");
            dens   = apvts.getRawParameterValue (p + "dens");
            sync   = apvts.getRawParameterValue (p + "sync");
            div    = apvts.getRawParameterValue (p + "div");
            shape  = apvts.getRawParameterValue (p + "shape");
            spray  = apvts.getRawParameterValue (p + "spray");
            pspray = apvts.getRawParameterValue (p + "pspray");
            pquant = apvts.getRawParameterValue (p + "pquant");
            rev    = apvts.getRawParameterValue (p + "rev");
            spread = apvts.getRawParameterValue (p + "spread");
            keytrk = apvts.getRawParameterValue (p + "keytrk");
            jitter = apvts.getRawParameterValue (p + "jitter");
            gain   = apvts.getRawParameterValue (p + "gain");
            mode   = apvts.getRawParameterValue (p + "mode");
            link   = apvts.getRawParameterValue (p + "link");
        }

        bool isBound() const { return pos != nullptr && keytrk != nullptr && jitter != nullptr && gain != nullptr && mode != nullptr && link != nullptr; }

        GranularParamValues read() const
        {
            GranularParamValues v;
            if (! isBound())
                return v;

            v.pos      = pos->load (std::memory_order_relaxed);
            v.scan     = scan->load (std::memory_order_relaxed);
            v.sizeMs   = size->load (std::memory_order_relaxed);
            v.densHz   = dens->load (std::memory_order_relaxed);
            v.sync     = sync->load (std::memory_order_relaxed) > 0.5f;
            v.div      = (int) div->load (std::memory_order_relaxed);
            v.shape    = (int) shape->load (std::memory_order_relaxed);
            v.spray    = spray->load (std::memory_order_relaxed);
            v.pspray   = pspray->load (std::memory_order_relaxed);
            v.quant    = (int) pquant->load (std::memory_order_relaxed);
            v.reverse  = rev->load (std::memory_order_relaxed);
            v.spread   = spread->load (std::memory_order_relaxed);
            v.keyTrack = keytrk->load (std::memory_order_relaxed) > 0.5f;
            v.jitter   = jitter->load (std::memory_order_relaxed);
            v.gainDb   = gain->load (std::memory_order_relaxed);
            v.mode     = (int) mode->load (std::memory_order_relaxed);
            v.link     = (int) link->load (std::memory_order_relaxed);
            return v;
        }
    };
}
