#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "ParamLayout.h"
#include "SynthVoice.h"
#include "Wavetable/WTLoader.h"
#include "Wavetable/WTOscillator.h"

// Si esto falla, los archivos nuevos no estan en Source/Wavetable/
static_assert (wavetable::WavetableData::kMips == 10, "Falta el WTData.h nuevo en Source/Wavetable/");
static_assert (wavetable::WavetableLoader::kRevision == 2, "Falta el WTLoader.h nuevo en Source/Wavetable/");
static_assert (wavetable::WTOscillator::kRevision == 2, "Falta el WTOscillator.h nuevo en Source/Wavetable/");
#include "ReverbModule.h"
#include "DistortionModule.h"
#include "EqModule.h"
#include "ChorusModule.h"
#include "PhaserModule.h"
#include "FlangerModule.h"
#include "RingModModule.h"
#include "CompressorModule.h"
#include <juce_audio_formats/juce_audio_formats.h>

static constexpr int kNumVoices = 32;

MiSinteProcessor::MiSinteProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, &undoManager, "STATE", createLayout())
{
    for (auto& t : lfoTables) t.store (0.0f);
    for (int i = 0; i < kNumLfos; ++i)
    {
        lfoWaveName[i] = "";
        lfoWaveLoaded[i] = false;
    }

    VoiceParams vp;

    for (int layer = 0; layer < diffrakt::kNumLayers; ++layer)
    {
        for (int slot = 0; slot < diffrakt::kNumSlots; ++slot)
        {
            const auto p = diffrakt::unitPrefix (layer, slot);
            auto& u = vp.units[layer][slot];

            u.slotType = apvts.getRawParameterValue (p + "slot_type");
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
            u.keyTrack   = apvts.getRawParameterValue (p + "keytrack");
            u.filterDrive= apvts.getRawParameterValue (p + "drive");
            u.filterMorph= apvts.getRawParameterValue (p + "cf_morph");
            u.customFilterStore = &unitCustomFilters[(size_t) layer][(size_t) slot];

            u.attack   = apvts.getRawParameterValue (p + "attack");
            u.decay    = apvts.getRawParameterValue (p + "decay");
            u.sustain  = apvts.getRawParameterValue (p + "sustain");
            u.release  = apvts.getRawParameterValue (p + "release");

            u.fAttack  = apvts.getRawParameterValue (p + "fattack");
            u.fDecay   = apvts.getRawParameterValue (p + "fdecay");
            u.fSustain = apvts.getRawParameterValue (p + "fsustain");
            u.fRelease = apvts.getRawParameterValue (p + "frelease");

            // Bind all engine pointers on every slot so slots can switch and repeat freely
            u.wave     = apvts.getRawParameterValue (p + "wave");
            u.pw       = apvts.getRawParameterValue (p + "pw");
            u.sync     = apvts.getRawParameterValue (p + "oscsync");
            u.syncFreq = apvts.getRawParameterValue (p + "syncfreq");

            u.wtPos         = apvts.getRawParameterValue (p + "wtPos");
            u.wtInterp      = apvts.getRawParameterValue (p + "wtInterp");
            u.wtMorphMode   = apvts.getRawParameterValue (p + "wtMorphMode");
            u.wtOneShot     = apvts.getRawParameterValue (p + "wtOneShot");
            u.wtWarpMode    = apvts.getRawParameterValue (p + "wtWarpMode");
            u.wtWarpAmt     = apvts.getRawParameterValue (p + "wtWarpAmt");
            u.wtHighQuality = apvts.getRawParameterValue (p + "wtHighQuality");
            u.wavetableData = layerWavetables[(size_t) layer][(size_t) slot];
            u.dispWt        = &wtDisplays[(size_t) layer][(size_t) slot];

            u.fm.bind (apvts, p);

            u.gra.bind (apvts, p);
            u.granData = granularData[(size_t) layer][(size_t) slot];
            u.dispGra  = &granDisplays[(size_t) layer][(size_t) slot];
            u.infoGra  = &granInfo[(size_t) layer][(size_t) slot];

            u.frk.bind (apvts, p);
            u.frkSnapshot = frakmentsStores[(size_t) layer][(size_t) slot].getSnapshot();
            u.dispFrk     = &frakmentsStores[(size_t) layer][(size_t) slot].display;

            u.dispFilter = &filterDisplays[(size_t) layer][(size_t) slot];

            const size_t rIdx = (size_t) (layer * diffrakt::kNumSlots + slot);
            unitBusBuffers[rIdx].setSize (2, 2048);
            u.busBuffer = &unitBusBuffers[rIdx];
            u.arpRoute  = arpSystem.getUnitRoutePtr (layer, slot);
            unitOnRaws[rIdx] = u.on;
            unitPanRaws[rIdx] = apvts.getRawParameterValue (p + "pan");
            for (int fx = 0; fx < 10; ++fx)
                unitFxRaws[rIdx][(size_t) fx] = apvts.getRawParameterValue (p + "fx" + juce::String (fx));
            for (int fx = 0; fx < 10; ++fx)
                unitFxAmtRaws[rIdx][(size_t) fx] = apvts.getRawParameterValue (p + "fxmix" + juce::String (fx));
        }
    }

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
    noiseParams.keytrack   = apvts.getRawParameterValue ("noise_keytrack");
    noiseParams.drive      = apvts.getRawParameterValue ("noise_drive");
    noiseParams.morph      = apvts.getRawParameterValue ("noise_cf_morph");
    noiseParams.customStore= &noiseCustomFilter;
    noiseParams.attack     = apvts.getRawParameterValue ("noise_attack");
    noiseParams.decay      = apvts.getRawParameterValue ("noise_decay");
    noiseParams.sustain    = apvts.getRawParameterValue ("noise_sustain");
    noiseParams.release    = apvts.getRawParameterValue ("noise_release");
    noiseParams.fattack    = apvts.getRawParameterValue ("noise_fattack");
    noiseParams.fdecay     = apvts.getRawParameterValue ("noise_fdecay");
    noiseParams.fsustain   = apvts.getRawParameterValue ("noise_fsustain");
    noiseParams.frelease   = apvts.getRawParameterValue ("noise_frelease");
    noiseParams.dispFilter = &noiseFilterDisplay;

    {
        const size_t nIdx = (size_t) (diffrakt::kNumLayers * diffrakt::kNumSlots);
        unitBusBuffers[nIdx].setSize (2, 2048);
        unitOnRaws[nIdx] = noiseParams.on;
        unitPanRaws[nIdx] = apvts.getRawParameterValue ("noise_pan");
        for (int fx = 0; fx < 10; ++fx)
            unitFxRaws[nIdx][(size_t) fx] = apvts.getRawParameterValue ("noise_fx" + juce::String (fx));
        for (int fx = 0; fx < 10; ++fx)
            unitFxAmtRaws[nIdx][(size_t) fx] = apvts.getRawParameterValue ("noise_fxmix" + juce::String (fx));
        vp.noise          = noiseParams;
        vp.noiseBusBuffer = &unitBusBuffers[nIdx];
        vp.noiseArpRoute  = arpSystem.getNoiseRoutePtr();
    }

    vp.sampler.on              = apvts.getRawParameterValue ("smp_on");
    vp.sampler.multi           = apvts.getRawParameterValue ("smp_multi");
    vp.sampler.vol             = apvts.getRawParameterValue ("smp_vol");
    vp.sampler.oct             = apvts.getRawParameterValue ("smp_oct");
    vp.sampler.semi            = apvts.getRawParameterValue ("smp_semi");
    vp.sampler.fine            = apvts.getRawParameterValue ("smp_fine");
    vp.sampler.start           = apvts.getRawParameterValue ("smp_start");
    vp.sampler.loopStart       = apvts.getRawParameterValue ("smp_lstart");
    vp.sampler.loopEnd         = apvts.getRawParameterValue ("smp_lend");
    vp.sampler.dirMode         = apvts.getRawParameterValue ("smp_dir");
    vp.sampler.loopOn          = apvts.getRawParameterValue ("smp_loop");
    vp.sampler.oneShot         = apvts.getRawParameterValue ("smp_oneshot");
    vp.sampler.warpOn          = apvts.getRawParameterValue ("smp_warp");
    vp.sampler.warpMode        = apvts.getRawParameterValue ("smp_wmode");
    vp.sampler.formants        = apvts.getRawParameterValue ("smp_formants");
    vp.sampler.bpmSync         = apvts.getRawParameterValue ("smp_sync");
    vp.sampler.hostBpm         = &hostBpm;
    vp.sampler.slicerOn        = apvts.getRawParameterValue ("smp_slicer");
    vp.sampler.slicerMode      = apvts.getRawParameterValue ("smp_sl_mode");
    vp.sampler.slicerCount     = apvts.getRawParameterValue ("smp_sl_count");
    vp.sampler.slicerDecay     = apvts.getRawParameterValue ("smp_sl_decay");
    vp.sampler.slicerBase      = apvts.getRawParameterValue ("smp_sl_base");
    vp.sampler.slicerChoke     = apvts.getRawParameterValue ("smp_sl_choke");
    vp.sampler.sliceSlot       = &samplerSliceSlot;
    vp.sampler.slicerVoiceGen  = &slicerVoiceGen;
    vp.sampler.dispActiveSlice = &samplerActiveSlice;
    vp.sampler.ftype           = apvts.getRawParameterValue ("smp_ftype");
    vp.sampler.cutoff          = apvts.getRawParameterValue ("smp_cutoff");
    vp.sampler.resonance       = apvts.getRawParameterValue ("smp_resonance");
    vp.sampler.envamt          = apvts.getRawParameterValue ("smp_envamt");
    vp.sampler.keytrack        = apvts.getRawParameterValue ("smp_keytrack");
    vp.sampler.drive           = apvts.getRawParameterValue ("smp_drive");
    vp.sampler.morph           = apvts.getRawParameterValue ("smp_cf_morph");
    vp.sampler.customStore     = &samplerCustomFilter;
    vp.sampler.attack          = apvts.getRawParameterValue ("smp_attack");
    vp.sampler.decay           = apvts.getRawParameterValue ("smp_decay");
    vp.sampler.sustain         = apvts.getRawParameterValue ("smp_sustain");
    vp.sampler.release         = apvts.getRawParameterValue ("smp_release");
    vp.sampler.fattack         = apvts.getRawParameterValue ("smp_fattack");
    vp.sampler.fdecay          = apvts.getRawParameterValue ("smp_fdecay");
    vp.sampler.fsustain        = apvts.getRawParameterValue ("smp_fsustain");
    vp.sampler.frelease        = apvts.getRawParameterValue ("smp_frelease");
    vp.sampler.data            = samplerData;
    vp.sampler.dispPlayhead01  = &samplerPlayhead01;
    vp.sampler.dispFilter      = &samplerFilterDisplay;
    vp.samplerArpRoute         = arpSystem.getSamplerRoutePtr();

    auditionParams = vp.sampler;
    auditionParams.pan = nullptr; // el PAN global del bus se aplica en processBlock()
    auditionParams.isAudition = true;

    rebuildSamplerSlices (16);

    {
        const size_t sIdx = (size_t) (diffrakt::kNumLayers * diffrakt::kNumSlots + 1);
        unitBusBuffers[sIdx].setSize (2, 2048);
        vp.samplerBusBuffer = &unitBusBuffers[sIdx];
        unitOnRaws[sIdx] = vp.sampler.on;
        unitPanRaws[sIdx] = apvts.getRawParameterValue ("smp_pan");
        for (int fx = 0; fx < 10; ++fx)
            unitFxRaws[sIdx][(size_t) fx] = apvts.getRawParameterValue ("smp_fx" + juce::String (fx));
        for (int fx = 0; fx < 10; ++fx)
            unitFxAmtRaws[sIdx][(size_t) fx] = apvts.getRawParameterValue ("smp_fxmix" + juce::String (fx));
    }

    vp.bpm = &hostBpm;
    vp.pbRange = apvts.getRawParameterValue ("pbRange");
    vp.lastNote = &lastNote;
    vp.noteCounter = &noteCounter;
    vp.tuningTable = globalTuning.activeTablePtr();
    vp.noise.tuningTable = vp.tuningTable;
    vp.sampler.tuningTable = vp.tuningTable;
    noiseParams.tuningTable = vp.tuningTable;
    auditionParams.tuningTable = vp.tuningTable;

    for (int l = 0; l < kNumLfos; ++l)
    {
        juce::String n (l + 1);
        vp.lfoWave[l]       = apvts.getRawParameterValue ("lfo" + n + "wave");
        vp.lfoRate[l]       = apvts.getRawParameterValue ("lfo" + n + "rate");
        vp.lfoSync[l]       = apvts.getRawParameterValue ("lfo" + n + "sync");
        vp.lfoAmt[l]        = apvts.getRawParameterValue ("lfo" + n + "amt");
        vp.lfoAmtUni[l]     = apvts.getRawParameterValue ("lfo" + n + "amtuni");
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
    msegEngine = std::make_unique<MsegEngine> (apvts);
    vp.msegEngine     = msegEngine.get();

    globalLfo.setParams (vp);
    arpSystem.bindParameters (apvts);
    effectChain.setLastNotePtr (&lastNote);
    effectChain.setModule (EffectId::Distortion, std::make_unique<DistortionModule> (apvts));
    effectChain.setModule (EffectId::Equalizer,  std::make_unique<EqModule> (apvts));
    effectChain.setModule (EffectId::Chorus,     std::make_unique<ChorusModule> (apvts));
    effectChain.setModule (EffectId::Phaser,     std::make_unique<PhaserModule> (apvts));
    effectChain.setModule (EffectId::Flanger,    std::make_unique<FlangerModule> (apvts));
    effectChain.setModule (EffectId::RingMod,    std::make_unique<RingModModule> (apvts));
    effectChain.setModule (EffectId::Reverb,     std::make_unique<ReverbModule> (apvts));
    effectChain.setModule (EffectId::Compressor, std::make_unique<CompressorModule> (apvts));

    for (int i = 0; i < kNumVoices; ++i)
    {
        auto* v = new SynthVoice (vp);
        v->setNoiseVoiceSeed (static_cast<std::uint32_t> (i + 1));
        synth.addVoice (v);
    }

    for (int layer = 0; layer < diffrakt::kNumLayers; ++layer)
    {
        for (int slot = 0; slot < diffrakt::kNumSlots; ++slot)
        {
            frakmentsStores[(size_t) layer][(size_t) slot].onSnapshotReady = [this, layer, slot] (std::shared_ptr<const frakments::Snapshot> snap)
            {
                const juce::ScopedLock sl (getCallbackLock());
                for (int i = 0; i < synth.getNumVoices(); ++i)
                {
                    if (auto* voice = dynamic_cast<SynthVoice*> (synth.getVoice (i)))
                        voice->setFrakmentsSnapshot (layer, slot, snap);
                }
            };

            frakmentsStores[(size_t) layer][(size_t) slot].onPreviewStart = [this] (const frakments::Fragment& frag)
            {
                frkPreview.trigger (frag);
            };

            frakmentsStores[(size_t) layer][(size_t) slot].onPreviewStop = [this]
            {
                frkPreview.release();
            };
        }
    }

    synth.addSound (new SynthSound());
    undoManager.clearUndoHistory();
}

juce::AudioProcessorValueTreeState::ParameterLayout MiSinteProcessor::createLayout()
{
    return diffrakt_layout::createLayout();
}

void MiSinteProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    synth.setCurrentPlaybackSampleRate (sampleRate);
    noiseEngine.prepare (sampleRate);
    auditionVoice.setSampleRate (sampleRate);
    frkPreview.prepare (sampleRate);

    for (auto& row : filterDisplays)
        for (auto& d : row)
            d.sampleRate.store ((float) sampleRate, std::memory_order_relaxed);
    noiseFilterDisplay.sampleRate.store ((float) sampleRate, std::memory_order_relaxed);
    samplerFilterDisplay.sampleRate.store ((float) sampleRate, std::memory_order_relaxed);

    const int safeBlock = juce::jmax (8192, samplesPerBlock);
    for (auto& b : unitBusBuffers)
    {
        b.setSize (2, safeBlock, false, true, true);
        b.clear();
    }
    fxSendBuffer.setSize (2, safeBlock, false, true, true);
    fxSendBuffer.clear();
    effectChain.getSequencer().prepare (sampleRate);
    unitShare = {};
    heldKeys.reset();
    unitPanGains.fill ({ 1.0f, 0.0f, 0.0f, 1.0f });
    unitAmt = {};
    fxReturn.fill (1.0f);

    globalLfo.prepare (sampleRate);
    msegEngine->prepare (sampleRate, samplesPerBlock);
    arpSystem.prepare (sampleRate, samplesPerBlock);
    arpNoiseMidi.ensureSize (4096);
    scaledMidiScratch.ensureSize (4096);
    arpMidiScratch.ensureSize (4096);
    scaleNoteMap.reset();
    monoNoteStack.clear();
    monoRootNote = -1;
    activeOutNoteCounts.fill (0);
    globalTuning.setActivePitchClassMask (0u);
    lastTuningPreset = -1;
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

    int keyTrigger = -1;
    for (const auto metadata : midi)
    {
        const auto msg = metadata.getMessage();
        if (msg.isNoteOn())
        {
            if (heldKeys.none() && keyTrigger < 0)
                keyTrigger = metadata.samplePosition;
            heldKeys.set ((size_t) msg.getNoteNumber());
        }
        else if (msg.isNoteOff())
            heldKeys.reset ((size_t) msg.getNoteNumber());
        else if (msg.isAllNotesOff() || msg.isAllSoundOff())
            heldKeys.reset();
    }
    effectChain.setKeyTrigger (keyTrigger);

    float currentBpm = 120.0f;
    arp_core::ArpTransportInfo transport;
    if (auto* hostPlayHead = getPlayHead())
    {
        if (auto pos = hostPlayHead->getPosition())
        {
            const double ppq = pos->getPpqPosition().orFallback (0.0);
            const bool hasPpq = pos->getPpqPosition().hasValue();
            const bool isPlaying = pos->getIsPlaying();
            effectChain.setTransport (ppq, isPlaying && hasPpq);
            transport.hasPpq = hasPpq;
            transport.isPlaying = isPlaying;
            transport.ppqPosition = ppq;
            transport.isLooping = pos->getIsLooping();
            if (auto loop = pos->getLoopPoints())
            {
                transport.loopStartPpq = loop->ppqStart;
                transport.loopEndPpq = loop->ppqEnd;
            }
            if (auto bpm = pos->getBpm())
                currentBpm = juce::jlimit (20.0f, 300.0f, static_cast<float> (*bpm));
        }
    }
    transport.bpm = (double) currentBpm;
    hostBpm.store (currentBpm, std::memory_order_relaxed);

    const bool tunOn = apvts.getRawParameterValue ("tuning_on")->load (std::memory_order_relaxed) > 0.5f;
    const int tunPreset = juce::jlimit (0, static_cast<int> (diffrakt::TuningPresetId::UserScala),
                                        juce::roundToInt (apvts.getRawParameterValue ("tuning_preset")->load (std::memory_order_relaxed)));
    const float tunRef = apvts.getRawParameterValue ("tuning_ref_hz")->load (std::memory_order_relaxed);
    const int scaleBase = juce::jlimit (0, 11, juce::roundToInt (apvts.getRawParameterValue ("scale_base")->load (std::memory_order_relaxed)));
    if (tunOn != lastTuningOn || tunPreset != lastTuningPreset
        || std::abs (tunRef - lastTuningRefHz) > 0.01f || scaleBase != lastScaleBase)
    {
        lastTuningOn = tunOn;
        lastTuningPreset = tunPreset;
        lastTuningRefHz = tunRef;
        lastScaleBase = scaleBase;
        globalTuning.update (tunOn, static_cast<diffrakt::TuningPresetId> (tunPreset),
                             static_cast<double> (tunRef), scaleBase, true, nullptr);
        const auto* tbl = globalTuning.activeTablePtr();
        noiseParams.tuningTable = tbl;
        auditionParams.tuningTable = tbl;
        for (int v = 0; v < synth.getNumVoices(); ++v)
            if (auto* voice = dynamic_cast<SynthVoice*> (synth.getVoice (v)))
                voice->setTuningTable (tbl);
    }

    const int voiceModeIdx = juce::jlimit (0, 6, juce::roundToInt (apvts.getRawParameterValue ("voice_mode")->load (std::memory_order_relaxed)));
    const auto vm = diffrakt::getVoiceModeInfo (voiceModeIdx);
    const int maxPoly = vm.maxPoly;
    if (voiceModeIdx != lastVoiceModeIdx)
    {
        lastVoiceModeIdx = voiceModeIdx;
        monoNoteStack.clear();
        scaleNoteMap.reset();
        monoRootNote = -1;
        activeOutNoteCounts.fill (0);
        globalTuning.setActivePitchClassMask (0u);
    }
    synth.setMaxPolyphony (maxPoly);

    // Preprocesado global SCALE + ActiveNoteMap (anti-stuck-notes) + Mono / Mono Legato
    {
        diffrakt::ScaleState scaleState;
        scaleState.enabled   = apvts.getRawParameterValue ("scale_on")->load (std::memory_order_relaxed) > 0.5f;
        scaleState.mask12    = static_cast<uint16_t> (juce::jlimit (0, 4095, juce::roundToInt (apvts.getRawParameterValue ("scale_mask")->load (std::memory_order_relaxed))));
        scaleState.base      = scaleBase;
        scaleState.transpose = juce::jlimit (-36, 36, juce::roundToInt (apvts.getRawParameterValue ("scale_transpose")->load (std::memory_order_relaxed)));
        scaleState.lowest    = juce::jlimit (0, 127, juce::roundToInt (apvts.getRawParameterValue ("scale_lowest")->load (std::memory_order_relaxed)));
        scaleState.range     = juce::jlimit (0, 127, juce::roundToInt (apvts.getRawParameterValue ("scale_range")->load (std::memory_order_relaxed)));
        scaleState.fold      = apvts.getRawParameterValue ("scale_fold")->load (std::memory_order_relaxed) > 0.5f;
        scaleState.snapMode  = 0;

        bool anyMelodicOscOn = false;
        for (int layer = 0; layer < diffrakt::kNumLayers && ! anyMelodicOscOn; ++layer)
            for (int slot = 0; slot < diffrakt::kNumSlots; ++slot)
            {
                const auto idx = (size_t) (layer * diffrakt::kNumSlots + slot);
                const auto stRaw = apvts.getRawParameterValue (diffrakt::unitPrefix (layer, slot) + "slot_type");
                const bool assigned = (stRaw != nullptr) && (diffrakt::slotTypeToOscKind (juce::roundToInt (stRaw->load (std::memory_order_relaxed))) != diffrakt::OscEmpty);
                if (assigned && unitOnRaws[idx] != nullptr && unitOnRaws[idx]->load (std::memory_order_relaxed) > 0.5f)
                {
                    anyMelodicOscOn = true;
                    break;
                }
            }
        const bool smpOn     = apvts.getRawParameterValue ("smp_on")->load (std::memory_order_relaxed) > 0.5f;
        const bool smpSlicer = apvts.getRawParameterValue ("smp_slicer")->load (std::memory_order_relaxed) > 0.5f;
        const int  smpSlMode = juce::roundToInt (apvts.getRawParameterValue ("smp_sl_mode")->load (std::memory_order_relaxed));
        const bool slicerBypass = (smpOn && smpSlicer && smpSlMode == 1 && ! anyMelodicOscOn);

        auto findActiveStream0Voice = [this]() -> SynthVoice*
        {
            for (int v = 0; v < synth.getNumVoices(); ++v)
                if (auto* voice = dynamic_cast<SynthVoice*> (synth.getVoice (v)))
                    if (voice->isVoiceActive() && voice->getOwnerStream() == 0)
                        return voice;
            return nullptr;
        };

        auto trackNoteOn = [this] (int note) noexcept
        {
            const auto n = (size_t) juce::jlimit (0, 127, note);
            if (activeOutNoteCounts[n] < 65535u)
                ++activeOutNoteCounts[n];
        };
        auto trackNoteOff = [this] (int note) noexcept
        {
            const auto n = (size_t) juce::jlimit (0, 127, note);
            if (activeOutNoteCounts[n] > 0u)
                --activeOutNoteCounts[n];
        };

        scaledMidiScratch.clear();
        arpMidiScratch.clear();
        for (const auto metadata : midi)
        {
            const auto msg = metadata.getMessage();
            const int samplePos = metadata.samplePosition;

            if (msg.isNoteOn() && msg.getVelocity() > 0)
            {
                const int ch = msg.getChannel();
                const int rawNote = msg.getNoteNumber();
                const float vel = msg.getFloatVelocity();
                const auto q = diffrakt::quantizeMidiNote (rawNote, scaleState, slicerBypass);
                if (q.bypassed)
                    globalTuning.flagBypassPulse();
                if (q.silent)
                    continue;

                // Los motores ARP/SEQ reciben siempre cada pulsacion fisica cuantizada (sin colapsar por Mono/Legato)
                arpMidiScratch.addEvent (juce::MidiMessage::noteOn (ch, q.outNote, vel), samplePos);

                if (vm.isMono)
                {
                    const bool hadHeld = ! monoNoteStack.empty();
                    const int prevOut = hadHeld ? monoNoteStack.top().outNote : -1;
                    monoNoteStack.push (rawNote, q.outNote, vel);
                    scaleNoteMap.recordNoteOn (ch, rawNote, q.outNote);
                    trackNoteOn (q.outNote);

                    if (vm.isLegato && hadHeld)
                    {
                        if (auto* lv = findActiveStream0Voice())
                        {
                            lv->triggerLegato (q.outNote, vel, vel, -1.0f);
                            continue;
                        }
                    }

                    if (! vm.isLegato && hadHeld && prevOut >= 0)
                        scaledMidiScratch.addEvent (juce::MidiMessage::noteOff (ch, prevOut, 0.0f), samplePos);

                    monoRootNote = q.outNote;
                    monoRootChannel = ch;
                    scaledMidiScratch.addEvent (juce::MidiMessage::noteOn (ch, q.outNote, vel), samplePos);
                }
                else
                {
                    scaleNoteMap.recordNoteOn (ch, rawNote, q.outNote);
                    trackNoteOn (q.outNote);
                    scaledMidiScratch.addEvent (juce::MidiMessage::noteOn (ch, q.outNote, vel), samplePos);
                }
            }
            else if (msg.isNoteOff() || (msg.isNoteOn() && msg.getVelocity() == 0))
            {
                const int ch = msg.getChannel();
                const int rawNote = msg.getNoteNumber();
                const int mappedOut = scaleNoteMap.consumeNoteOff (ch, rawNote);
                const int releaseNote = (mappedOut >= 0) ? mappedOut : rawNote;

                // Los motores ARP/SEQ reciben siempre cada liberacion fisica correspondiente (sin colapsar por Mono/Legato)
                arpMidiScratch.addEvent (juce::MidiMessage::noteOff (ch, releaseNote, 0.0f), samplePos);

                if (vm.isMono)
                {
                    const bool wasTop = monoNoteStack.removeByRaw (rawNote);
                    if (mappedOut >= 0)
                        trackNoteOff (mappedOut);

                    if (monoNoteStack.empty())
                    {
                        const int offNote = (vm.isLegato && monoRootNote >= 0) ? monoRootNote : releaseNote;
                        const int offCh   = (vm.isLegato && monoRootNote >= 0) ? monoRootChannel : ch;
                        scaledMidiScratch.addEvent (juce::MidiMessage::noteOff (offCh, offNote, 0.0f), samplePos);
                        monoRootNote = -1;
                    }
                    else if (wasTop)
                    {
                        const auto& nextTop = monoNoteStack.top();
                        if (vm.isLegato)
                        {
                            if (auto* lv = findActiveStream0Voice())
                                lv->triggerLegato (nextTop.outNote, nextTop.velocity, nextTop.velocity, -1.0f);
                        }
                        else
                        {
                            scaledMidiScratch.addEvent (juce::MidiMessage::noteOff (ch, releaseNote, 0.0f), samplePos);
                            monoRootNote = nextTop.outNote;
                            monoRootChannel = ch;
                            scaledMidiScratch.addEvent (juce::MidiMessage::noteOn (ch, nextTop.outNote, nextTop.velocity), samplePos);
                        }
                    }
                }
                else
                {
                    if (mappedOut >= 0)
                        trackNoteOff (mappedOut);
                    scaledMidiScratch.addEvent (juce::MidiMessage::noteOff (ch, releaseNote, 0.0f), samplePos);
                }
            }
            else if (msg.isAllNotesOff() || msg.isAllSoundOff())
            {
                monoNoteStack.clear();
                scaleNoteMap.reset();
                monoRootNote = -1;
                activeOutNoteCounts.fill (0);
                arpMidiScratch.addEvent (msg, samplePos);
                scaledMidiScratch.addEvent (msg, samplePos);
            }
            else
            {
                scaledMidiScratch.addEvent (msg, samplePos);
            }
        }
        midi.swapWith (scaledMidiScratch);

        uint16_t pcMask = 0u;
        for (int n = 0; n < 128; ++n)
            if (activeOutNoteCounts[(size_t) n] > 0u)
                pcMask |= static_cast<uint16_t> (1u << (n % 12));
        globalTuning.setActivePitchClassMask (pcMask);
    }

    int activeVoicesNow = 0;
    for (int v = 0; v < synth.getNumVoices(); ++v)
        if (synth.getVoice (v)->isVoiceActive())
            ++activeVoicesNow;

    int retrigSample = -1;
    if (activeVoicesNow == 0)
    {
        for (const auto metadata : midi)
        {
            if (metadata.getMessage().isNoteOn())
            {
                retrigSample = metadata.samplePosition;
                break;
            }
        }
    }

    chordCapture.process (midi, buffer.getNumSamples(), getSampleRate(), userChord);
    globalLfo.renderBlock (buffer.getNumSamples(), retrigSample);
    msegEngine->processBlock (midi, buffer.getNumSamples(), currentBpm);
    const MsegEngine::ScopedModulation msegModulation (*msegEngine);

    const int numSamples = buffer.getNumSamples();
    for (auto& b : unitBusBuffers)
        if (b.getNumSamples() >= numSamples)
            b.clear (0, numSamples);

    arpNoiseMidi.clear();
    arpSystem.processBlock (synth, buffer, midi, transport, maxPoly, arpNoiseMidi, &arpMidiScratch);

    // Captura real post-filtro de NOISE (solo cuando el osciloscopio esta visible y activo)
    {
        const size_t nIdx = (size_t) (diffrakt::kNumLayers * diffrakt::kNumSlots);
        if (unitBusBuffers[nIdx].getNumSamples() >= numSamples)
            noiseScopeBuffer.pushStereo (unitBusBuffers[nIdx].getReadPointer (0),
                                         unitBusBuffers[nIdx].getReadPointer (1),
                                         numSamples);
    }

    // Audicion lock-free al pinchar sobre una slice (funciona incluso con el DAW parado)
    {
        const uint32_t trigSeq = samplerSliceSlot.audition.triggerSeq.load (std::memory_order_acquire);
        if (trigSeq != lastAuditionTriggerSeq)
        {
            lastAuditionTriggerSeq = trigSeq;
            const int idx   = samplerSliceSlot.audition.sliceIndex.load (std::memory_order_relaxed);
            const float vel = samplerSliceSlot.audition.velocity.load (std::memory_order_relaxed);
            auditionVoice.startAuditionSlice (idx, vel, auditionParams);
        }

        const uint32_t stopSeq = samplerSliceSlot.audition.stopSeq.load (std::memory_order_acquire);
        if (stopSeq != lastAuditionStopSeq)
        {
            lastAuditionStopSeq = stopSeq;
            auditionVoice.stopAuditionSoftly();
        }

        const size_t sIdx = (size_t) (diffrakt::kNumLayers * diffrakt::kNumSlots + 1);
        if (auditionVoice.isActive() && unitBusBuffers[sIdx].getNumSamples() >= numSamples)
        {
            juce::AudioBuffer<float> smpView (unitBusBuffers[sIdx].getArrayOfWritePointers(), 2, numSamples);
            auditionVoice.renderChunk (auditionParams, smpView, 0, numSamples, false);
        }
    }

    int activeAfter = 0;
    for (int v = 0; v < synth.getNumVoices(); ++v)
        if (synth.getVoice (v)->isVoiceActive())
            ++activeAfter;
    if (activeAfter == 0)
    {
        const bool audActive = auditionVoice.isActive();
        samplerPlayhead01.store (audActive ? samplerSliceSlot.auditionPlayhead01.load (std::memory_order_relaxed) : -1.0f,
                                 std::memory_order_relaxed);
        samplerActiveSlice.store (audActive ? samplerSliceSlot.auditionActiveSlice.load (std::memory_order_relaxed) : -1,
                                  std::memory_order_relaxed);
    }
    for (auto& row : wtDisplays)
        for (auto& d : row)
            d.activeVoices.store (activeAfter, std::memory_order_relaxed);
    for (int layer = 0; layer < diffrakt::kNumLayers; ++layer)
    {
        for (int slot = 0; slot < diffrakt::kNumSlots; ++slot)
        {
            frakmentsStores[(size_t) layer][(size_t) slot].display.activeVoices.store (activeAfter, std::memory_order_relaxed);
            if (activeAfter == 0)
                frakmentsStores[(size_t) layer][(size_t) slot].display.playhead01.store (-1.0f, std::memory_order_relaxed);
        }
    }

    buffer.clear (0, numSamples);

    std::array<std::array<float, 10>, kNumRoutingUnits> amtFrom {}, amtTo {};
    std::array<std::uint16_t, kNumRoutingUnits> unitMasks {};
    std::array<bool, kNumRoutingUnits> unitHasSignal {};

    for (size_t u = 0; u < (size_t) kNumRoutingUnits; ++u)
    {
        if (unitBusBuffers[u].getNumSamples() < numSamples)
            continue;

        const bool isOn = (unitOnRaws[u] != nullptr) && (unitOnRaws[u]->load (std::memory_order_relaxed) > 0.5f);
        const float mag = unitBusBuffers[u].getMagnitude (0, numSamples);
        if (! isOn && mag < 1.0e-7f)
            continue;

        {
            const float pan = unitPanRaws[u] != nullptr ? unitPanRaws[u]->load (std::memory_order_relaxed) : 0.0f;
            std::array<float, 4> target {};
            ns_dsp::computeStereoPanMatrix (pan, target[0], target[1], target[2], target[3]);

            auto gain = unitPanGains[u];
            std::array<float, 4> step {};
            for (size_t k = 0; k < 4; ++k)
                step[k] = (target[k] - gain[k]) / (float) juce::jmax (1, numSamples);

            auto* left  = unitBusBuffers[u].getWritePointer (0);
            auto* right = unitBusBuffers[u].getWritePointer (1);
            for (int i = 0; i < numSamples; ++i)
            {
                for (size_t k = 0; k < 4; ++k)
                    gain[k] += step[k];

                const float inL = left[i], inR = right[i];
                left[i]  = gain[0] * inL + gain[1] * inR;
                right[i] = gain[2] * inL + gain[3] * inR;
            }
            unitPanGains[u] = target;
        }

        std::uint16_t m = 0;
        for (size_t fx = 0; fx < 10; ++fx)
        {
            const bool button = unitFxRaws[u][fx] != nullptr && unitFxRaws[u][fx]->load (std::memory_order_relaxed) > 0.5f;
            const float knob = unitFxAmtRaws[u][fx] != nullptr
                ? juce::jlimit (0.0f, 1.0f, unitFxAmtRaws[u][fx]->load (std::memory_order_relaxed))
                : 1.0f;

            amtFrom[u][fx] = unitAmt[u][fx];
            amtTo[u][fx] = button ? knob : 0.0f;
            unitAmt[u][fx] = amtTo[u][fx];

            if (amtFrom[u][fx] > 0.0f || amtTo[u][fx] > 0.0f)
                m |= (std::uint16_t) (1u << fx);
        }

        if (m == 0)
        {
            buffer.addFrom (0, 0, unitBusBuffers[u], 0, 0, numSamples);
            buffer.addFrom (1, 0, unitBusBuffers[u], 1, 0, numSamples);
        }
        else
        {
            unitMasks[u] = m;
            unitHasSignal[u] = true;
        }
    }

    auto& sequencer = effectChain.getSequencer();
    sequencer.beginBlock (numSamples, static_cast<double> (currentBpm), heldKeys.any());

    const auto order = effectChain.getOrder();
    for (size_t step = 0; step < order.size(); ++step)
    {
        const size_t fxId = order[step];
        const std::uint16_t bit = (std::uint16_t) (1u << fxId);

        juce::AudioBuffer<float> send (fxSendBuffer.getArrayOfWritePointers(), 2, numSamples);
        send.clear();

        float highest = 0.0f;
        int countInFx = 0;
        for (size_t u = 0; u < (size_t) kNumRoutingUnits; ++u)
        {
            if (unitHasSignal[u] && (unitMasks[u] & bit) != 0)
            {
                highest = juce::jmax (highest, amtTo[u][fxId]);
                ++countInFx;
            }
        }
        const float returnFrom = fxReturn[fxId];
        const float returnTo = highest > 0.0f ? highest : returnFrom;
        fxReturn[fxId] = returnTo;

        std::array<float, kNumRoutingUnits> energy {};
        float totalEnergy = 0.0f;
        float previousSum = 0.0f;

        for (size_t u = 0; u < (size_t) kNumRoutingUnits; ++u)
        {
            if (! (unitHasSignal[u] && (unitMasks[u] & bit) != 0))
                continue;

            auto& bus = unitBusBuffers[u];
            const float in0 = juce::jmin (1.0f, amtFrom[u][fxId] / returnFrom);
            const float in1 = juce::jmin (1.0f, amtTo[u][fxId] / returnTo);

            energy[u] = amtTo[u][fxId] * (bus.getRMSLevel (0, 0, numSamples) + bus.getRMSLevel (1, 0, numSamples));
            totalEnergy += energy[u];
            previousSum += unitShare[u][fxId];

            for (int ch = 0; ch < 2; ++ch)
            {
                send.addFromWithRamp (ch, 0, bus.getReadPointer (ch), numSamples, in0, in1);
                bus.applyGainRamp (ch, 0, numSamples, 1.0f - amtFrom[u][fxId], 1.0f - amtTo[u][fxId]);
            }
        }

        sequencer.processEffect ((int) fxId, send, [&] (juce::AudioBuffer<float>& part)
        {
            effectChain.processSingleEffect (part, (EffectId) fxId, static_cast<double> (currentBpm));
        });

        if (countInFx == 0)
        {
            buffer.addFrom (0, 0, send, 0, 0, numSamples, returnTo);
            buffer.addFrom (1, 0, send, 1, 0, numSamples, returnTo);
        }

        for (size_t u = 0; u < (size_t) kNumRoutingUnits; ++u)
        {
            if (! (unitHasSignal[u] && (unitMasks[u] & bit) != 0))
            {
                unitShare[u][fxId] = 0.0f;
                continue;
            }

            const float from = previousSum > 1.0e-6f ? unitShare[u][fxId] / previousSum
                                                     : 1.0f / (float) countInFx;
            const float to = totalEnergy > 1.0e-6f ? energy[u] / totalEnergy : from;
            unitShare[u][fxId] = to;

            for (int ch = 0; ch < 2; ++ch)
                unitBusBuffers[u].addFromWithRamp (ch, 0, send.getReadPointer (ch), numSamples,
                                                   from * returnFrom, to * returnTo);
        }
    }

    for (size_t u = 0; u < (size_t) kNumRoutingUnits; ++u)
    {
        if (unitHasSignal[u])
        {
            buffer.addFrom (0, 0, unitBusBuffers[u], 0, 0, numSamples);
            buffer.addFrom (1, 0, unitBusBuffers[u], 1, 0, numSamples);
        }
    }
    frkPreview.process (buffer);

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

void MiSinteProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    state.setProperty ("filterSchemaVersion", 2, nullptr);
    state.setProperty ("voiceModeSchemaVersion", 1, nullptr);

    for (int layer = 0; layer < diffrakt::kNumLayers; ++layer)
    {
        for (int slot = 0; slot < diffrakt::kNumSlots; ++slot)
        {
            const auto suf = "_" + juce::String (layer) + "_" + juce::String (slot);
            state.setProperty ("granularPath" + suf, granularPath[(size_t) layer][(size_t) slot], nullptr);
            state.setProperty ("frakmentsPath" + suf,  frakmentsStores[(size_t) layer][(size_t) slot].getSamplePath(), nullptr);
            state.setProperty ("frakmentsNodes" + suf, frakmentsStores[(size_t) layer][(size_t) slot].serialiseNodes(), nullptr);
        }
    }

    // Estado del Sampler, cortes personalizados, tune/pan por slice y modo Stretch (compatible con presets antiguos)
    state.setProperty ("samplerPath", samplerPath, nullptr);
    {
        const juce::ScopedLock sl (multiEditLock);
        state.setProperty ("multiPath", multiPath, nullptr);
        state.setProperty ("multiState", multiStateXml, nullptr);
    }
    state.setProperty ("multiMiddleC", multiMiddleC.load(), nullptr);
    state.setProperty ("smpPitchMode", samplerSliceSlot.pitchMode.load (std::memory_order_relaxed), nullptr);
    {
        SliceTable curSlices;
        if (samplerSliceSlot.copyCurrent (curSlices))
        {
            if (curSlices.isCustom)
                state.setProperty ("samplerSliceMarkers", slicer::serialiseMarkers (curSlices), nullptr);
            if (curSlices.hasCustomMeta())
                state.setProperty ("smpSliceMeta", slicer::serialiseSliceMeta (curSlices), nullptr);
        }
    }

    for (int layer = 0; layer < diffrakt::kNumLayers; ++layer)
        for (int slot = 0; slot < diffrakt::kNumSlots; ++slot)
            state.setProperty ("cfUnit_" + juce::String (layer) + "_" + juce::String (slot),
                               unitCustomFilters[(size_t) layer][(size_t) slot].serialiseBothSlots(), nullptr);
    state.setProperty ("cfNoise", noiseCustomFilter.serialiseBothSlots(), nullptr);
    state.setProperty ("cfSampler", samplerCustomFilter.serialiseBothSlots(), nullptr);

    arpSystem.saveState (state);

    std::unique_ptr<juce::XmlElement> xml (state.createXml());
    copyXmlToBinary (*xml, destData);
}

void MiSinteProcessor::setStateInformation (const void* data, int size)
{
    std::unique_ptr<juce::XmlElement> xml (getXmlFromBinary (data, size));
    if (xml != nullptr && xml->hasTagName (apvts.state.getType()))
    {
        auto restored = juce::ValueTree::fromXml (*xml);

        if (! restored.hasProperty ("filterSchemaVersion"))
        {
            for (int i = 0; i < restored.getNumChildren(); ++i)
            {
                auto parameter = restored.getChild (i);
                if (! parameter.hasProperty ("id") || ! parameter.hasProperty ("value"))
                    continue;

                const auto id = parameter.getProperty ("id").toString();
                if (! id.endsWith ("ftype"))
                    continue;

                const int oldIndex = (int) parameter.getProperty ("value");
                int newIndex = oldIndex;
                switch (oldIndex)
                {
                    case 11: newIndex = 0;  break;
                    case 12: newIndex = 11; break;
                    case 13: newIndex = 12; break;
                    case 14: newIndex = 0;  break;
                    case 15: newIndex = 0;  break;
                    case 16: newIndex = 13; break;
                    default: break;
                }
                parameter.setProperty ("value", newIndex, nullptr);
            }
            restored.setProperty ("filterSchemaVersion", 2, nullptr);
        }

        if (! restored.hasProperty ("voiceModeSchemaVersion"))
        {
            bool hasVoiceMode = false;
            int legacyPolyIdx = -1;
            for (int i = 0; i < restored.getNumChildren(); ++i)
            {
                auto child = restored.getChild (i);
                if (! child.hasProperty ("id") || ! child.hasProperty ("value"))
                    continue;
                const auto id = child.getProperty ("id").toString();
                if (id == "voice_mode")
                    hasVoiceMode = true;
                else if (id == "polyphony")
                    legacyPolyIdx = juce::roundToInt ((double) child.getProperty ("value"));
            }
            if (! hasVoiceMode && legacyPolyIdx >= 0)
            {
                juce::ValueTree vmNode ("PARAM");
                vmNode.setProperty ("id", "voice_mode", nullptr);
                vmNode.setProperty ("value", diffrakt::migrateLegacyPolyphonyIndex (legacyPolyIdx), nullptr);
                restored.appendChild (vmNode, nullptr);
            }
            restored.setProperty ("voiceModeSchemaVersion", 1, nullptr);
        }

        apvts.replaceState (restored);
        lastTuningPreset = -1;
        effectChain.getSequencer().load();
        msegEngine->load();
        arpSystem.loadState (restored);

        for (int layer = 0; layer < diffrakt::kNumLayers; ++layer)
        {
            for (int slot = 0; slot < diffrakt::kNumSlots; ++slot)
            {
                const auto suf = "_" + juce::String (layer) + "_" + juce::String (slot);
                const auto path = restored.getProperty ("granularPath" + suf).toString();
                if (path.isNotEmpty())
                {
                    const juce::File f (path);
                    if (f.existsAsFile())
                        loadGranularFile (layer, slot, f, false);
                }

                frakmentsStores[(size_t) layer][(size_t) slot].resetToDefault();
                const auto frkPath = restored.getProperty ("frakmentsPath" + suf).toString();
                if (frkPath.isNotEmpty())
                {
                    const juce::File f (frkPath);
                    if (f.existsAsFile())
                        loadFrakmentsFile (layer, slot, f, false);
                }
                const auto frkNodes = restored.getProperty ("frakmentsNodes" + suf).toString();
                if (frkNodes.isNotEmpty())
                    frakmentsStores[(size_t) layer][(size_t) slot].deserialiseNodes (frkNodes);
            }
        }

        // Restaura el sample, cortes, tune/pan por slice y modo Stretch (si existen)
        {
            multiLoader.clear ([this] (MultisampleLoader::InstrumentPtr i) { loadedMultisample (std::move (i)); });
            multiMiddleC = juce::jlimit (3, 4, (int) restored.getProperty ("multiMiddleC", 3));
            {
                const auto path = restored.getProperty ("multiPath").toString();
                const auto xml = restored.getProperty ("multiState").toString();
                const auto done = [this, xml] (MultisampleLoader::InstrumentPtr i)
                {
                    const bool incomplete = i != nullptr && i->missingFiles > 0;
                    loadedMultisample (std::move (i), incomplete ? xml : juce::String());
                };
                const juce::ScopedLock sl (multiEditLock);
                multiPath = path;
                multiStateXml = xml;
                if (xml.isNotEmpty())
                    multiLoader.restore (xml, done);
                else if (path.isNotEmpty() && juce::File (path).isDirectory())
                    multiLoader.load (juce::File (path), multiMiddleC.load(), done);
            }

            const auto smpPath    = restored.getProperty ("samplerPath").toString();
            const auto smpMarkers = restored.getProperty ("samplerSliceMarkers").toString();
            const auto smpMeta    = restored.getProperty ("smpSliceMeta").toString();
            const int  smpPMode   = restored.hasProperty ("smpPitchMode")
                                        ? juce::jlimit (0, 2, (int) restored.getProperty ("smpPitchMode"))
                                        : 0;
            samplerSliceSlot.pitchMode.store (smpPMode, std::memory_order_relaxed);

            if (smpPath.isNotEmpty())
            {
                const juce::File smpFile (smpPath);
                if (smpFile.existsAsFile())
                    loadSamplerFile (smpFile, false);
            }

            SliceTable customSlices;
            if (smpMarkers.isNotEmpty() && slicer::deserialiseMarkers (smpMarkers, customSlices))
            {
                if (smpMeta.isNotEmpty())
                    slicer::deserialiseSliceMeta (smpMeta, customSlices);
                publishSamplerSlices (customSlices, false);
                lastAutoSliceCount = customSlices.count;
                suppressNextAutoReslice = false;
            }
            else if (auto* scRaw = apvts.getRawParameterValue ("smp_sl_count"))
            {
                rebuildSamplerSlices (juce::jlimit (SliceTable::kMinSlices, SliceTable::kMaxSlices,
                                                    juce::roundToInt (scRaw->load (std::memory_order_relaxed))));
                if (smpMeta.isNotEmpty())
                {
                    SliceTable cur;
                    if (samplerSliceSlot.copyCurrent (cur))
                    {
                        slicer::deserialiseSliceMeta (smpMeta, cur);
                        publishSamplerSlices (cur, false);
                    }
                }
            }
        }

        for (int layer = 0; layer < diffrakt::kNumLayers; ++layer)
            for (int slot = 0; slot < diffrakt::kNumSlots; ++slot)
            {
                const auto b64 = restored.getProperty ("cfUnit_" + juce::String (layer) + "_" + juce::String (slot)).toString();
                if (b64.isNotEmpty()) unitCustomFilters[(size_t) layer][(size_t) slot].deserialiseBothSlots (b64);
                else                  unitCustomFilters[(size_t) layer][(size_t) slot].resetToDefault();
            }
        const auto cfN = restored.getProperty ("cfNoise").toString();
        if (cfN.isNotEmpty()) noiseCustomFilter.deserialiseBothSlots (cfN); else noiseCustomFilter.resetToDefault();
        const auto cfS = restored.getProperty ("cfSampler").toString();
        if (cfS.isNotEmpty()) samplerCustomFilter.deserialiseBothSlots (cfS); else samplerCustomFilter.resetToDefault();
    }
}

void MiSinteProcessor::initPatch()
{
    undoManager.beginNewTransaction ("Init Patch");
    for (auto* p : getParameters())
    {
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (p))
            rp->setValueNotifyingHost (rp->getDefaultValue());
    }

    for (int layer = 0; layer < diffrakt::kNumLayers; ++layer)
    {
        for (int slot = 0; slot < diffrakt::kNumSlots; ++slot)
        {
            frakmentsStores[(size_t) layer][(size_t) slot].resetToDefault();
            unitCustomFilters[(size_t) layer][(size_t) slot].resetToDefault();
        }
    }
    noiseCustomFilter.resetToDefault();
    samplerCustomFilter.resetToDefault();
    samplerActiveSlice.store (-1, std::memory_order_relaxed);
    samplerSliceSlot.selectedSlice.store (0, std::memory_order_relaxed);
    samplerSliceSlot.pitchMode.store (0, std::memory_order_relaxed);
    samplerSliceSlot.auditionPlayhead01.store (-1.0f, std::memory_order_relaxed);
    samplerSliceSlot.auditionActiveSlice.store (-1, std::memory_order_relaxed);
    rebuildSamplerSlices (16);

    const juce::ScopedLock sl (getCallbackLock());
    auditionVoice.reset();
    scaleNoteMap.reset();
    monoNoteStack.clear();
    monoRootNote = -1;
    activeOutNoteCounts.fill (0);
    globalTuning.setActivePitchClassMask (0u);
    lastTuningPreset = -1;
    for (int layer = 0; layer < diffrakt::kNumLayers; ++layer)
    {
        for (int slot = 0; slot < diffrakt::kNumSlots; ++slot)
        {
            layerWavetables[(size_t) layer][(size_t) slot] = nullptr;
            granularData[(size_t) layer][(size_t) slot] = nullptr;
            granularPath[(size_t) layer][(size_t) slot].clear();
            granInfo[(size_t) layer][(size_t) slot].bpm.store (0.0f);
            granInfo[(size_t) layer][(size_t) slot].beats.store (0);

            for (int i = 0; i < synth.getNumVoices(); ++i)
            {
                if (auto* voice = dynamic_cast<SynthVoice*> (synth.getVoice (i)))
                {
                    voice->setWavetable (layer, slot, nullptr);
                    voice->setGranularData (layer, slot, nullptr);
                    voice->setFrakmentsSnapshot (layer, slot, frakmentsStores[(size_t) layer][(size_t) slot].getSnapshot());
                }
            }
        }
    }
}

bool MiSinteProcessor::loadWavetable (int layer, int slot, const juce::File& file)
{
    if (layer < 0 || layer >= diffrakt::kNumLayers || slot < 0 || slot >= diffrakt::kNumSlots)
        return false;

    wavetable::WavetableLoader loader;
    auto loaded = loader.loadFromFile (file);
    if (loaded == nullptr)
        return false;

    {
        const juce::ScopedLock sl (getCallbackLock());
        layerWavetables[(size_t) layer][(size_t) slot] = loaded;
        for (int i = 0; i < synth.getNumVoices(); ++i)
        {
            if (auto* voice = dynamic_cast<SynthVoice*> (synth.getVoice (i)))
                voice->setWavetable (layer, slot, loaded);
        }
    }

    const auto p = diffrakt::unitPrefix (layer, slot);
    if (auto* tp = apvts.getParameter (p + "slot_type"))
    {
        tp->beginChangeGesture();
        tp->setValueNotifyingHost (tp->convertTo0to1 ((float) diffrakt::oscKindToSlotType (diffrakt::OscWT)));
        tp->endChangeGesture();
    }
    if (auto* op = apvts.getParameter (p + "on"))
    {
        op->beginChangeGesture();
        op->setValueNotifyingHost (1.0f);
        op->endChangeGesture();
    }
    return true;
}

juce::String MiSinteProcessor::getWavetableName (int layer, int slot) const
{
    const int l = juce::jlimit (0, diffrakt::kNumLayers - 1, layer);
    const int s = juce::jlimit (0, diffrakt::kNumSlots - 1, slot);
    const juce::ScopedLock sl (getCallbackLock());
    return (layerWavetables[(size_t) l][(size_t) s] != nullptr) ? layerWavetables[(size_t) l][(size_t) s]->name : juce::String();
}

bool MiSinteProcessor::loadGranularFile (int layer, int slot, const juce::File& file, bool enableUnit)
{
    if (layer < 0 || layer >= diffrakt::kNumLayers || slot < 0 || slot >= diffrakt::kNumSlots)
        return false;

    SamplerLoader loader;
    auto loaded = loader.loadFromFile (file);
    if (loaded == nullptr)
        return false;

    const auto tempo = granular::analyzeTempo (*loaded);

    {
        const juce::ScopedLock sl (getCallbackLock());
        granInfo[(size_t) layer][(size_t) slot].bpm.store ((float) tempo.bpm);
        granInfo[(size_t) layer][(size_t) slot].beats.store (tempo.beats);
        granularData[(size_t) layer][(size_t) slot] = loaded;
        granularPath[(size_t) layer][(size_t) slot] = file.getFullPathName();
        for (int i = 0; i < synth.getNumVoices(); ++i)
        {
            if (auto* voice = dynamic_cast<SynthVoice*> (synth.getVoice (i)))
                voice->setGranularData (layer, slot, loaded);
        }
    }

    if (enableUnit)
    {
        const auto p = diffrakt::unitPrefix (layer, slot);
        if (auto* tp = apvts.getParameter (p + "slot_type"))
        {
            tp->beginChangeGesture();
            tp->setValueNotifyingHost (tp->convertTo0to1 ((float) diffrakt::oscKindToSlotType (diffrakt::OscGRA)));
            tp->endChangeGesture();
        }
        if (auto* op = apvts.getParameter (p + "on"))
        {
            op->beginChangeGesture();
            op->setValueNotifyingHost (1.0f);
            op->endChangeGesture();
        }
    }
    return true;
}

bool MiSinteProcessor::loadFrakmentsFile (int layer, int slot, const juce::File& file, bool enableUnit)
{
    if (layer < 0 || layer >= diffrakt::kNumLayers || slot < 0 || slot >= diffrakt::kNumSlots)
        return false;

    SamplerLoader loader;
    auto loaded = loader.loadFromFile (file);
    if (loaded == nullptr)
        return false;

    if (! frakmentsStores[(size_t) layer][(size_t) slot].loadFromSamplerData (*loaded, file.getFullPathName()))
        return false;

    if (enableUnit)
    {
        const auto p = diffrakt::unitPrefix (layer, slot);
        if (auto* tp = apvts.getParameter (p + "slot_type"))
        {
            tp->beginChangeGesture();
            tp->setValueNotifyingHost (tp->convertTo0to1 ((float) diffrakt::oscKindToSlotType (diffrakt::OscFRK)));
            tp->endChangeGesture();
        }
        if (auto* op = apvts.getParameter (p + "on"))
        {
            op->beginChangeGesture();
            op->setValueNotifyingHost (1.0f);
            op->endChangeGesture();
        }
    }
    return true;
}


void MiSinteProcessor::publishSamplerSlices (const SliceTable& table, bool syncCountParam)
{
    if (table.count < SliceTable::kMinSlices || table.count > SliceTable::kMaxSlices)
        return;

    auto next = std::make_unique<SliceTable> (table);
    samplerSliceSlot.publish (std::move (next));
    lastAutoSliceCount = table.count;

    const int sel = samplerSliceSlot.selectedSlice.load (std::memory_order_relaxed);
    if (sel >= table.count)
        samplerSliceSlot.selectedSlice.store (table.count - 1, std::memory_order_relaxed);

    if (syncCountParam)
    {
        suppressNextAutoReslice = true;
        if (auto* p = apvts.getParameter ("smp_sl_count"))
        {
            p->beginChangeGesture();
            p->setValueNotifyingHost (p->convertTo0to1 (static_cast<float> (table.count)));
            p->endChangeGesture();
        }
    }
}

void MiSinteProcessor::rebuildSamplerSlices (int count)
{
    const int clamped = juce::jlimit (SliceTable::kMinSlices, SliceTable::kMaxSlices, count);
    std::shared_ptr<const SamplerData> curData;
    {
        const juce::ScopedLock sl (getCallbackLock());
        curData = samplerData;
    }

    auto table = slicer::buildSlices (curData.get(), clamped);
    samplerSliceSlot.publish (std::move (table));
    lastAutoSliceCount = clamped;
    suppressNextAutoReslice = false;

    const int sel = samplerSliceSlot.selectedSlice.load (std::memory_order_relaxed);
    if (sel >= clamped)
        samplerSliceSlot.selectedSlice.store (clamped - 1, std::memory_order_relaxed);
}

void MiSinteProcessor::syncSamplerSlicesFromParam()
{
    auto* raw = apvts.getRawParameterValue ("smp_sl_count");
    if (raw == nullptr)
        return;

    const int curCount = juce::jlimit (SliceTable::kMinSlices, SliceTable::kMaxSlices,
                                       juce::roundToInt (raw->load (std::memory_order_relaxed)));
    if (suppressNextAutoReslice && curCount == lastAutoSliceCount)
    {
        suppressNextAutoReslice = false;
        return;
    }
    if (curCount != lastAutoSliceCount)
        rebuildSamplerSlices (curCount);
}

void MiSinteProcessor::publishMultisample (std::shared_ptr<const msampler::Instrument> instrument)
{
    std::shared_ptr<const msampler::Instrument> old; // se libera fuera del lock de audio
    {
        const juce::ScopedLock sl (getCallbackLock());
        old = std::move (multiInstrument);
        multiInstrument = instrument;
        for (int i = 0; i < synth.getNumVoices(); ++i)
            if (auto* voice = dynamic_cast<SynthVoice*> (synth.getVoice (i)))
                voice->setSamplerInstrument (instrument);
    }
}

// Instrumento recien cargado o vaciado
void MiSinteProcessor::loadedMultisample (std::shared_ptr<const msampler::Instrument> instrument, const juce::String& keepXml)
{
    const juce::ScopedLock sl (multiEditLock);
    multiHistory.clear();
    if (keepXml.isNotEmpty())
        multiStateXml = keepXml;
    else
        multiStateXml = instrument != nullptr ? MultisampleLoader::toXml (*instrument) : juce::String();
    publishMultisample (std::move (instrument));
}

void MiSinteProcessor::editMultisample (const std::function<void (msampler::Instrument&)>& change, bool pushHistory)
{
    const juce::ScopedLock sl (multiEditLock);
    const auto current = getMultisample();
    auto next = current != nullptr ? current->clone() : std::make_shared<msampler::Instrument>();
    change (*next);
    next->edited = true;

    if (pushHistory && current != nullptr)
    {
        multiHistory.push_back (current);
        if (multiHistory.size() > 20)
            multiHistory.erase (multiHistory.begin());
    }
    multiStateXml = MultisampleLoader::toXml (*next);
    publishMultisample (std::move (next));
}

void MiSinteProcessor::undoMultisample()
{
    const juce::ScopedLock sl (multiEditLock);
    if (multiHistory.empty())
        return;
    auto previous = multiHistory.back();
    multiHistory.pop_back();
    multiStateXml = MultisampleLoader::toXml (*previous);
    publishMultisample (std::move (previous));
}

void MiSinteProcessor::saveMultisampleFile (const juce::File& file)
{
    if (const auto inst = getMultisample())
        file.replaceWithText (MultisampleLoader::toXml (*inst, file.getParentDirectory()));
}

void MiSinteProcessor::openMultisampleFile (const juce::File& file)
{
    const auto xml = file.loadFileAsString();
    if (xml.isEmpty())
        return;
    const auto dir = file.getParentDirectory();
    multiLoader.restore (xml, [this] (MultisampleLoader::InstrumentPtr i)
    {
        const juce::ScopedLock sl (multiEditLock);
        multiPath.clear();
        loadedMultisample (std::move (i));
    }, dir);
    enableMultisample();
}

void MiSinteProcessor::enableMultisample()
{
    for (const auto* id : { "smp_on", "smp_multi" })
        if (auto* p = apvts.getParameter (id))
        {
            p->beginChangeGesture();
            p->setValueNotifyingHost (1.0f);
            p->endChangeGesture();
        }
}

void MiSinteProcessor::loadMultisampleFolder (const juce::File& folder, bool enableUnit)
{
    multiLoader.load (folder, multiMiddleC.load(), [this, folder] (MultisampleLoader::InstrumentPtr i)
    {
        const juce::ScopedLock sl (multiEditLock);
        multiPath = folder.getFullPathName();
        loadedMultisample (std::move (i));
    });
    if (enableUnit)
        enableMultisample();
}

void MiSinteProcessor::addMultisampleFiles (const juce::Array<juce::File>& files, int key)
{
    multiLoader.add (files, multiMiddleC.load(),
                     [this, key] (std::vector<std::shared_ptr<const msampler::Sample>> added)
    {
        editMultisample ([this, key, &added] (msampler::Instrument& inst)
        {
            multiLoader.place (inst, added, key, multiMiddleC.load());
        }, true);
    });
    enableMultisample();
}

void MiSinteProcessor::setMultisampleMiddleC (int octave)
{
    multiMiddleC = juce::jlimit (3, 4, octave);
    const auto current = getMultisample();
    // Con ediciones manuales no se remapea: solo cambian las etiquetas
    if (current != nullptr && ! current->edited && juce::File (multiPath).isDirectory())
        loadMultisampleFolder (juce::File (multiPath), false);
}

bool MiSinteProcessor::loadSamplerFile (const juce::File& file, bool enableUnit)
{
    SamplerLoader loader;
    auto loaded = loader.loadFromFile (file);
    if (loaded == nullptr)
        return false;

    const auto tempo = granular::analyzeTempo (*loaded);
    loaded->detectedBpm   = (float) tempo.bpm;
    loaded->detectedBeats = tempo.beats;

    {
        const juce::ScopedLock sl (getCallbackLock());
        samplerData = loaded;
        samplerPath = file.getFullPathName();
        auditionParams.data = loaded;
        auditionVoice.setData (loaded);
        auditionVoice.reset();
        for (int i = 0; i < synth.getNumVoices(); ++i)
        {
            if (auto* voice = dynamic_cast<SynthVoice*> (synth.getVoice (i)))
                voice->setSamplerData (loaded);
        }
    }

    int curCount = 16;
    if (auto* scRaw = apvts.getRawParameterValue ("smp_sl_count"))
        curCount = juce::jlimit (SliceTable::kMinSlices, SliceTable::kMaxSlices,
                                 juce::roundToInt (scRaw->load (std::memory_order_relaxed)));
    rebuildSamplerSlices (curCount);
    samplerSliceSlot.selectedSlice.store (0, std::memory_order_relaxed);
    samplerSliceSlot.auditionPlayhead01.store (-1.0f, std::memory_order_relaxed);
    samplerSliceSlot.auditionActiveSlice.store (-1, std::memory_order_relaxed);
    samplerActiveSlice.store (-1, std::memory_order_relaxed);

    if (enableUnit)
    {
        if (auto* p = apvts.getParameter ("smp_on"))
        {
            p->beginChangeGesture();
            p->setValueNotifyingHost (1.0f);
            p->endChangeGesture();
        }
    }
    return true;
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
    if (reader == nullptr || reader->lengthInSamples < 2) return false;

    const int maxRead = juce::jmin ((int) reader->lengthInSamples, 48000);
    const int numCh   = juce::jlimit (1, 2, (int) reader->numChannels);
    juce::AudioBuffer<float> buffer (numCh, maxRead);
    reader->read (&buffer, 0, maxRead, 0, true, numCh > 1);

    std::vector<float> mono ((size_t) maxRead, 0.0f);
    const float* ch0 = buffer.getReadPointer (0);
    if (numCh > 1)
    {
        const float* ch1 = buffer.getReadPointer (1);
        for (int i = 0; i < maxRead; ++i)
            mono[(size_t) i] = 0.5f * (ch0[i] + ch1[i]);
    }
    else
    {
        for (int i = 0; i < maxRead; ++i)
            mono[(size_t) i] = ch0[i];
    }

    int firstActive = 0;
    while (firstActive < maxRead && std::abs (mono[(size_t) firstActive]) < 0.002f)
        ++firstActive;
    if (firstActive >= maxRead - 32)
        firstActive = 0;

    int analysisStart = firstActive;
    if (maxRead > 8192 && (maxRead - firstActive) > 8192)
        analysisStart = firstActive + juce::jmin (1024, (maxRead - firstActive) / 8);

    const int avail = maxRead - analysisStart;
    int cycleStart  = 0;
    int cycleLength = maxRead;

    if (avail >= 64)
    {
        constexpr int minLag = 16;
        const int maxLag = juce::jmin (avail / 2, 8192);
        const int dcEnd  = juce::jmin (maxRead, analysisStart + maxLag * 2);
        const int cLen   = dcEnd - analysisStart;

        double sum = 0.0;
        for (int i = 0; i < cLen; ++i)
            sum += (double) mono[(size_t) (analysisStart + i)];
        const float mean = (float) (sum / (double) juce::jmax (1, cLen));

        std::vector<float> centered ((size_t) cLen);
        for (int i = 0; i < cLen; ++i)
            centered[(size_t) i] = mono[(size_t) (analysisStart + i)] - mean;

        const int winLen = juce::jmin (1024, cLen - maxLag);
        if (winLen >= 32 && maxLag > minLag + 2)
        {
            const int winStride = (maxRead > 4096 && winLen >= 512) ? 2 : 1;
            double e0 = 0.0;
            for (int j = 0; j < winLen; j += winStride)
            {
                const double v = (double) centered[(size_t) j];
                e0 += v * v;
            }

            if (e0 > 1.0e-8)
            {
                std::vector<float> corr ((size_t) (maxLag + 1), 0.0f);
                int searchStart = maxLag + 1;
                bool seenDip = false;

                for (int lag = 1; lag <= maxLag; ++lag)
                {
                    double dot = 0.0;
                    double e1  = 0.0;
                    for (int j = 0; j < winLen; j += winStride)
                    {
                        const double a = (double) centered[(size_t) j];
                        const double b = (double) centered[(size_t) (j + lag)];
                        dot += a * b;
                        e1  += b * b;
                    }
                    const double denom = std::sqrt (e0 * e1);
                    const float r = (denom > 1.0e-8) ? (float) (dot / denom) : 0.0f;
                    corr[(size_t) lag] = r;

                    if (! seenDip && r < 0.25f)
                    {
                        seenDip = true;
                        if (lag >= minLag)
                            searchStart = lag;
                    }
                    else if (seenDip && searchStart > maxLag && lag >= minLag)
                    {
                        searchStart = lag;
                    }
                }

                if (seenDip && searchStart < maxLag)
                {
                    float globalMax = 0.0f;
                    for (int lag = searchStart; lag <= maxLag; ++lag)
                        globalMax = juce::jmax (globalMax, corr[(size_t) lag]);

                    const float threshold = (maxRead > kLfoTableSize) ? 0.78f : 0.92f;
                    if (globalMax >= threshold)
                    {
                        const float minPeak = juce::jmax (threshold, globalMax * 0.93f);
                        int bestLag = 0;

                        for (int lag = searchStart; lag <= maxLag;)
                        {
                            if (corr[(size_t) lag] >= minPeak)
                            {
                                int lobeBestLag = lag;
                                float lobeBestVal = corr[(size_t) lag];
                                ++lag;
                                while (lag <= maxLag && corr[(size_t) lag] >= minPeak * 0.88f)
                                {
                                    if (corr[(size_t) lag] > lobeBestVal)
                                    {
                                        lobeBestVal = corr[(size_t) lag];
                                        lobeBestLag = lag;
                                    }
                                    ++lag;
                                }

                                const int verifyLen = juce::jmin (lobeBestLag, cLen - lobeBestLag);
                                if (verifyLen >= 16)
                                {
                                    double v0 = 0.0, v1 = 0.0, vdot = 0.0;
                                    for (int j = 0; j < verifyLen; ++j)
                                    {
                                        const double a = (double) centered[(size_t) j];
                                        const double b = (double) centered[(size_t) (j + lobeBestLag)];
                                        v0   += a * a;
                                        v1   += b * b;
                                        vdot += a * b;
                                    }
                                    const double vdenom = std::sqrt (v0 * v1);
                                    const float vr = (vdenom > 1.0e-8) ? (float) (vdot / vdenom) : 0.0f;
                                    const float verifyThresh = (maxRead > kLfoTableSize) ? 0.82f : 0.92f;
                                    if (vr >= verifyThresh)
                                    {
                                        bestLag = lobeBestLag;
                                        break;
                                    }
                                }
                            }
                            else
                            {
                                ++lag;
                            }
                        }

                        if (bestLag >= minLag && bestLag * 2 <= avail)
                        {
                            int snap = 0;
                            const int snapLim = juce::jmin (bestLag, cLen);
                            for (int i = 1; i < snapLim; ++i)
                            {
                                if (centered[(size_t) (i - 1)] <= 0.0f && centered[(size_t) i] > 0.0f)
                                {
                                    snap = i;
                                    break;
                                }
                            }
                            if (analysisStart + snap + bestLag <= maxRead)
                            {
                                cycleStart  = analysisStart + snap;
                                cycleLength = bestLag;
                            }
                        }
                    }
                }
            }
        }
    }

    float peak = 0.0f;
    for (int i = 0; i < cycleLength; ++i)
        peak = juce::jmax (peak, std::abs (mono[(size_t) (cycleStart + i)]));

    auto* dest = &lfoTables[(size_t) index * (size_t) kLfoTableSize];

    if (peak > 0.0001f)
    {
        const double step = static_cast<double> (cycleLength) / static_cast<double> (kLfoTableSize);
        for (int i = 0; i < kLfoTableSize; ++i)
        {
            const double readPos = (double) i * step;
            const int i0 = static_cast<int> (readPos);
            const int i1 = (i0 + 1 < cycleLength) ? (i0 + 1) : 0;
            const float frac = static_cast<float> (readPos - (double) i0);

            const float s0 = mono[(size_t) (cycleStart + i0)];
            const float s1 = mono[(size_t) (cycleStart + i1)];
            const float sample = (s0 + frac * (s1 - s0)) / peak;
            dest[i].store (juce::jlimit (-1.0f, 1.0f, sample), std::memory_order_relaxed);
        }
    }
    else
    {
        for (int i = 0; i < kLfoTableSize; ++i)
            dest[i].store (0.0f, std::memory_order_relaxed);
    }

    lfoWaveName[(size_t) index] = file.getFileNameWithoutExtension();
    lfoWaveLoaded[(size_t) index] = true;
    return true;
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new MiSinteProcessor(); }
