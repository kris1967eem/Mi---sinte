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
    layout.add (std::make_unique<AudioParameterFloat> (ParameterID { "volume", 1 }, "Output Volume", NormalisableRange<float> (0.0f, 1.0f), 0.7f));
    layout.add (std::make_unique<AudioParameterBool>  (ParameterID { "softClip", 1 }, "Soft Limiter", true));
    layout.add (std::make_unique<AudioParameterChoice> (ParameterID { "polyphony", 1 }, "Max Voices", StringArray { "4", "8", "12", "16" }, 3));
    layout.add (std::make_unique<AudioParameterInt>   (ParameterID { "pbRange", 1 }, "PB Range", 1, 24, 2));
    layout.add (std::make_unique<AudioParameterFloat> (ParameterID { "bpm", 1 }, "BPM", NormalisableRange<float> (20.0f, 300.0f, 1.0f), 120.0f));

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

            // Tuning en orden exacto: OCT, SEMI, FINE, DRIFT, GLIDE
            layout.add (std::make_unique<AudioParameterInt>   (ParameterID { p + "oct", 1 },   label + "Oct", -4, 4, 0));
            layout.add (std::make_unique<AudioParameterInt>   (ParameterID { p + "semi", 1 },  label + "Semi", -12, 12, 0));
            layout.add (std::make_unique<AudioParameterFloat> (ParameterID { p + "fine", 1 },  label + "Fine", NormalisableRange<float> (-100.0f, 100.0f, 1.0f), 0.0f));
            layout.add (std::make_unique<AudioParameterFloat> (ParameterID { p + "drift", 1 }, label + "Drift", NormalisableRange<float> (0.0f, 1.0f), 0.0f));
            layout.add (std::make_unique<AudioParameterFloat> (ParameterID { p + "glide", 1 }, label + "Glide", NormalisableRange<float> (0.0f, 5.0f, 0.0f, 0.5f), 0.0f));

            // Unison
            layout.add (std::make_unique<AudioParameterInt>    (ParameterID { p + "unison", 1 },  label + "Voices", 1, 16, 1));
            layout.add (std::make_unique<AudioParameterChoice> (ParameterID { p + "umode", 1 },   label + "Mode", StringArray { "Normal", "Octavas", "Quinta", "Mayor", "Menor", "Mayor 7", "Menor 7", "Sub", "Swarm", "Chord" }, 0));
            layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "udetune", 1 }, label + "Detune", NormalisableRange<float> (0.0f, 1200.0f, 0.0f, 0.3f), 25.0f));
            layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "ustereo", 1 }, label + "Spread", NormalisableRange<float> (0.0f, 1.0f), 0.7f));
            layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "uharm", 1 },   label + "Tilt", NormalisableRange<float> (0.0f, 1.0f), 0.5f));

            // Filtro
            layout.add (std::make_unique<AudioParameterChoice> (ParameterID { p + "ftype", 1 },     label + "Filter", StringArray { "LP", "HP", "BP", "Notch" }, 0));
            layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "cutoff", 1 },    label + "Cutoff", NormalisableRange<float> (20.0f, 20000.0f, 0.0f, 0.3f), 20000.0f));
            layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "resonance", 1 }, label + "Reso", NormalisableRange<float> (0.0f, 1.0f), 0.1f));
            layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { p + "envamt", 1 },    label + "Env Amt", NormalisableRange<float> (-1.0f, 1.0f), 0.0f));

            // Amp Env
            layout.add (std::make_unique<AudioParameterFloat> (ParameterID { p + "attack", 1 },  label + "Attack",  timeRange (10.0f), 0.01f));
            layout.add (std::make_unique<AudioParameterFloat> (ParameterID { p + "decay", 1 },   label + "Decay",   timeRange (10.0f), 0.3f));
            layout.add (std::make_unique<AudioParameterFloat> (ParameterID { p + "sustain", 1 }, label + "Sustain", NormalisableRange<float> (0.0f, 1.0f), 0.7f));
            layout.add (std::make_unique<AudioParameterFloat> (ParameterID { p + "release", 1 }, label + "Release", timeRange (15.0f), 0.3f));

            // Filter Env
            layout.add (std::make_unique<AudioParameterFloat> (ParameterID { p + "fattack", 1 },  label + "F Attack",  timeRange (10.0f), 0.01f));
            layout.add (std::make_unique<AudioParameterFloat> (ParameterID { p + "fdecay", 1 },   label + "F Decay",   timeRange (10.0f), 0.3f));
            layout.add (std::make_unique<AudioParameterFloat> (ParameterID { p + "fsustain", 1 }, label + "F Sustain", NormalisableRange<float> (0.0f, 1.0f), 1.0f));
            layout.add (std::make_unique<AudioParameterFloat> (ParameterID { p + "frelease", 1 }, label + "F Release", timeRange (15.0f), 0.3f));

            // Especificos por motor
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

    // 3. LFOs
    const StringArray lfoSyncChoices {
        "Free",
        "8/1", "4/1", "2/1", "1/1", "1/2", "1/4", "1/8", "1/16", "1/32",
        "8/1T", "4/1T", "2/1T", "1/1T", "1/2T", "1/4T", "1/8T", "1/16T", "1/32T"
    };
    const StringArray lfoDestChoices {
        "Off", "Pitch", "Cutoff", "Reso", "Volume", "Detune", "PW", "Sync",
        "Rate 1", "Rate 2", "Rate 3", "Rate 4",
        "WT Pos", "WT Warp"
    };

    for (int i = 1; i <= kNumLfos; ++i) {
        String n (i);
        layout.add (std::make_unique<AudioParameterChoice> (ParameterID { "lfo" + n + "wave", 1 }, "LFO" + n + " Wave", StringArray { "Sin", "Tri", "Saw", "Sqr", "S&H", "Custom" }, 0));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "lfo" + n + "rate", 1 }, "LFO" + n + " Rate", NormalisableRange<float> (0.01f, 20.0f, 0.0f, 0.3f), 2.0f));
        layout.add (std::make_unique<AudioParameterChoice> (ParameterID { "lfo" + n + "sync", 1 }, "LFO" + n + " Sync", lfoSyncChoices, 0));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "lfo" + n + "amt", 1 },  "LFO" + n + " Amt", NormalisableRange<float> (-1.0f, 1.0f), 0.0f));
        layout.add (std::make_unique<AudioParameterChoice> (ParameterID { "lfo" + n + "dest", 1 }, "LFO" + n + " Dest", lfoDestChoices, 0));
        layout.add (std::make_unique<AudioParameterBool>   (ParameterID { "lfo" + n + "retrig", 1 }, "LFO" + n + " Retrig", false));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "lfo" + n + "fade", 1 },   "LFO" + n + " Fade", NormalisableRange<float> (0.0f, 5.0f, 0.0f, 0.5f), 0.0f));
        layout.add (std::make_unique<AudioParameterFloat>  (ParameterID { "lfo" + n + "phase", 1 },  "LFO" + n + " Phase", NormalisableRange<float> (0.0f, 360.0f, 1.0f), 0.0f));
        layout.add (std::make_unique<AudioParameterBool>   (ParameterID { "lfo" + n + "poly", 1 },   "LFO" + n + " Poly", false));
    }

    // 4. Delay
    DelayParams::addDelayParameters (layout);

    return layout;
}

void MiSinteProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    synth.setCurrentPlaybackSampleRate (sampleRate);
    for (auto& row : filterDisplays)
        for (auto& d : row)
            d.sampleRate.store ((float) sampleRate, std::memory_order_relaxed);

    globalLfo.prepare (sampleRate);
    lastGain = apvts.getRawParameterValue ("volume")->load();
    effectChain.prepare (sampleRate, samplesPerBlock);
}

bool MiSinteProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

void MiSinteProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    buffer.clear();

    // Inyectar Pitch Bend / Mod Wheel movidos desde la interfaz
    if (pendingPbFlag.exchange (false, std::memory_order_acquire))
    {
        const int pbVal = juce::jlimit (0, 16383, juce::roundToInt (pendingPb01.load (std::memory_order_relaxed) * 16383.0f));
        midi.addEvent (juce::MidiMessage::pitchWheel (1, pbVal), 0);
        wheelPitch01.store ((float) pbVal / 16383.0f, std::memory_order_relaxed);
    }
    if (pendingMwFlag.exchange (false, std::memory_order_acquire))
    {
        const int mwVal = juce::jlimit (0, 127, juce::roundToInt (pendingMw01.load (std::memory_order_relaxed) * 127.0f));
        midi.addEvent (juce::MidiMessage::controllerEvent (1, 1, mwVal), 0);
        wheelMod01.store ((float) mwVal / 127.0f, std::memory_order_relaxed);
    }

    // Sincronizar con teclado en pantalla (y captar notas de la UI)
    keyboardState.processNextMidiBuffer (midi, 0, buffer.getNumSamples(), true);

    for (const auto metadata : midi)
    {
        const auto msg = metadata.getMessage();
        if (msg.isNoteOn())
            midiInPulse.fetch_add (1, std::memory_order_relaxed);
        else if (msg.isPitchWheel())
            wheelPitch01.store ((float) msg.getPitchWheelValue() / 16383.0f, std::memory_order_relaxed);
        else if (msg.isControllerOfType (1))
            wheelMod01.store ((float) msg.getControllerValue() / 127.0f, std::memory_order_relaxed);
    }

    float currentBpm = 120.0f;
    if (auto* hostPlayHead = getPlayHead()) {
        if (auto pos = hostPlayHead->getPosition()) {
            if (auto bpm = pos->getBpm()) {
                currentBpm = juce::jlimit (20.0f, 300.0f, static_cast<float> (*bpm));
            }
        }
    }
    hostBpm.store (currentBpm, std::memory_order_relaxed);

    // Polifonia maxima configurable (4, 8, 12, 16)
    const int polyIdx = juce::jlimit (0, 3, (int) apvts.getRawParameterValue ("polyphony")->load (std::memory_order_relaxed));
    static constexpr int kPolyMap[4] = { 4, 8, 12, 16 };
    const int maxPoly = kPolyMap[polyIdx];
    int activeVoicesNow = 0;
    for (int v = 0; v < synth.getNumVoices(); ++v)
    {
        auto* voice = synth.getVoice (v);
        if (voice->isVoiceActive())
        {
            if (activeVoicesNow >= maxPoly)
                voice->stopNote (0.0f, false);
            else
                ++activeVoicesNow;
        }
    }

    int retrigSample = -1;
    if (activeVoicesNow == 0) {
        for (const auto metadata : midi) {
            if (metadata.getMessage().isNoteOn()) {
                retrigSample = metadata.samplePosition;
                break;
            }
        }
    }

    chordCapture.process (midi, buffer.getNumSamples(), getSampleRate(), userChord);
    globalLfo.renderBlock (buffer.getNumSamples(), retrigSample);

    synth.renderNextBlock (buffer, midi, 0, buffer.getNumSamples());

    int activeAfter = 0;
    for (int v = 0; v < synth.getNumVoices(); ++v)
        if (synth.getVoice (v)->isVoiceActive())
            ++activeAfter;
    for (auto& d : wtDisplays)
        d.activeVoices.store (activeAfter, std::memory_order_relaxed);

    effectChain.process (buffer, static_cast<double> (currentBpm));

    const float gain = apvts.getRawParameterValue ("volume")->load();
    buffer.applyGainRamp (0, buffer.getNumSamples(), lastGain, gain);
    lastGain = gain;

    const bool softClip = apvts.getRawParameterValue ("softClip")->load (std::memory_order_relaxed) > 0.5f;
    float peak = 0.0f;
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
    {
        float* data = buffer.getWritePointer (ch);
        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            float s = data[i];
            if (softClip && std::abs (s) > 0.85f)
            {
                s = std::tanh (s);
                data[i] = s;
            }
            peak = juce::jmax (peak, std::abs (s));
        }
    }
    outputPeak.store (peak, std::memory_order_relaxed);
}

juce::AudioProcessorEditor* MiSinteProcessor::createEditor() { return new MiSinteEditor (*this); }

void MiSinteProcessor::getStateInformation (juce::MemoryBlock& destData) {
    auto state = apvts.copyState();
    std::unique_ptr<juce::XmlElement> xml (state.createXml());
    copyXmlToBinary (*xml, destData);
}

void MiSinteProcessor::setStateInformation (const void* data, int size) {
    std::unique_ptr<juce::XmlElement> xml (getXmlFromBinary (data, size));
    if (xml != nullptr && xml->hasTagName (apvts.state.getType()))
        apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

void MiSinteProcessor::initPatch()
{
    undoManager.beginNewTransaction ("Init Patch");
    for (auto* p : getParameters())
    {
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (p))
            rp->setValueNotifyingHost (rp->getDefaultValue());
    }
}

bool MiSinteProcessor::loadWavetable (int layer, const juce::File& file)
{
    if (layer < 0 || layer >= diffrakt::kNumLayers)
        return false;

    wavetable::WavetableLoader loader;
    auto loaded = loader.loadFromFile (file);
    if (loaded == nullptr)
        return false;

    {
        const juce::ScopedLock sl (getCallbackLock());
        layerWavetables[(size_t) layer] = loaded;
        for (int i = 0; i < synth.getNumVoices(); ++i)
        {
            if (auto* voice = dynamic_cast<SynthVoice*> (synth.getVoice (i)))
                voice->setWavetable (layer, loaded);
        }
    }

    const auto pId = diffrakt::unitPrefix (layer, diffrakt::OscWT) + "on";
    if (auto* p = apvts.getParameter (pId))
    {
        p->beginChangeGesture();
        p->setValueNotifyingHost (1.0f);
        p->endChangeGesture();
    }
    return true;
}

juce::String MiSinteProcessor::getWavetableName (int layer) const
{
    const int l = juce::jlimit (0, diffrakt::kNumLayers - 1, layer);
    const juce::ScopedLock sl (getCallbackLock());
    return (layerWavetables[(size_t) l] != nullptr) ? layerWavetables[(size_t) l]->name : juce::String();
}

bool MiSinteProcessor::loadChordFromMidi (const juce::File& file)
{
    juce::FileInputStream inputStream (file);
    if (! inputStream.openedOk())
        return false;

    juce::MidiFile midiFile;
    if (! midiFile.readFrom (inputStream))
        return false;

    juce::Array<int> notes;
    for (int trackIndex = 0; trackIndex < midiFile.getNumTracks(); ++trackIndex)
    {
        const auto* track = midiFile.getTrack (trackIndex);
        if (track == nullptr)
            continue;

        for (int eventIndex = 0; eventIndex < track->getNumEvents(); ++eventIndex)
        {
            const auto* event = track->getEventPointer (eventIndex);
            if (event != nullptr && event->message.isNoteOn())
                notes.addIfNotAlreadyThere (event->message.getNoteNumber());
        }
    }

    if (notes.isEmpty())
        return false;

    userChord.setFromNotes (notes.getRawDataPointer(), notes.size());
    return true;
}

bool MiSinteProcessor::loadLfoWave (int index, const juce::File& file)
{
    if (index < 0 || index >= kNumLfos) return false;

    juce::AudioFormatManager formatManager;
    formatManager.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (formatManager.createReaderFor (file));
    if (reader == nullptr) return false;

    const int numSamples = juce::jmin ((int) reader->lengthInSamples, kLfoTableSize);
    juce::AudioBuffer<float> buffer (1, numSamples);
    reader->read (&buffer, 0, numSamples, 0, true, false);

    auto* dest = &lfoTables[index * kLfoTableSize];
    const float* src = buffer.getReadPointer (0);
    float peak = 0.0f;
    for (int i = 0; i < numSamples; ++i) peak = juce::jmax (peak, std::abs (src[i]));
    if (peak > 0.0001f) {
        for (int i = 0; i < kLfoTableSize; ++i) {
            dest[i].store (src[i % numSamples] / peak);
        }
    } else {
        for (int i = 0; i < kLfoTableSize; ++i) dest[i].store (0.0f);
    }

    lfoWaveName[index] = file.getFileNameWithoutExtension();
    lfoWaveLoaded[index] = true;
    return true;
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new MiSinteProcessor(); }
