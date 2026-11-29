#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>
#include <memory>
#include <array>
#include "Wavetable/WTData.h"
#include "UserChord.h"
#include "EffectChain.h"
#include "FilterResponseDisplay.h"
#include "SynthVoice.h"

struct WtDisplayState
{
    std::atomic<float> pos { 0.0f };
    std::atomic<float> warp { 0.0f };
    std::atomic<int>   activeVoices { 0 };
};

class MiSinteProcessor : public juce::AudioProcessor
{
public:
    MiSinteProcessor();
    ~MiSinteProcessor() override = default;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "MiSinte"; }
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

    juce::AudioProcessorValueTreeState apvts;

    // --- Wavetable ---
    std::shared_ptr<const wavetable::WavetableData> getWavetable() const
    {
        const juce::ScopedLock sl (getCallbackLock());
        return defaultWavetable;
    }
    bool loadWavetable (const juce::File& file);
    juce::String getWavetableName() const;
    const WtDisplayState& getWtDisplay() const { return wtDisplay; }

    // --- Getter y funciones que pide el PluginEditor ---
    FilterDisplayState& getFilterDisplay() { return filterDisplay; }
    EffectChain& getEffectChain() { return effectChain; }
    UserChord& getUserChord() { return userChord; }
    bool isChordCaptureArmed() const { return chordCapture.isArmed(); }
    void armChordCapture() { chordCapture.arm(); }
    void cancelChordCapture() { chordCapture.cancel(); }
    bool loadChordFromMidi (const juce::File& f);

    juce::String getLfoWaveName (int index) const { return lfoWaveLoaded[index] ? lfoWaveName[index] : juce::String(); }
    bool loadLfoWave (int index, const juce::File& file);

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    juce::Synthesiser synth;
    float lastGain = 0.7f;
    std::atomic<float> lastNote { -1.0f };
    std::atomic<float> hostBpm { 120.0f };

    std::shared_ptr<const wavetable::WavetableData> defaultWavetable;
    FilterDisplayState filterDisplay;
    WtDisplayState wtDisplay;
    EffectChain effectChain { apvts };
    UserChord userChord;
    ChordCapture chordCapture;
    GlobalLfoBank globalLfo;
    std::atomic<int> noteCounter { 0 };

    std::array<std::atomic<float>, 8192> lfoTables;
    std::array<juce::String, kNumLfos> lfoWaveName;
    std::array<bool, kNumLfos> lfoWaveLoaded {};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MiSinteProcessor)
};
