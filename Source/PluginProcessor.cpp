#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "SynthVoice.h"
#include "DelayParameters.h"
#include "Wavetable/WTDefault.h"
#include "Wavetable/WTLoader.h"
#include <juce_audio_formats/juce_audio_formats.h>

static constexpr int kNumVoices = 16;

MiSinteProcessor::MiSinteProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, &undoManager, "STATE", createLayout())
{
    auto defWt = wavetable::createDefaultWavetable();
    for (auto& wt : layerWavetables)
        wt = defWt;

    for (auto& t : lfoTables) t.store (0.0f);
    for (int i = 0; i < kNumLfos; ++i) {
        lfoWaveName[i] = "";
        lfoWaveLoaded[i] = false;
    }

    VoiceParams vp;

    for (int layer = 0; layer < diffrakt::kNumLayers; ++layer)
    {
        for (int osc = 0; osc < diffrakt::kNumOscKinds; ++osc)
        {
            const auto p = diffrakt::unitPrefix (layer, osc);
            auto& u = vp.units[layer][osc];

            u.on       = apvts.getRawParameterValue (p + "on");
            u.vol      = apvts.getRawParameterValue (p + "vol");
            u.reset    = apvts.getRawParameterValue (p + "reset");
            u.octave   = apvts.getRawParameterValue (p + "oct");
            u.semi     = apvts.getRawParameterValue (p + "semi");
            u.fine     = apvts.getRawParameterValue (p + "fine");
            u.drift    = apvts.getRawParameterValue (p + "drift");
            u.glide    = apvts.getRawParameterValue (p + "glide");

            u.unison     = apvts.getRawParameterValue (p + "unison");
            u.unisonMode = apvts.getRawParameterValue (p + "umode");
            u.detune     = apvts.getRawParameterValue (p + "udetune");
            u.stereo     = apvts.getRawParameterValue (p + "ustereo");
            u.tilt       = apvts.getRawParameterValue (p + "uharm");

            u.filterType = apvts.getRawParameterValue (p + "ftype");
            u.cutoff     = apvts.getRawParameterValue (p + "cutoff");
            u.resonance  = apvts.getRawParameterValue (p + "resonance");
            u.envAmount  = apvts.getRawParameterValue (p + "envamt");

            u.attack   = apvts.getRawParameterValue (p + "attack");
            u.decay    = apvts.getRawParameterValue (p + "decay");
            u.sustain  = apvts.getRawParameterValue (p + "sustain");
            u.release  = apvts.getRawParameterValue (p + "release");

            u.fAttack  = apvts.getRawParameterValue (p + "fattack");
            u.fDecay   = apvts.getRawParameterValue (p + "fdecay");
            u.fSustain = apvts.getRawParameterValue (p + "fsustain");
            u.fRelease = apvts.getRawParameterValue (p + "frelease");

            if (osc == diffrakt::OscVA)
            {
                u.wave     = apvts.getRawParameterValue (p + "wave");
                u.pw       = apvts.getRawParameterValue (p + "pw");
                u.sync     = apvts.getRawParameterValue (p + "oscsync");
                u.syncFreq = apvts.getRawParameterValue (p + "syncfreq");
            }
            else if (osc == diffrakt::OscWT)
            {
                u.wtPos         = apvts.getRawParameterValue (p + "wtPos");
                u.wtInterp      = apvts.getRawParameterValue (p + "wtInterp");
                u.wtMorphMode   = apvts.getRawParameterValue (p + "wtMorphMode");
                u.wtOneShot     = apvts.getRawParameterValue (p + "wtOneShot");
                u.wtWarpMode    = apvts.getRawParameterValue (p + "wtWarpMode");
                u.wtWarpAmt     = apvts.getRawParameterValue (p + "wtWarpAmt");
                u.wtHighQuality = apvts.getRawParameterValue (p + "wtHighQuality");
                u.wavetableData = layerWavetables[(size_t) layer];
                u.dispWt        = &wtDisplays[(size_t) layer];
            }

            u.dispFilter = &filterDisplays[(size_t) layer][(size_t) osc];
        }
    }

    // Parametros del Noise global
    noiseParams.on         = apvts.getRawParameterValue ("noise_on");
    noiseParams.vol        = apvts.getRawParameterValue ("noise_vol");
    noiseParams.type       = apvts.getRawParameterValue ("noise_type");
    noiseParams.lp         = apvts.getRawParameterValue ("noise_lp");
    noiseParams.hp         = apvts.getRawParameterValue ("noise_hp");
    noiseParams.width      = apvts.getRawParameterValue ("noise_width");
    noiseParams.rate       = apvts.getRawParameterValue ("noise_rate");
    noiseParams.ftype      = apvts.getRawParameterValue ("noise_ftype");
    noiseParams.cutoff     = apvts.getRawParameterValue ("noise_cutoff");
    noiseParams.resonance  = apvts.getRawParameterValue ("noise_resonance");
    noiseParams.envamt     = apvts.getRawParameterValue ("noise_envamt");
    noiseParams.attack     = apvts.getRawParameterValue ("noise_attack");
    noiseParams.decay      = apvts.getRawParameterValue ("noise_decay");
    noiseParams.sustain    = apvts.getRawParameterValue ("noise_sustain");
    noiseParams.release    = apvts.getRawParameterValue ("noise_release");
    noiseParams.fattack    = apvts.getRawParameterValue ("noise_fattack");
    noiseParams.fdecay     = apvts.getRawParameterValue ("noise_fdecay");
    noiseParams.fsustain   = apvts.getRawParameterValue ("noise_fsustain");
    noiseParams.frelease   = apvts.getRawParameterValue ("noise_frelease");
    noiseParams.dispFilter = &noiseFilterDisplay;

    // Parametros del Sampler global
    vp.sampler.on             = apvts.getRawParameterValue ("smp_on");
    vp.sampler.vol            = apvts.getRawParameterValue ("smp_vol");
    vp.sampler.oct            = apvts.getRawParameterValue ("smp_oct");
    vp.sampler.semi           = apvts.getRawParameterValue ("smp_semi");
    vp.sampler.fine           = apvts.getRawParameterValue ("smp_fine");
    vp.sampler.start          = apvts.getRawParameterValue ("smp_start");
    vp.sampler.loopStart      = apvts.getRawParameterValue ("smp_lstart");
    vp.sampler.loopEnd        = apvts.getRawParameterValue ("smp_lend");
    vp.sampler.dirMode        = apvts.getRawParameterValue ("smp_dir");
    vp.sampler.loopOn         = apvts.getRawParameterValue ("smp_loop");
    vp.sampler.oneShot        = apvts.getRawParameterValue ("smp_oneshot");
    vp.sampler.ftype          = apvts.getRawParameterValue ("smp_ftype");
    vp.sampler.cutoff         = apvts.getRawParameterValue ("smp_cutoff");
    vp.sampler.resonance      = apvts.getRawParameterValue ("smp_resonance");
    vp.sampler.envamt         = apvts.getRawParameterValue ("smp_envamt");
    vp.sampler.attack         = apvts.getRawParameterValue ("smp_attack");
    vp.sampler.decay          = apvts.getRawParameterValue ("smp_decay");
    vp.sampler.sustain        = apvts.getRawParameterValue ("smp_sustain");
    vp.sampler.release        = apvts.getRawParameterValue ("smp_release");
    vp.sampler.fattack        = apvts.getRawParameterValue ("smp_fattack");
    vp.sampler.fdecay         = apvts.getRawParameterValue ("smp_fdecay");
    vp.sampler.fsustain       = apvts.getRawParameterValue ("smp_fsustain");
    vp.sampler.frelease       = apvts.getRawParameterValue ("smp_frelease");
    vp.sampler.data           = samplerData;
    vp.sampler.dispPlayhead01 = &samplerPlayhead01;
    vp.sampler.dispFilter     = &samplerFilterDisplay;

    vp.bpm = &hostBpm;
    vp.pbRange = apvts.getRawParameterValue ("pbRange");
    vp.lastNote = &lastNote;
    vp.noteCounter = &noteCounter;

    for (int l = 0; l < kNumLfos; ++l) {
        juce::String n (l + 1);
        vp.lfoWave[l]       = apvts.getRawParameterValue ("lfo" + n + "wave");
        vp.lfoRate[l]       = apvts.getRawParameterValue ("lfo" + n + "rate");
        vp.lfoSync[l]       = apvts.getRawParameterValue ("lfo" + n + "sync");
        vp.lfoAmt[l]        = apvts.getRawParameterValue ("lfo" + n + "amt");
        vp.lfoDest[l]       = apvts.getRawParameterValue ("lfo" + n + "dest");
        vp.lfoRetrig[l]     = apvts.getRawParameterValue ("lfo" + n + "retrig");
        vp.lfoFade[l]       = apvts.getRawParameterValue ("lfo" + n + "fade");
        vp.lfoPhaseStart[l] = apvts.getRawParameterValue ("lfo" + n + "phase");
        vp.lfoPoly[l]       = apvts.getRawParameterValue ("lfo" + n + "poly");
        vp.lfoTable[l]      = &lfoTables[l * kLfoTableSize];
    }

    vp.chordIntervals = userChord.intervalsData();
    vp.chordCount     = userChord.countPtr();
    vp.globalLfo      = &globalLfo;

    globalLfo.setParams (vp);

    for (int i = 0; i < kNumVoices; ++i)
        synth.addVoice (new SynthVoice (vp));

    synth.addSound (new SynthSound());
    undoManager.clearUndoHistory();
}

juce::AudioProcessorValueTreeState::ParameterLayout MiSinteProcessor::createLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout layout;

    auto timeRange = [] (float maxSeconds) { return NormalisableRange<float> (0.001f, maxSeconds, 0.0f, 0.3f); };

    // 1. Globales
    layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "volume", 1 },    "Output Volume", NormalisableRange<float> (0.0f, 1.0f), 0.7f));
    layout.add (std::make_unique<AudioParameterBool>   (ParameterID { "softClip", 1 },  "Soft Limiter", true));
    layout.add (std::make_unique<AudioParameterChoice> (ParameterID { "polyphony", 1 }, "Max Voices", StringArray { "4", "8", "12", "16" }, 3));
    layout.add (std::make_unique<AudioParameterInt>    (ParameterID { "pbRange", 1 },   "PB Range", 1, 24, 2));
    layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "bpm", 1 },       "BPM", NormalisableRange<float> (20.0f, 300.0f, 1.0f), 120.0f));

    // 2. 8 motores independientes (Capas A/B x VA/WT/FM/GRA)
    for (int layer = 0; layer < diffrakt::kNumLayers; ++layer)
    {
        for (int osc = 0; osc < diffrakt::kNumOscKinds; ++osc)
        {
            const String p = diffrakt::unitPrefix (layer, osc);
            const String label = diffrakt::unitDisplayName (layer, osc) + " ";
            const bool defaultOn = (layer == 0 && osc == diffrakt::OscVA);

            layout.add (std::make_unique<AudioParameterBool>  (ParameterID { p + "on", 1 }, label + "On", defaultOn));
            layout.add (std::make_unique<AudioParameterFloat> (ParameterID { p + "vol", 1 }, label + "Vol", NormalisableRange<float> (0.0f, 1.0f), 0.8f));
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

            layout.add (std::make_unique<AudioParameterChoice> (ParameterID { p + "ftype", 1 },     label + "Filter", StringArray { "LP", "HP", "BP", "Notch" }, 0));
            layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "cutoff", 1 },    label + "Cutoff", NormalisableRange<float> (20.0f, 20000.0f, 0.0f, 0.3f), 20000.0f));
            layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "resonance", 1 }, label + "Reso", NormalisableRange<float> (0.0f, 1.0f), 0.1f));
            layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "envamt", 1 },    label + "Env Amt", NormalisableRange<float> (-1.0f, 1.0f), 0.0f));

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
                layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "wtPos", 1 },         label + "Position", NormalisableRange<float> (0.0f, 1.0f), 0.0f));
                layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "wtInterp", 1 },      label + "Interp", NormalisableRange<float> (0.0f, 1.0f), 1.0f));
                layout.add (std::make_unique<AudioParameterChoice> (ParameterID { p + "wtMorphMode", 1 },   label + "Morph", StringArray { "Time", "Spectral" }, 0));
                layout.add (std::make_unique<AudioParameterBool>   (ParameterID { p + "wtOneShot", 1 },     label + "One Shot", false));
                layout.add (std::make_unique<AudioParameterChoice> (ParameterID { p + "wtWarpMode", 1 },    label + "Warp Mode", StringArray { "Off", "Bend+", "Bend-", "Sync", "Squeeze" }, 0));
                layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "wtWarpAmt", 1 },     label + "Warp", NormalisableRange<float> (0.0f, 1.0f), 0.0f));
                layout.add (std::make_unique<AudioParameterBool>   (ParameterID { p + "wtHighQuality", 1 }, label + "HQ", true));
            }
        }
    }

    // 3. NOISE (instancia global con Filtro, Filter Env y Amp Env propios)
    layout.add (std::make_unique<AudioParameterBool>   (ParameterID { "noise_on", 1 },        "Noise On", false));
    layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_vol", 1 },       "Noise Vol", NormalisableRange<float> (0.0f, 1.0f), 0.7f));
    layout.add (std::make_unique<AudioParameterChoice> (ParameterID { "noise_type", 1 },      "Noise Type", StringArray { "White", "Pink", "Brown", "Blue", "Vinyl", "S&H" }, 0));
    layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_lp", 1 },        "Noise LP", NormalisableRange<float> (200.0f, 20000.0f, 0.0f, 0.3f), 20000.0f));
    layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_hp", 1 },        "Noise HP", NormalisableRange<float> (20.0f, 5000.0f, 0.0f, 0.3f), 20.0f));
    layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_width", 1 },     "Noise Width", NormalisableRange<float> (0.0f, 1.0f), 1.0f));
    layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_rate", 1 },      "Noise S&H Rate", NormalisableRange<float> (20.0f, 20000.0f, 0.0f, 0.25f), 2000.0f));
    layout.add (std::make_unique<AudioParameterChoice> (ParameterID { "noise_ftype", 1 },     "Noise Filter", StringArray { "LP", "HP", "BP", "Notch" }, 0));
    layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_cutoff", 1 },    "Noise Cutoff", NormalisableRange<float> (20.0f, 20000.0f, 0.0f, 0.3f), 20000.0f));
    layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_resonance", 1 }, "Noise Reso", NormalisableRange<float> (0.0f, 1.0f), 0.1f));
    layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_envamt", 1 },    "Noise Env Amt", NormalisableRange<float> (-1.0f, 1.0f), 0.0f));
    layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_attack", 1 },    "Noise Attack", timeRange (10.0f), 0.005f));
    layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_decay", 1 },     "Noise Decay", timeRange (10.0f), 0.3f));
    layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_sustain", 1 },   "Noise Sustain", NormalisableRange<float> (0.0f, 1.0f), 1.0f));
    layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_release", 1 },   "Noise Release", timeRange (15.0f), 0.08f));
    layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_fattack", 1 },   "Noise F Attack", timeRange (10.0f), 0.01f));
    layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_fdecay", 1 },    "Noise F Decay", timeRange (10.0f), 0.3f));
    layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_fsustain", 1 },  "Noise F Sustain", NormalisableRange<float> (0.0f, 1.0f), 1.0f));
    layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "noise_frelease", 1 },  "Noise F Release", timeRange (15.0f), 0.3f));

    // 4. SAMPLER (instancia global con Tuning, Filtro, Filter Env y Amp Env propios)
    layout.add (std::make_unique<AudioParameterBool>   (ParameterID { "smp_on", 1 },        "Sampler On", false));
    layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "smp_vol", 1 },       "Sampler Vol", NormalisableRange<float> (0.0f, 1.0f), 0.8f));
    layout.add (std::make_unique<AudioParameterInt>    (ParameterID { "smp_oct", 1 },       "Sampler Oct", -4, 4, 0));
    layout.add (std::make_unique<AudioParameterInt>    (ParameterID { "smp_semi", 1 },      "Sampler Semi", -12, 12, 0));
    layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "smp_fine", 1 },      "Sampler Fine", NormalisableRange<float> (-100.0f, 100.0f, 1.0f), 0.0f));
    layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "smp_start", 1 },     "Sample Start", NormalisableRange<float> (0.0f, 0.98f), 0.0f));
    layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "smp_lstart", 1 },    "Loop Start", NormalisableRange<float> (0.0f, 0.98f), 0.0f));
    layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "smp_lend", 1 },      "Loop End", NormalisableRange<float> (0.02f, 1.0f), 1.0f));
    layout.add (std::make_unique<AudioParameterChoice> (ParameterID { "smp_dir", 1 },       "Sampler Mode", StringArray { "Forward", "Backward", "Ping-Pong" }, 0));
    layout.add (std::make_unique<AudioParameterBool>   (ParameterID { "smp_loop", 1 },      "Sampler Loop", false));
    layout.add (std::make_unique<AudioParameterBool>   (ParameterID { "smp_oneshot", 1 },   "Sampler One Shot", false));
    layout.add (std::make_unique<AudioParameterChoice> (ParameterID {
