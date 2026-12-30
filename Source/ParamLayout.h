#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "DiffraktParams.h"
#include "DelayParameters.h"
#include "ReverbParameters.h"
#include "DistortionParameters.h"
#include "EqParameters.h"
#include "ChorusParameters.h"
#include "PhaserParameters.h"
#include "FlangerParameters.h"
#include "RingModParameters.h"
#include "CompressorParameters.h"
#include "StutterParameters.h"
#include "FxSequencer.h"
#include "MsegEngine.h"
#include "FM/FMAlgorithm.h"
#include "GranularParams.h"
#include "SpectralParams.h"
#include "FrakmentsParams.h"
#include "KloudsParams.h"
#include "Wavetable/WTParams.h"
#include "SynthVoice.h"
#include "Arp/ArpParameters.h"

namespace diffrakt_layout
{
    inline juce::AudioProcessorValueTreeState::ParameterLayout createLayout()
    {
        using namespace juce;
        AudioProcessorValueTreeState::ParameterLayout layout;

        auto timeRange = [] (float maxSeconds) { return NormalisableRange<float> (0.001f, maxSeconds, 0.0f, 0.3f); };
        const auto filterModes = diffrakt::getFilterModeNames();

        // 1. Globales
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "volume", 1 },    "Output Volume", NormalisableRange<float> (0.0f, 1.0f), 0.7f));
        layout.add (std::make_unique<AudioParameterBool>   (ParameterID { "softClip", 1 },  "Soft Limiter", true));
        layout.add (std::make_unique<AudioParameterChoice> (ParameterID { "polyphony", 1 }, "Max Voices", StringArray { "4", "8", "12", "16" }, 3));
        layout.add (std::make_unique<AudioParameterInt>    (ParameterID { "pbRange", 1 },   "PB Range", 1, 24, 2));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "bpm", 1 },       "BPM", NormalisableRange<float> (20.0f, 300.0f, 1.0f), 120.0f));

        // 2. Motores independientes (Capas A/B x VA/WT/FM/GRA/SP/FRK/KLD)
        for (int layer = 0; layer < diffrakt::kNumLayers; ++layer)
        {
            for (int osc = 0; osc < diffrakt::kNumOscKinds; ++osc)
            {
                const String p = diffrakt::unitPrefix (layer, osc);
                const String label = diffrakt::unitDisplayName (layer, osc) + " ";
                const bool defaultOn = (layer == 0 && osc == diffrakt::OscVA);

                layout.add (std::make_unique<AudioParameterBool>  (ParameterID { p + "on", 1 }, label + "On", defaultOn));
                layout.add (std::make_unique<AudioParameterFloat> (ParameterID { p + "vol", 1 }, label + "Vol", NormalisableRange<float> (0.0f, 1.0f), 0.8f));
                layout.add (std::make_unique<AudioParameterFloat> (ParameterID { p + "pan", 1 }, label + "Pan", NormalisableRange<float> (-1.0f, 1.0f), 0.0f));
                layout.add (std::make_unique<AudioParameterBool>  (ParameterID { p + "reset", 1 }, label + "Reset", false));

                layout.add (std::make_unique<AudioParameterInt>   (ParameterID { p + "oct", 1 },   label + "Oct", -4, 4, 0));
                layout.add (std::make_unique<AudioParameterInt>   (ParameterID { p + "semi", 1 },  label + "Semi", -12, 12, 0));
                layout.add (std::make_unique<AudioParameterFloat> (ParameterID { p + "fine", 1 },  label + "Fine", NormalisableRange<float> (-100.0f, 100.0f, 1.0f), 0.0f));
                layout.add (std::make_unique<AudioParameterFloat> (ParameterID { p + "drift", 1 }, label + "Drift", NormalisableRange<float> (0.0f, 1.0f), 0.0f));
                layout.add (std::make_unique<AudioParameterFloat> (ParameterID { p + "glide", 1 }, label + "Glide", NormalisableRange<float> (0.0f, 5.0f, 0.0f, 0.5f), 0.0f));

                layout.add (std::make_unique<AudioParameterInt>    (ParameterID { p + "unison", 1 },  label + "Voices", 1, 16, 1));
                layout.add (std::make_unique<AudioParameterChoice> (ParameterID { p + "umode", 1 },   label + "Mode", StringArray { "Normal", "Octavas", "Quinta", "Mayor", "Menor", "Mayor 7", "Menor 7", "Sub", "Swarm", "Chord" }, 0));
                layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "udetune", 1 }, label + "Detune", NormalisableRange<float> (0.0f, 1200.0f, 0.0f, 0.3f), 25.0f));
                layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "ustereo", 1 }, label + "Spread", NormalisableRange<float> (0.0f, 1.0f), 0.7f));
                layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "uharm", 1 },   label + "Tilt", NormalisableRange<float> (0.0f, 1.0f), 0.5f));


                layout.add (std::make_unique<AudioParameterChoice> (ParameterID { p + "ftype", 1 },     label + "Filter", filterModes, 0));
                layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "cutoff", 1 },    label + "Cutoff", NormalisableRange<float> (20.0f, 20000.0f, 0.0f, 0.3f), 20000.0f));
                layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "resonance", 1 }, label + "Reso", NormalisableRange<float> (0.0f, 1.0f), 0.1f));
                layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "envamt", 1 },    label + "Env Amt", NormalisableRange<float> (-1.0f, 1.0f), 0.0f));
                layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "keytrack", 1 },  label + "Key Track", NormalisableRange<float> (0.0f, 1.0f), 0.0f));
                layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "drive", 1 },     label + "Filter Drive", NormalisableRange<float> (0.0f, 24.0f), 0.0f));
                layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "cf_morph", 1 },  label + "Filter Morph", NormalisableRange<float> (0.0f, 1.0f), 0.0f));
                layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "fx_mix", 1 },    label + "FX Mix", NormalisableRange<float> (0.0f, 1.0f), 1.0f));

                for (int fx = 0; fx < 10; ++fx)
                    layout.add (std::make_unique<AudioParameterBool> (ParameterID { p + "fx" + String (fx), 1 }, label + "FX " + String (fx + 1), false));
                for (int fx = 0; fx < 10; ++fx)
                    layout.add (std::make_unique<AudioParameterFloat> (ParameterID { p + "fxmix" + String (fx), 1 }, label + "FX " + String (fx + 1) + " Mix", NormalisableRange<float> (0.0f, 1.0f), 1.0f));
                for (int arp = 1; arp <= 4; ++arp)
                    layout.add (std::make_unique<AudioParameterBool> (ParameterID { p + "arp" + String (arp), 1 }, label + "ARP " + String (arp), false));

                layout.add (std::make_unique<AudioParameterFloat> (ParameterID { p + "attack", 1 },  label + "Attack",  timeRange (10.0f), 0.01f));
                layout.add (std::make_unique<AudioParameterFloat> (ParameterID { p + "decay", 1 },   label + "Decay",   timeRange (10.0f), 0.3f));
                layout.add (std::make_unique<AudioParameterFloat> (ParameterID { p + "sustain", 1 }, label + "Sustain", NormalisableRange<float> (0.0f, 1.0f), 0.7f));
                layout.add (std::make_unique<AudioParameterFloat> (ParameterID { p + "release", 1 }, label + "Release", timeRange (15.0f), 0.3f));

                layout.add (std::make_unique<AudioParameterFloat> (ParameterID { p + "fattack", 1 },  label + "F Attack",  timeRange (10.0f), 0.01f));
                layout.add (std::make_unique<AudioParameterFloat> (ParameterID { p + "fdecay", 1 },   label + "F Decay",   timeRange (10.0f), 0.3f));
                layout.add (std::make_unique<AudioParameterFloat> (ParameterID { p + "fsustain", 1 }, label + "F Sustain", NormalisableRange<float> (0.0f, 1.0f), 1.0f));
                layout.add (std::make_unique<AudioParameterFloat> (ParameterID { p + "frelease", 1 }, label + "F Release", timeRange (15.0f), 0.3f));

                if (osc == diffrakt::OscVA)
                {
                    layout.add (std::make_unique<AudioParameterChoice> (ParameterID { p + "wave", 1 },     label + "Wave", StringArray { "Seno", "Triangulo", "Sierra", "Cuadrada" }, 2));
                    layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "pw", 1 },       label + "PW", NormalisableRange<float> (0.05f, 0.95f), 0.5f));
                    layout.add (std::make_unique<AudioParameterBool>   (ParameterID { p + "oscsync", 1 },  label + "Sync", false));
                    layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "syncfreq", 1 }, label + "Sync Freq", NormalisableRange<float> (0.0f, 36.0f, 1.0f), 0.0f));
                }
                else if (osc == diffrakt::OscWT)
                {
                    wavetable::addParameters (layout, p, label);
                }
                else if (osc == diffrakt::OscFM)
                {
                    layout.add (std::make_unique<AudioParameterChoice> (ParameterID { p + "fm_algo", 1 }, label + "FM Algo", fm_synth::getFMAlgorithmNames(), 0));
                    layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "fm_fb", 1 },   label + "FM Feedback", NormalisableRange<float> (0.0f, 1.0f), 0.0f));

                    const auto fineRange = fm_synth::makeFineRange();
                    for (int op = 0; op < fm_synth::kNumOperators; ++op)
                    {
                        const String opP = p + "op" + String (op + 1) + "_";
                        const String opL = label + "OP" + String (op + 1) + " ";

                        layout.add (std::make_unique<AudioParameterBool>  (ParameterID { opP + "on", 1 },      opL + "On", true));
                        layout.add (std::make_unique<AudioParameterInt>   (ParameterID { opP + "coarse", 1 },  opL + "Coarse", 0, 32, 1));
                        layout.add (std::make_unique<AudioParameterFloat> (ParameterID { opP + "fine", 1 },    opL + "Fine", fineRange, 0.0f));
                        layout.add (std::make_unique<AudioParameterBool>  (ParameterID { opP + "fix", 1 },     opL + "Fix", false));
                        layout.add (std::make_unique<AudioParameterFloat> (ParameterID { opP + "fixfreq", 1 }, opL + "Fix Freq", NormalisableRange<float> (1.0f, 20000.0f, 0.0f, 0.25f), 440.0f));
                        layout.add (std::make_unique<AudioParameterFloat> (ParameterID { opP + "level", 1 },   opL + "Level", NormalisableRange<float> (0.0f, 1.0f), op == 0 ? 1.0f : 0.0f));

                        layout.add (std::make_unique<AudioParameterFloat> (ParameterID { opP + "a", 1 }, opL + "Attack",  timeRange (10.0f), 0.005f));
                        layout.add (std::make_unique<AudioParameterFloat> (ParameterID { opP + "d", 1 }, opL + "Decay",   timeRange (10.0f), 0.400f));
                        layout.add (std::make_unique<AudioParameterFloat> (ParameterID { opP + "s", 1 }, opL + "Sustain", NormalisableRange<float> (0.0f, 1.0f), 1.0f));
                        layout.add (std::make_unique<AudioParameterFloat> (ParameterID { opP + "r", 1 }, opL + "Release", timeRange (15.0f), 0.300f));
                    }
                }
                else if (osc == diffrakt::OscGRA) { granular::addParameters (layout, p, label); }
                else if (osc == diffrakt::OscSP)  { spectral::addParameters (layout, p, label); }
                else if (osc == diffrakt::OscFRK) { frakments::addParameters (layout, p, label); }
                else if (osc == diffrakt::OscKLD) { klouds::addParameters (layout, p, label); }
            }
        }


        // 3. NOISE
        layout.add (std::make_unique<AudioParameterBool>   (ParameterID { "noise_on", 1 },        "Noise On", false));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_vol", 1 },       "Noise Vol", NormalisableRange<float> (0.0f, 1.0f), 0.7f));
        layout.add (std::make_unique<AudioParameterFloat> (ParameterID { "noise_pan", 1 }, "Noise Pan", NormalisableRange<float> (-1.0f, 1.0f), 0.0f));
        layout.add (std::make_unique<AudioParameterChoice> (ParameterID { "noise_type", 1 },      "Noise Type", StringArray { "White", "Pink", "Brown", "Blue", "Vinyl", "S&H" }, 0));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_lp", 1 },        "Noise LP", NormalisableRange<float> (200.0f, 20000.0f, 0.0f, 0.3f), 20000.0f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_hp", 1 },        "Noise HP", NormalisableRange<float> (20.0f, 5000.0f, 0.0f, 0.3f), 20.0f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_width", 1 },     "Noise Width", NormalisableRange<float> (0.0f, 1.0f), 1.0f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_rate", 1 },      "Noise S&H Rate", NormalisableRange<float> (20.0f, 20000.0f, 0.0f, 0.25f), 2000.0f));
        layout.add (std::make_unique<AudioParameterChoice> (ParameterID { "noise_ftype", 1 },     "Noise Filter", filterModes, 0));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_cutoff", 1 },    "Noise Cutoff", NormalisableRange<float> (20.0f, 20000.0f, 0.0f, 0.3f), 20000.0f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_resonance", 1 }, "Noise Reso", NormalisableRange<float> (0.0f, 1.0f), 0.1f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_envamt", 1 },    "Noise Env Amt", NormalisableRange<float> (-1.0f, 1.0f), 0.0f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_keytrack", 1 },  "Noise Key Track", NormalisableRange<float> (0.0f, 1.0f), 0.0f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_drive", 1 },     "Noise Filter Drive", NormalisableRange<float> (0.0f, 24.0f), 0.0f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_cf_morph", 1 },  "Noise Filter Morph", NormalisableRange<float> (0.0f, 1.0f), 0.0f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_fx_mix", 1 },    "Noise FX Mix", NormalisableRange<float> (0.0f, 1.0f), 1.0f));
        for (int fx = 0; fx < 10; ++fx)
            layout.add (std::make_unique<AudioParameterBool> (ParameterID { "noise_fx" + String (fx), 1 }, "Noise FX " + String (fx + 1), false));
        for (int fx = 0; fx < 10; ++fx)
            layout.add (std::make_unique<AudioParameterFloat> (ParameterID { "noise_fxmix" + String (fx), 1 }, "Noise FX " + String (fx + 1) + " Mix", NormalisableRange<float> (0.0f, 1.0f), 1.0f));
        for (int arp = 1; arp <= 4; ++arp)
            layout.add (std::make_unique<AudioParameterBool> (ParameterID { "noise_arp" + String (arp), 1 }, "Noise ARP " + String (arp), false));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_attack", 1 },    "Noise Attack", timeRange (10.0f), 0.005f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_decay", 1 },     "Noise Decay", timeRange (10.0f), 0.3f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_sustain", 1 },   "Noise Sustain", NormalisableRange<float> (0.0f, 1.0f), 1.0f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_release", 1 },   "Noise Release", timeRange (15.0f), 0.08f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_fattack", 1 },   "Noise F Attack", timeRange (10.0f), 0.01f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_fdecay", 1 },    "Noise F Decay", timeRange (10.0f), 0.3f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_fsustain", 1 },  "Noise F Sustain", NormalisableRange<float> (0.0f, 1.0f), 1.0f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_frelease", 1 },  "Noise F Release", timeRange (15.0f), 0.3f));

        // 4. SAMPLER
        layout.add (std::make_unique<AudioParameterBool>   (ParameterID { "smp_on", 1 },        "Sampler On", false));
        layout.add (std::make_unique<AudioParameterBool>   (ParameterID { "smp_multi", 1 },     "Sampler Multisample", false));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "smp_vol", 1 },       "Sampler Vol", NormalisableRange<float> (0.0f, 1.0f), 0.8f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "smp_pan", 1 },       "Sampler Pan", NormalisableRange<float> (-1.0f, 1.0f), 0.0f));
        layout.add (std::make_unique<AudioParameterInt>    (ParameterID { "smp_oct", 1 },       "Sampler Oct", -4, 4, 0));
        layout.add (std::make_unique<AudioParameterInt>    (ParameterID { "smp_semi", 1 },      "Sampler Semi", -12, 12, 0));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "smp_fine", 1 },      "Sampler Fine", NormalisableRange<float> (-100.0f, 100.0f, 1.0f), 0.0f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "smp_start", 1 },     "Sample Start", NormalisableRange<float> (0.0f, 0.98f), 0.0f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "smp_lstart", 1 },    "Loop Start", NormalisableRange<float> (0.0f, 0.98f), 0.0f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "smp_lend", 1 },      "Loop End", NormalisableRange<float> (0.02f, 1.0f), 1.0f));
        layout.add (std::make_unique<AudioParameterChoice> (ParameterID { "smp_dir", 1 },       "Sampler Mode", StringArray { "Forward", "Backward", "Ping-Pong" }, 0));
        layout.add (std::make_unique<AudioParameterBool>   (ParameterID { "smp_loop", 1 },      "Sampler Loop", false));
        layout.add (std::make_unique<AudioParameterBool>   (ParameterID { "smp_oneshot", 1 },   "Sampler One Shot", false));
        layout.add (std::make_unique<AudioParameterBool>   (ParameterID { "smp_warp", 1 },      "Sampler Warp", false));
        layout.add (std::make_unique<AudioParameterChoice> (ParameterID { "smp_wmode", 1 },     "Sampler Warp Mode", StringArray { "Beats", "Tones", "Pro" }, 2));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "smp_formants", 1 },  "Sampler Formants", NormalisableRange<float> (0.0f, 1.0f), 1.0f));
        layout.add (std::make_unique<AudioParameterBool>   (ParameterID { "smp_sync", 1 },      "Sampler BPM Sync", false));
        layout.add (std::make_unique<AudioParameterChoice> (ParameterID { "smp_ftype", 1 },     "Sampler Filter", filterModes, 0));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "smp_cutoff", 1 },    "Sampler Cutoff", NormalisableRange<float> (20.0f, 20000.0f, 0.0f, 0.3f), 20000.0f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "smp_resonance", 1 }, "Sampler Reso", NormalisableRange<float> (0.0f, 1.0f), 0.1f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "smp_envamt", 1 },    "Sampler Env Amt", NormalisableRange<float> (-1.0f, 1.0f), 0.0f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "smp_keytrack", 1 },  "Sampler Key Track", NormalisableRange<float> (0.0f, 1.0f), 0.0f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "smp_drive", 1 },     "Sampler Filter Drive", NormalisableRange<float> (0.0f, 24.0f), 0.0f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "smp_cf_morph", 1 },  "Sampler Filter Morph", NormalisableRange<float> (0.0f, 1.0f), 0.0f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "smp_fx_mix", 1 },    "Sampler FX Mix", NormalisableRange<float> (0.0f, 1.0f), 1.0f));
        for (int fx = 0; fx < 10; ++fx)
            layout.add (std::make_unique<AudioParameterBool> (ParameterID { "smp_fx" + String (fx), 1 }, "Sampler FX " + String (fx + 1), false));
        for (int fx = 0; fx < 10; ++fx)
            layout.add (std::make_unique<AudioParameterFloat> (ParameterID { "smp_fxmix" + String (fx), 1 }, "Sampler FX " + String (fx + 1) + " Mix", NormalisableRange<float> (0.0f, 1.0f), 1.0f));
        for (int arp = 1; arp <= 4; ++arp)
            layout.add (std::make_unique<AudioParameterBool> (ParameterID { "smp_arp" + String (arp), 1 }, "Sampler ARP " + String (arp), false));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "smp_attack", 1 },    "Sampler Attack", timeRange (10.0f), 0.005f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "smp_decay", 1 },     "Sampler Decay", timeRange (10.0f), 0.3f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "smp_sustain", 1 },   "Sampler Sustain", NormalisableRange<float> (0.0f, 1.0f), 1.0f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "smp_release", 1 },   "Sampler Release", timeRange (15.0f), 0.05f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "smp_fattack", 1 },   "Sampler F Attack", timeRange (10.0f), 0.01f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "smp_fdecay", 1 },    "Sampler F Decay", timeRange (10.0f), 0.3f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "smp_fsustain", 1 },  "Sampler F Sustain", NormalisableRange<float> (0.0f, 1.0f), 1.0f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "smp_frelease", 1 },  "Sampler F Release", timeRange (15.0f), 0.3f));
        layout.add (std::make_unique<AudioParameterBool>   (ParameterID { "smp_slicer", 1 },    "Sampler Slicer", false));
        layout.add (std::make_unique<AudioParameterChoice> (ParameterID { "smp_sl_mode", 1 },   "Slicer Mode", StringArray { "Sync", "Keys" }, 0));
        layout.add (std::make_unique<AudioParameterInt>    (ParameterID { "smp_sl_count", 1 },  "Slicer Slices", 2, 64, 16));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "smp_sl_decay", 1 },  "Slicer Decay", NormalisableRange<float> (0.0f, 1.0f), 1.0f));
        layout.add (std::make_unique<AudioParameterInt>    (ParameterID { "smp_sl_base", 1 },   "Slicer Base Note", 0, 108, 60));
        layout.add (std::make_unique<AudioParameterBool>   (ParameterID { "smp_sl_choke", 1 },  "Slicer Choke", true));


        // 5. LFOs
        const StringArray lfoDestChoices {
            "Off", "Pitch", "Cutoff", "Reso", "Volume", "Detune", "PW", "Sync",
            "Rate 1", "Rate 2", "Rate 3", "Rate 4",
            "WT Pos", "WT Warp", "GRA Pos",
            "SP Morph", "SP Formant", "SP Shift", "SP Scan",
            "FRK Pos", "FRK Detail", "FRK Noise", "FRK Organic", "FRK Spread", "FRK FM Amt",
            "KLD Pos", "Filter Morph"
        };

        MsegParams::addParameters (layout, lfoDestChoices);   // 6 MSEG, mismos destinos que los LFO

        for (int i = 1; i <= kNumLfos; ++i) {
            String n (i);
            layout.add (std::make_unique<AudioParameterChoice> (ParameterID { "lfo" + n + "wave", 1 }, "LFO" + n + " Wave", StringArray { "Sin", "Tri", "Saw", "Sqr", "S&H", "Custom" }, 0));
            layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "lfo" + n + "rate", 1 }, "LFO" + n + " Rate", NormalisableRange<float> (0.01f, 20.0f, 0.0f, 0.3f), 2.0f));
            layout.add (std::make_unique<AudioParameterBool>   (ParameterID { "lfo" + n + "sync", 1 }, "LFO" + n + " Sync", false));
            layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "lfo" + n + "amt", 1 },  "LFO" + n + " Amt", NormalisableRange<float> (-1.0f, 1.0f), 0.0f));
            layout.add (std::make_unique<AudioParameterBool>   (ParameterID { "lfo" + n + "amtuni", 1 }, "LFO" + n + " Amt Uni", false));
            layout.add (std::make_unique<AudioParameterChoice> (ParameterID { "lfo" + n + "dest", 1 }, "LFO" + n + " Dest", lfoDestChoices, 0));
            layout.add (std::make_unique<AudioParameterBool>   (ParameterID { "lfo" + n + "retrig", 1 }, "LFO" + n + " Retrig", false));
            layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "lfo" + n + "fade", 1 },   "LFO" + n + " Fade", NormalisableRange<float> (0.0f, 5.0f, 0.0f, 0.5f), 0.0f));
            layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "lfo" + n + "phase", 1 },  "LFO" + n + " Phase", NormalisableRange<float> (0.0f, 360.0f, 1.0f), 0.0f));
            layout.add (std::make_unique<AudioParameterBool>   (ParameterID { "lfo" + n + "poly", 1 },   "LFO" + n + " Poly", false));
        }

        // 6. Delay
        DelayParams::addDelayParameters (layout);

        // 7. Reverb
        ReverbParams::addReverbParameters (layout);

        // 8. Distortion
        DistortionParams::addDistortionParameters (layout);

        // 9. Equalizer
        EqParams::addEqParameters (layout);

        // 10. Modulation & Dynamics effects
        ChorusParams::addChorusParameters (layout);
        PhaserParams::addPhaserParameters (layout);
        FlangerParams::addFlangerParameters (layout);
        RingModParams::addRingModParameters (layout);
        CompressorParams::addCompressorParameters (layout);
        StutterParams::addStutterParameters (layout);
        FxSeqParams::addParameters (layout);

        // 11. Arpegiadores / Secuenciadores (ARP 1..4)
        arp_core::addParameters (layout);

        return layout;
    }
}
