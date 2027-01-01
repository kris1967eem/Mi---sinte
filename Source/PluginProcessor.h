#pragma once

#include <bitset>
#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>
#include <memory>
#include <array>
#include "DiffraktParams.h"
#include "Wavetable/WTData.h"
#include "UserChord.h"
#include "EffectChain.h"
#include "FilterResponseDisplay.h"
#include "NoiseScopeDisplay.h"
#include "NoiseSamplerEngine.h"
#include "MultisampleLoader.h"
#include "GranularParams.h"
#include "FrakmentsCore.h"
#include "GlobalTuning.h"
#include "SynthVoice.h"
#include "Arp/ArpSystem.h"

class MiSinteProcessor : public juce::AudioProcessor
{
public:
    MsegEngine& getMsegEngine() noexcept { return *msegEngine; }
    arp_core::ArpSystem& getArpSystem() noexcept { return arpSystem; }
    const arp_core::ArpSystem& getArpSystem() const noexcept { return arpSystem; }
    diffrakt::GlobalTuningEngine& getGlobalTuning() noexcept { return globalTuning; }
    const diffrakt::GlobalTuningEngine& getGlobalTuning() const noexcept { return globalTuning; }

    MiSinteProcessor();
    ~MiSinteProcessor() override = default;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "DIFFRAKT"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 15.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    juce::UndoManager undoManager;
    juce::AudioProcessorValueTreeState apvts;

    // --- Teclado y ruedas ---
    juce::MidiKeyboardState& getKeyboardState() { return keyboardState; }
    void queuePitchWheelFromUI (float v01) { pendingPb01.store (juce::jlimit (0.0f, 1.0f, v01), std::memory_order_relaxed); pendingPbFlag.store (true, std::memory_order_release); }
    void queueModWheelFromUI (float v01)   { pendingMw01.store (juce::jlimit (0.0f, 1.0f, v01), std::memory_order_relaxed); pendingMwFlag.store (true, std::memory_order_release); }
    float getWheelPitch01() const { return wheelPitch01.load (std::memory_order_relaxed); }
    float getWheelMod01() const   { return wheelMod01.load (std::memory_order_relaxed); }

    int getMidiInPulse() const  { return midiInPulse.load (std::memory_order_relaxed); }
    float getOutputPeak() const { return outputPeak.load (std::memory_order_relaxed); }
    // --- Wavetable por capa y slot ---
    std::shared_ptr<const wavetable::WavetableData> getWavetable (int layer, int slot) const
    {
        const int l = juce::jlimit (0, diffrakt::kNumLayers - 1, layer);
        const int s = juce::jlimit (0, diffrakt::kNumSlots - 1, slot);
        const juce::ScopedLock sl (getCallbackLock());
        return layerWavetables[(size_t) l][(size_t) s];
    }
    bool loadWavetable (int layer, int slot, const juce::File& file);
    juce::String getWavetableName (int layer, int slot) const;
    const WtDisplayState& getWtDisplay (int layer, int slot) const
    {
        return wtDisplays[(size_t) juce::jlimit (0, diffrakt::kNumLayers - 1, layer)]
                         [(size_t) juce::jlimit (0, diffrakt::kNumSlots - 1, slot)];
    }

    // --- Oscilador granular por capa y slot ---
    std::shared_ptr<const SamplerData> getGranularData (int layer, int slot) const
    {
        const int l = juce::jlimit (0, diffrakt::kNumLayers - 1, layer);
        const int s = juce::jlimit (0, diffrakt::kNumSlots - 1, slot);
        const juce::ScopedLock sl (getCallbackLock());
        return granularData[(size_t) l][(size_t) s];
    }
    bool loadGranularFile (int layer, int slot, const juce::File& file, bool enableUnit = true);
    const granular::GranularDisplayState& getGranularDisplay (int layer, int slot) const
    {
        return granDisplays[(size_t) juce::jlimit (0, diffrakt::kNumLayers - 1, layer)]
                           [(size_t) juce::jlimit (0, diffrakt::kNumSlots - 1, slot)];
    }
    const granular::GranularSampleInfo& getGranularInfo (int layer, int slot) const
    {
        return granInfo[(size_t) juce::jlimit (0, diffrakt::kNumLayers - 1, layer)]
                       [(size_t) juce::jlimit (0, diffrakt::kNumSlots - 1, slot)];
    }
    // --- Oscilador FRAKMENTS por capa y slot ---
    frakments::FrakmentsStore& getFrakmentsStore (int layer, int slot)
    {
        return frakmentsStores[(size_t) juce::jlimit (0, diffrakt::kNumLayers - 1, layer)]
                              [(size_t) juce::jlimit (0, diffrakt::kNumSlots - 1, slot)];
    }
    bool loadFrakmentsFile (int layer, int slot, const juce::File& file, bool enableUnit = true);

    // --- Sampler ---
    std::shared_ptr<const SamplerData> getSamplerData() const
    {
        const juce::ScopedLock sl (getCallbackLock());
        return samplerData;
    }
    bool loadSamplerFile (const juce::File& file, bool enableUnit = true);

    // --- Multisample ---
    void loadMultisampleFolder (const juce::File& folder, bool enableUnit = true);
    void addMultisampleFiles (const juce::Array<juce::File>& files, int key);
    void editMultisample (const std::function<void (msampler::Instrument&)>& change, bool pushHistory);
    void undoMultisample();
    void saveMultisampleFile (const juce::File& file);
    void openMultisampleFile (const juce::File& file);
    void setMultisampleMiddleC (int octave);
    int getMultisampleMiddleC() const noexcept { return multiMiddleC.load(); }
    juce::String getMultisampleStatus() const { return multiLoader.getStatus(); }
    std::shared_ptr<const msampler::Instrument> getMultisample() const
    {
        const juce::ScopedLock sl (getCallbackLock());
        return multiInstrument;
    }
    const std::atomic<float>* getSamplerPlayheadPtr() const { return &samplerPlayhead01; }
    const std::atomic<int>* getSamplerActiveSlicePtr() const { return &samplerActiveSlice; }
    const SliceSlot& getSamplerSliceSlot() const noexcept { return samplerSliceSlot; }
    void publishSamplerSlices (const SliceTable& table, bool syncCountParam = false);
    void rebuildSamplerSlices (int count);
    void syncSamplerSlicesFromParam();
    void reclaimSamplerSlices() { samplerSliceSlot.reclaim(); }
    FilterDisplayState& getNoiseFilterDisplay()   { return noiseFilterDisplay; }
    NoiseScopeBuffer& getNoiseScopeBuffer() noexcept { return noiseScopeBuffer; }
    FilterDisplayState& getSamplerFilterDisplay() { return samplerFilterDisplay; }
    custom_filter::CustomFilterStore& getUnitCustomFilter (int layer, int slot)
    {
        return unitCustomFilters[(size_t) juce::jlimit (0, diffrakt::kNumLayers - 1, layer)]
                                [(size_t) juce::jlimit (0, diffrakt::kNumSlots - 1, slot)];
    }
    custom_filter::CustomFilterStore& getNoiseCustomFilter()   { return noiseCustomFilter; }
    custom_filter::CustomFilterStore& getSamplerCustomFilter() { return samplerCustomFilter; }

    void initPatch();

    FilterResponseDisplay::DisplayMatrix& getFilterDisplays() { return filterDisplays; }
    EffectChain& getEffectChain() { return effectChain; }
    UserChord& getUserChord() { return userChord; }
    bool isChordCaptureArmed() const { return chordCapture.isArmed(); }
    void armChordCapture() { chordCapture.arm(); }
    void cancelChordCapture() { chordCapture.cancel(); }
    bool loadChordFromMidi (const juce::File& f);

    juce::String getLfoWaveName (int index) const
    {
        return (index >= 0 && index < kNumLfos && lfoWaveLoaded[(size_t) index]) ? lfoWaveName[(size_t) index] : juce::String();
    }
    bool isLfoWaveLoaded (int index) const { return (index >= 0 && index < kNumLfos) && lfoWaveLoaded[(size_t) index]; }
    const std::atomic<float>* getLfoTable (int index) const
    {
        return (index >= 0 && index < kNumLfos) ? &lfoTables[(size_t) index * (size_t) kLfoTableSize] : nullptr;
    }
    bool loadLfoWave (int index, const juce::File& file);
private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    arp_core::DiffraktSynth synth;
    float lastGain = 0.7f;
    std::atomic<float> lastNote { -1.0f };
    std::atomic<float> hostBpm { 120.0f };

    std::array<std::array<std::shared_ptr<const wavetable::WavetableData>, diffrakt::kNumSlots>, diffrakt::kNumLayers> layerWavetables;
    std::shared_ptr<const SamplerData> samplerData;
    juce::String samplerPath;
    std::atomic<float> samplerPlayhead01 { -1.0f };
    SliceSlot samplerSliceSlot;
    std::atomic<uint32_t> slicerVoiceGen { 0u };
    std::atomic<int> samplerActiveSlice { -1 };
    int lastAutoSliceCount = 16;
    bool suppressNextAutoReslice = false;

    // Voz dedicada ligera para audicion al pinchar sobre una slice (cero mutex)
    SamplerParams auditionParams;
    SamplerVoiceEngine auditionVoice;
    uint32_t lastAuditionTriggerSeq = 0u;
    uint32_t lastAuditionStopSeq = 0u;

    std::array<std::array<std::shared_ptr<const SamplerData>, diffrakt::kNumSlots>, diffrakt::kNumLayers> granularData;
    std::array<std::array<juce::String, diffrakt::kNumSlots>, diffrakt::kNumLayers> granularPath;
    std::array<std::array<granular::GranularDisplayState, diffrakt::kNumSlots>, diffrakt::kNumLayers> granDisplays;
    std::array<std::array<granular::GranularSampleInfo, diffrakt::kNumSlots>, diffrakt::kNumLayers> granInfo;

    std::array<std::array<frakments::FrakmentsStore, diffrakt::kNumSlots>, diffrakt::kNumLayers> frakmentsStores;
    frakments::FrakmentsPreviewPlayer frkPreview;

    diffrakt::GlobalTuningEngine globalTuning;
    diffrakt::ActiveNoteMap scaleNoteMap;
    diffrakt::MonoNoteStack monoNoteStack;
    juce::MidiBuffer scaledMidiScratch;
    juce::MidiBuffer arpMidiScratch;
    int lastVoiceModeIdx = 5;
    int monoRootNote = -1;
    int monoRootChannel = 1;
    std::array<uint16_t, 128> activeOutNoteCounts {};
    bool lastTuningOn = false;
    int lastTuningPreset = -1;
    float lastTuningRefHz = -1.0f;
    int lastScaleBase = -1;

    NoiseEngine noiseEngine;
    NoiseParams noiseParams;
    FilterDisplayState noiseFilterDisplay;
    NoiseScopeBuffer noiseScopeBuffer;
    FilterDisplayState samplerFilterDisplay;
    std::array<std::array<custom_filter::CustomFilterStore, diffrakt::kNumSlots>, diffrakt::kNumLayers> unitCustomFilters;
    custom_filter::CustomFilterStore noiseCustomFilter;
    custom_filter::CustomFilterStore samplerCustomFilter;

    FilterResponseDisplay::DisplayMatrix filterDisplays;
    std::array<std::array<WtDisplayState, diffrakt::kNumSlots>, diffrakt::kNumLayers> wtDisplays;
    EffectChain effectChain { apvts };
    UserChord userChord;
    ChordCapture chordCapture;
    GlobalLfoBank globalLfo;
    std::unique_ptr<MsegEngine> msegEngine;
    arp_core::ArpSystem arpSystem;
    juce::MidiBuffer arpNoiseMidi;
    std::atomic<int> noteCounter { 0 };

    juce::MidiKeyboardState keyboardState;
    std::atomic<float> wheelPitch01 { 0.5f };
    std::atomic<float> wheelMod01 { 0.0f };
    std::atomic<float> pendingPb01 { 0.5f };
    std::atomic<float> pendingMw01 { 0.0f };
    std::atomic<bool>  pendingPbFlag { false };
    std::atomic<bool>  pendingMwFlag { false };
    std::atomic<int>   midiInPulse { 0 };
    std::atomic<float> outputPeak { 0.0f };

    static constexpr int kNumRoutingUnits = diffrakt::kNumLayers * diffrakt::kNumSlots + 2;
    std::array<juce::AudioBuffer<float>, kNumRoutingUnits> unitBusBuffers;
    juce::AudioBuffer<float> fxSendBuffer;
    std::bitset<128> heldKeys;
    std::array<std::array<float, 10>, kNumRoutingUnits> unitShare {};
    std::array<std::array<std::atomic<float>*, 10>, kNumRoutingUnits> unitFxRaws {};
    std::array<std::array<std::atomic<float>*, 10>, kNumRoutingUnits> unitFxAmtRaws {};
    std::array<std::array<float, 10>, kNumRoutingUnits> unitAmt {};
    std::array<float, 10> fxReturn {};
    std::array<std::atomic<float>*, kNumRoutingUnits> unitOnRaws {};
    std::array<std::atomic<float>*, kNumRoutingUnits> unitPanRaws {};
    std::array<std::array<float, 4>, kNumRoutingUnits> unitPanGains {};

    std::array<std::atomic<float>, 8192> lfoTables;
    std::array<juce::String, kNumLfos> lfoWaveName;
    std::array<bool, kNumLfos> lfoWaveLoaded {};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MiSinteProcessor)

    void publishMultisample (std::shared_ptr<const msampler::Instrument> instrument);
    void loadedMultisample (std::shared_ptr<const msampler::Instrument> instrument, const juce::String& keepXml = {});
    void enableMultisample();
    juce::CriticalSection multiEditLock; // serializa las ediciones (nunca en el hilo de audio)
    std::vector<std::shared_ptr<const msampler::Instrument>> multiHistory;
    juce::String multiStateXml;
    std::shared_ptr<const msampler::Instrument> multiInstrument;
    juce::String multiPath;
    std::atomic<int> multiMiddleC { 3 };
    MultisampleLoader multiLoader; // ultimo miembro: se destruye primero y detiene la carga

};
