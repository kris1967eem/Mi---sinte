#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include "CreativeFilter.h"
#include "DiffraktParams.h"
#include "FilterResponseDisplay.h"
#include "NoiseSamplerEngine.h"
#include "Wavetable/WTOscillator.h"
#include "FM/FMAlgorithm.h"
#include "FM/FMOscillator.h"
#include "GranularParams.h"
#include "FrakmentsParams.h"
#include "FrakmentsCore.h"
#include "GlobalTuning.h"
#include "MsegEngine.h"

constexpr int kLfoTableSize = 2048;
constexpr int kNumLfos = 4;
constexpr int kLfoControlRate = 16;
constexpr int kMaxGlobalSteps = 2048;

inline constexpr int kNumLfoSyncDivs = 18;
inline constexpr const char* kLfoSyncNames[kNumLfoSyncDivs] =
{
    "8/1", "8/1T", "4/1", "4/1T", "2/1", "2/1T",
    "1/1", "1/1T", "1/2", "1/2T", "1/4", "1/4T",
    "1/8", "1/8T", "1/16", "1/16T", "1/32", "1/32T"
};
inline constexpr double kLfoSyncBeats[kNumLfoSyncDivs] =
{
    32.0, 64.0 / 3.0, 16.0, 32.0 / 3.0, 8.0, 16.0 / 3.0,
    4.0,  8.0 / 3.0,  2.0,  4.0 / 3.0,  1.0, 2.0 / 3.0,
    0.5,  1.0 / 3.0,  0.25, 1.0 / 6.0,  0.125, 1.0 / 12.0
};

inline int lfoSyncIndexFromRate (double rateHz) noexcept
{
    const double norm = std::pow (std::clamp ((rateHz - 0.01) / (20.0 - 0.01), 0.0, 1.0), 0.3);
    return std::clamp (static_cast<int> (std::lround (norm * static_cast<double> (kNumLfoSyncDivs - 1))),
                       0, kNumLfoSyncDivs - 1);
}

inline constexpr int kLfoDestFirstRate = 8;

struct GlobalLfoBank;

struct OscUnitParams
{
    std::atomic<float>* slotType = nullptr;
    std::atomic<float>* on       = nullptr;
    std::atomic<float>* vol      = nullptr;
    std::atomic<float>* reset    = nullptr;

    std::atomic<float>* octave   = nullptr;
    std::atomic<float>* semi     = nullptr;
    std::atomic<float>* fine     = nullptr;
    std::atomic<float>* drift    = nullptr;
    std::atomic<float>* glide    = nullptr;

    std::atomic<float>* unison     = nullptr;
    std::atomic<float>* unisonMode = nullptr;
    std::atomic<float>* detune     = nullptr;
    std::atomic<float>* stereo     = nullptr;
    std::atomic<float>* tilt       = nullptr;

    std::atomic<float>* filterType = nullptr;
    std::atomic<float>* cutoff     = nullptr;
    std::atomic<float>* resonance  = nullptr;
    std::atomic<float>* envAmount  = nullptr;
    std::atomic<float>* keyTrack   = nullptr;
    std::atomic<float>* filterDrive= nullptr;
    std::atomic<float>* filterMorph= nullptr;
    custom_filter::CustomFilterStore* customFilterStore = nullptr;

    std::atomic<float>* attack  = nullptr;
    std::atomic<float>* decay   = nullptr;
    std::atomic<float>* sustain = nullptr;
    std::atomic<float>* release = nullptr;

    std::atomic<float>* fAttack  = nullptr;
    std::atomic<float>* fDecay   = nullptr;
    std::atomic<float>* fSustain = nullptr;
    std::atomic<float>* fRelease = nullptr;

    std::atomic<float>* wave     = nullptr;
    std::atomic<float>* pw       = nullptr;
    std::atomic<float>* sync     = nullptr;
    std::atomic<float>* syncFreq = nullptr;

    std::atomic<float>* wtPos         = nullptr;
    std::atomic<float>* wtInterp      = nullptr;
    std::atomic<float>* wtMorphMode   = nullptr;
    std::atomic<float>* wtOneShot     = nullptr;
    std::atomic<float>* wtWarpMode    = nullptr;
    std::atomic<float>* wtWarpAmt     = nullptr;
    std::atomic<float>* wtHighQuality = nullptr;
    std::shared_ptr<const wavetable::WavetableData> wavetableData = nullptr;

    fm_synth::FMUnitParamPtrs fm;

    granular::GranularUnitParamPtrs gra;
    std::shared_ptr<const SamplerData> granData = nullptr;
    granular::GranularDisplayState*    dispGra  = nullptr;
    granular::GranularSampleInfo*      infoGra  = nullptr;

    frakments::FrakmentsUnitParamPtrs frk;
    std::shared_ptr<const frakments::Snapshot> frkSnapshot;
    frakments::DisplayState* dispFrk = nullptr;

    FilterDisplayState*       dispFilter = nullptr;
    WtDisplayState*           dispWt     = nullptr;
    juce::AudioBuffer<float>* busBuffer  = nullptr;
    const std::atomic<int>*   arpRoute   = nullptr;   // 0=NONE, 1..4=ARP 1..4
};
struct VoiceParams
{
    OscUnitParams units[diffrakt::kNumLayers][diffrakt::kNumSlots];
    NoiseParams noise;
    juce::AudioBuffer<float>* noiseBusBuffer = nullptr;
    const std::atomic<int>*   noiseArpRoute  = nullptr;   // 0=NONE, 1..4=ARP 1..4

    SamplerParams sampler;
    juce::AudioBuffer<float>* samplerBusBuffer = nullptr;
    const std::atomic<int>*   samplerArpRoute  = nullptr;   // 0=NONE, 1..4=ARP 1..4

    std::atomic<float>* lfoWave[kNumLfos]       {};
    std::atomic<float>* lfoRate[kNumLfos]       {};
    std::atomic<float>* lfoSync[kNumLfos]       {};
    std::atomic<float>* lfoAmt[kNumLfos]        {};
    std::atomic<float>* lfoAmtUni[kNumLfos]     {};
    std::atomic<float>* lfoDest[kNumLfos]       {};
    std::atomic<float>* lfoRetrig[kNumLfos]     {};
    std::atomic<float>* lfoFade[kNumLfos]       {};
    std::atomic<float>* lfoPhaseStart[kNumLfos] {};
    std::atomic<float>* lfoPoly[kNumLfos]       {};
    const std::atomic<float>* lfoTable[kNumLfos] {};

    std::atomic<float>* bpm = nullptr;
    std::atomic<float>* pbRange = nullptr;
    const GlobalLfoBank* globalLfo = nullptr;
    const MsegEngine* msegEngine = nullptr;
    std::atomic<float>* lastNote = nullptr;
    std::atomic<int>*   noteCounter = nullptr;

    const std::atomic<int>* chordIntervals = nullptr;
    const std::atomic<int>* chordCount     = nullptr;
    const diffrakt::TuningTable* tuningTable = nullptr;
};

inline double readLfoTable (const std::atomic<float>* t, double ph)
{
    if (t == nullptr)
        return 0.0;

    const double pos = ph * (double) kLfoTableSize;
    const int i0 = (int) pos & (kLfoTableSize - 1);
    const int i1 = (i0 + 1) & (kLfoTableSize - 1);
    const double fr = pos - std::floor (pos);
    const double a = (double) t[i0].load (std::memory_order_relaxed);
    const double b = (double) t[i1].load (std::memory_order_relaxed);
    return a + (b - a) * fr;
}

inline double lfoShape (int wave, double ph, double hold, const std::atomic<float>* table)
{
    switch (wave)
    {
        case 0:  return std::sin (juce::MathConstants<double>::twoPi * ph);
        case 1:  return ph < 0.25 ? 4.0 * ph : (ph < 0.75 ? 2.0 - 4.0 * ph : 4.0 * ph - 4.0);
        case 2:  return 1.0 - 2.0 * ph;
        case 3:  return ph < 0.5 ? 1.0 : -1.0;
        case 5:  return readLfoTable (table, ph);
        default: return hold;
    }
}

struct GlobalLfoBank
{
    void setParams (const VoiceParams& p) { params = p; }

    void prepare (double sr)
    {
        if (sr > 0.0)
            sampleRate = sr;

        for (int l = 0; l < kNumLfos; ++l)
        {
            phase[l] = 0.25;
            hold[l] = 0.0;
            rateOct[l] = 0.0;
            values[l].fill (0.0f);
        }
        numSteps = 1;
    }

    void renderBlock (int numSamples, int retrigSample)
    {
        if (numSamples <= 0)
            return;

        const double hostBpm = (double) params.bpm->load();
        const double bpm = hostBpm > 1.0 ? hostBpm : 120.0;

        struct Cfg { bool global; bool retrig; bool sync; bool amtUni; int wave, dest; double rate, amt, startPhase; };
        Cfg cfg[kNumLfos];
        for (int l = 0; l < kNumLfos; ++l)
        {
            cfg[l].global     = params.lfoPoly[l]->load() < 0.5f;
            cfg[l].retrig     = params.lfoRetrig[l]->load() > 0.5f;
            cfg[l].sync       = params.lfoSync[l]->load() > 0.5f;
            cfg[l].wave       = (int) params.lfoWave[l]->load();
            cfg[l].dest       = (int) params.lfoDest[l]->load();
            cfg[l].rate       = (double) params.lfoRate[l]->load();
            cfg[l].amtUni     = (params.lfoAmtUni[l] != nullptr) && (params.lfoAmtUni[l]->load() > 0.5f);
            const double rawAmt = (double) params.lfoAmt[l]->load();
            cfg[l].amt        = cfg[l].amtUni ? (0.5 * (rawAmt + 1.0)) : rawAmt;
            cfg[l].startPhase = (double) params.lfoPhaseStart[l]->load() / 360.0;
            cfg[l].startPhase -= std::floor (cfg[l].startPhase);
        }

        const int steps = juce::jmin (kMaxGlobalSteps, (numSamples + kLfoControlRate - 1) / kLfoControlRate);
        const int retrigStep = (retrigSample >= 0) ? retrigSample / kLfoControlRate : -1;

        for (int s = 0; s < steps; ++s)
        {
            const int remaining = numSamples - s * kLfoControlRate;
            const int span = (s == steps - 1) ? remaining : juce::jmin (kLfoControlRate, remaining);
            const double dtSec = (double) span / sampleRate;

            double rateNew[kNumLfos] = {};

            for (int l = 0; l < kNumLfos; ++l)
            {
                const auto& c = cfg[l];
                if (! c.global)
                    continue;

                if (s == retrigStep && c.retrig)
                {
                    phase[l] = c.startPhase;
                    hold[l] = (double) random.nextFloat() * 2.0 - 1.0;
                }

                double v = lfoShape (c.wave, phase[l], hold[l], params.lfoTable[l]);
                if (c.amtUni)
                    v = v + 1.0;
                values[l][(size_t) s] = (float) v;

                double hz = c.rate;
                if (c.sync)
                    hz = (bpm / 60.0) / kLfoSyncBeats[lfoSyncIndexFromRate (c.rate)];
                hz *= std::exp2 (rateOct[l]);

                phase[l] += hz * dtSec;
                if (phase[l] >= 1.0)
                {
                    phase[l] -= std::floor (phase[l]);
                    hold[l] = (double) random.nextFloat() * 2.0 - 1.0;
                }

                if (c.dest >= kLfoDestFirstRate && c.dest < kLfoDestFirstRate + kNumLfos)
                    rateNew[c.dest - kLfoDestFirstRate] += v * c.amt * 3.0;
            }

            for (int l = 0; l < kNumLfos; ++l)
                rateOct[l] = rateNew[l];
        }

        numSteps = steps;
    }

    float getValue (int l, int samplePos) const
    {
        const int idx = juce::jlimit (0, numSteps - 1, samplePos / kLfoControlRate);
        return values[l][(size_t) idx];
    }

private:
    VoiceParams params;
    double sampleRate = 44100.0;
    double phase[kNumLfos] {};
    double hold[kNumLfos] {};
    double rateOct[kNumLfos] {};
    int numSteps = 1;
    juce::Random random;
    std::array<float, kMaxGlobalSteps> values[kNumLfos] {};
};
struct SynthSound : public juce::SynthesiserSound
{
    bool appliesToNote (int) override { return true; }
    bool appliesToChannel (int) override { return true; }
};

class Envelope
{
public:
    void setSampleRate (double newRate)
    {
        if (newRate > 0.0)
        {
            sampleRate = newRate;
            recalculate();
        }
    }

    void setParameters (float attackSec, float decaySec, float sustainLevel, float releaseSec)
    {
        const float sLim = juce::jlimit (0.0f, 1.0f, sustainLevel);
        if (attack == attackSec && decay == decaySec && sustain == sLim && release == releaseSec)
            return;

        attack = attackSec;
        decay = decaySec;
        sustain = sLim;
        release = releaseSec;
        recalculate();
    }

    void noteOn()  { state = State::attack; }

    void noteOff()
    {
        if (state != State::idle)
            state = State::release;
    }

    void reset()
    {
        state = State::idle;
        level = 0.0f;
    }

    bool isActive() const { return state != State::idle; }

    float getNextSample()
    {
        switch (state)
        {
            case State::idle:
                return 0.0f;

            case State::attack:
                level += attackInc;
                if (level >= 1.0f)
                {
                    level = 1.0f;
                    state = State::decay;
                }
                break;

            case State::decay:
                level = sustain + (level - sustain) * decayCoef;
                if (std::abs (level - sustain) <= kSilence)
                {
                    level = sustain;
                    state = State::sustain;
                }
                break;

            case State::sustain:
                level += (sustain - level) * sustainSmooth;
                break;

            case State::release:
                level *= releaseCoef;
                if (level <= kSilence)
                {
                    level = 0.0f;
                    state = State::idle;
                }
                break;
        }

        return level;
    }

private:
    enum class State { idle, attack, decay, sustain, release };

    static constexpr float kSilence = 0.0001f;

    void recalculate()
    {
        const double lnSilence = std::log ((double) kSilence);
        attackInc     = (float) (1.0 / ((double) juce::jmax (attack, 0.0005f) * sampleRate));
        decayCoef     = (float) std::exp (lnSilence / ((double) juce::jmax (decay, 0.0005f) * sampleRate));
        releaseCoef   = (float) std::exp (lnSilence / ((double) juce::jmax (release, 0.0005f) * sampleRate));
        sustainSmooth = (float) (1.0 - std::exp (-1.0 / (0.005 * sampleRate)));
    }

    State state = State::idle;
    double sampleRate = 44100.0;
    float level = 0.0f;

    float attack = 0.01f, decay = 0.3f, sustain = 0.7f, release = 0.3f;
    float attackInc = 0.0f, decayCoef = 0.0f, releaseCoef = 0.0f, sustainSmooth = 0.0f;
};
class SynthVoice : public juce::SynthesiserVoice
{
public:
    static constexpr int kMaxUnison = 16;

    explicit SynthVoice (const VoiceParams& p) : params (p)
    {
        for (int layer = 0; layer < diffrakt::kNumLayers; ++layer)
        {
            for (int slot = 0; slot < diffrakt::kNumSlots; ++slot)
            {
                for (auto& wt : wtOscs[(size_t) layer][(size_t) slot])
                    wt.setWavetable (params.units[layer][slot].wavetableData);
                granEngines[(size_t) layer][(size_t) slot].setData (params.units[layer][slot].granData);
            }
        }

        samplerEngine.setData (params.sampler.data);
    }

    void setFrakmentsSnapshot (int layer, int slot, std::shared_ptr<const frakments::Snapshot> snap)
    {
        if (layer < 0 || layer >= diffrakt::kNumLayers || slot < 0 || slot >= diffrakt::kNumSlots)
            return;

        params.units[layer][slot].frkSnapshot = std::move (snap);
    }

    void setGranularData (int layer, int slot, std::shared_ptr<const SamplerData> data)
    {
        if (layer < 0 || layer >= diffrakt::kNumLayers || slot < 0 || slot >= diffrakt::kNumSlots)
            return;

        params.units[layer][slot].granData = data;
        granEngines[(size_t) layer][(size_t) slot].setData (std::move (data));
    }

    void setWavetable (int layer, int slot, std::shared_ptr<const wavetable::WavetableData> wt)
    {
        if (layer < 0 || layer >= diffrakt::kNumLayers || slot < 0 || slot >= diffrakt::kNumSlots)
            return;

        params.units[layer][slot].wavetableData = wt;
        for (auto& osc : wtOscs[(size_t) layer][(size_t) slot])
            osc.setWavetable (wt);
    }

    void setSamplerData (std::shared_ptr<const SamplerData> data)
    {
        params.sampler.data = data;
        samplerEngine.setData (data);
    }

    void setTuningTable (const diffrakt::TuningTable* tbl) noexcept
    {
        params.tuningTable         = tbl;
        params.noise.tuningTable   = tbl;
        params.sampler.tuningTable = tbl;
    }

    void setOwnerStream (int stream) noexcept { ownerStream = stream; }
    int getOwnerStream() const noexcept { return ownerStream; }
    int getCurrentlyPlayingChannel() const noexcept { return ownerChannel; }

    int getNoteId() const noexcept { return noteId; }

    bool isUnitActiveForDisplay (int layer, int slot) const noexcept
    {
        if (layer < 0 || layer >= diffrakt::kNumLayers || slot < 0 || slot >= diffrakt::kNumSlots)
            return false;
        return units[(size_t) layer][(size_t) slot].activeInNote;
    }

    void setSamplerInstrument (std::shared_ptr<const msampler::Instrument> instrument)
    {
        samplerEngine.setInstrument (std::move (instrument));
    }

    void setNoiseVoiceSeed (std::uint32_t seed) noexcept { noiseEngine.setVoiceSeed (seed); }
    bool isNoiseActiveForDisplay() const noexcept { return noiseEngine.isActive(); }
    void setNoiseDisplayOwner (bool owner) noexcept { noiseDispOwner = owner; }

    void releaseNoiseIfStream (int oldStream)
    {
        if (ownerStream != oldStream)
            return;
        if (noiseEngine.isActive())
            noiseEngine.noteOff (true);
    }

    void releaseSamplerIfStream (int oldStream)
    {
        if (ownerStream != oldStream)
            return;
        if (samplerEngine.isActive())
            samplerEngine.noteOff (true, params.sampler);
    }

    bool isSamplerActiveForDisplay() const noexcept { return samplerEngine.isActive(); }

    void clearDisplayOwnership() noexcept
    {
        for (auto& row : unitDispOwner)
            row.fill (false);
        noiseDispOwner = false;
        samplerDispOwner = false;
        msegDispOwner = false;
    }

    void setUnitDisplayOwner (int layer, int slot, bool owner) noexcept
    {
        if (layer >= 0 && layer < diffrakt::kNumLayers && slot >= 0 && slot < diffrakt::kNumSlots)
            unitDispOwner[(size_t) layer][(size_t) slot] = owner;
    }

    void setSamplerDisplayOwner (bool owner) noexcept { samplerDispOwner = owner; }
    void setMsegDisplayOwner (bool owner) noexcept { msegDispOwner = owner; }

    void setNextArpMeta (float velo2, float slideOverrideSec) noexcept
    {
        arpVelo2 = juce::jlimit (0.0f, 1.0f, velo2);
        arpSlideOverrideSec = slideOverrideSec;
    }

    float getArpVelo2() const noexcept { return arpVelo2; }

    void triggerLegato (int midiNote, float velocity, float velo2, float slideOverrideSec)
    {
        targetNote = (double) midiNote;
        noteHeld = true;
        level = velocity * 0.2f;
        arpVelo2 = juce::jlimit (0.0f, 1.0f, velo2);
        arpSlideOverrideSec = slideOverrideSec;
        msegVelocity = velocity;
        msegNote = midiNote;
        if (noiseEngine.isActive())
            noiseEngine.setLegatoNote (midiNote, velocity);
        params.lastNote->store ((float) midiNote);
    }

    void releaseUnitIfStream (int layer, int slot, int oldStream)
    {
        if (ownerStream != oldStream)
            return;

        if (layer < 0 || layer >= diffrakt::kNumLayers || slot < 0 || slot >= diffrakt::kNumSlots)
            return;

        auto& rt = units[(size_t) layer][(size_t) slot];
        if (! rt.activeInNote)
            return;

        if (rt.activeKind == diffrakt::OscFM)
        {
            for (auto& fm : fmOscs[(size_t) layer][(size_t) slot])
                fm.noteOff (true);
        }
        else
        {
            rt.adsr.noteOff();
        }
        rt.filterAdsr.noteOff();
    }

    bool canPlaySound (juce::SynthesiserSound* s) override
    {
        return dynamic_cast<SynthSound*> (s) != nullptr;
    }

    void setCurrentPlaybackSampleRate (double newRate) override
    {
        juce::SynthesiserVoice::setCurrentPlaybackSampleRate (newRate);
        if (newRate > 0.0)
        {
            noiseEngine.setSampleRate (newRate);
            samplerEngine.setSampleRate (newRate);

            for (int layer = 0; layer < diffrakt::kNumLayers; ++layer)
            {
                for (int slot = 0; slot < diffrakt::kNumSlots; ++slot)
                {
                    auto& rt = units[(size_t) layer][(size_t) slot];
                    rt.adsr.setSampleRate (newRate);
                    rt.filterAdsr.setSampleRate (newRate);
                    rt.filter.prepare (newRate);

                    for (auto& wt : wtOscs[(size_t) layer][(size_t) slot])
                    {
                        wt.prepare (newRate);
                        wt.setWavetable (params.units[layer][slot].wavetableData);
                    }

                    for (auto& fm : fmOscs[(size_t) layer][(size_t) slot])
                        fm.prepare (newRate);

                    for (auto& frk : frkOscs[(size_t) layer][(size_t) slot])
                        frk.prepare (newRate);

                    granEngines[(size_t) layer][(size_t) slot].prepare (newRate);
                }
            }
        }
    }

    void startNote (int midiNote, float velocity,
                    juce::SynthesiserSound*, int pitchWheelPos) override
    {
        targetNote = (double) midiNote;
        noteHeld = true;
        bendSemitones = wheelToSemitones (pitchWheelPos);
        level = velocity * 0.2f;

        const double last = (double) params.lastNote->load();
        bool anyActive = false;

        for (int layer = 0; layer < diffrakt::kNumLayers; ++layer)
        {
            for (int slot = 0; slot < diffrakt::kNumSlots; ++slot)
            {
                const auto& up = params.units[layer][slot];
                auto& rt = units[(size_t) layer][(size_t) slot];

                const int kind = readSlotKind (up);
                const bool isImplemented = (kind != diffrakt::OscEmpty);
                const bool routeMatches = matchesStream (up.arpRoute, ownerStream);
                const bool isOn = isImplemented && routeMatches && (up.on != nullptr) && (up.on->load (std::memory_order_relaxed) > 0.5f);

                rt.activeKind = kind;
                rt.activeInNote = isOn;
                if (isOn)
                    anyActive = true;
                rt.filter.reset();

                if (! isOn)
                {
                    rt.adsr.reset();
                    rt.filterAdsr.reset();
                    for (auto& fm : fmOscs[(size_t) layer][(size_t) slot])
                        fm.reset();
                    granEngines[(size_t) layer][(size_t) slot].reset();
                    continue;
                }

                const double glideTime = (arpSlideOverrideSec >= 0.0f)
                                             ? (double) arpSlideOverrideSec
                                             : ((up.glide != nullptr) ? (double) up.glide->load() : 0.0);
                rt.glideNote = (glideTime > 0.0005 && last >= 0.0) ? last : targetNote;

                const int n = juce::jlimit (1, kMaxUnison, (up.unison != nullptr) ? (int) up.unison->load() : 1);
                const bool resetPhase = (up.reset != nullptr) && (up.reset->load() > 0.5f);
                const bool oneShot = (kind == diffrakt::OscWT) && (up.wtOneShot != nullptr) && (up.wtOneShot->load() > 0.5f);
                rt.instantAttack = oneShot;

                for (int u = 0; u < kMaxUnison; ++u)
                {
                    rt.phase[u] = (! resetPhase && (n > 1 || kind == diffrakt::OscWT)) ? (double) random.nextFloat() : 0.0;
                    rt.masterPhase[u] = rt.phase[u];
                    rt.syncDelta[u] = 0.0;
                    rt.driftVal[u] = rt.driftTarget[u] = random.nextFloat() * 2.0f - 1.0f;
                    rt.driftTimer[u] = 0;
                    rt.dt[u] = 0.0;
                    rt.gainL[u] = rt.gainR[u] = 0.0f;

                    if (kind == diffrakt::OscWT)
                    {
                        auto& wt = wtOscs[(size_t) layer][(size_t) slot][(size_t) u];
                        wt.setOneShot (oneShot);
                        wt.resetPhase (oneShot ? 0.0f : static_cast<float> (rt.phase[u]));
                    }
                    else if (kind == diffrakt::OscFRK)
                    {
                        frkOscs[(size_t) layer][(size_t) slot][(size_t) u].reset (static_cast<float> (rt.phase[u]));
                    }
                }

                if (kind == diffrakt::OscFM)
                {
                    const auto fmP = up.fm.read();
                    rt.activeUnisonCount = n;
                    for (int u = 0; u < kMaxUnison; ++u)
                    {
                        const float rPh = (n > 1 && ! resetPhase) ? random.nextFloat() : 0.0f;
                        fmOscs[(size_t) layer][(size_t) slot][(size_t) u].startNote (fmP, resetPhase, rPh);
                    }
                    rt.filterAdsr.setParameters (up.fAttack->load(), up.fDecay->load(), up.fSustain->load(), up.fRelease->load());
                    rt.filterAdsr.noteOn();
                }
                else
                {
                    if (kind == diffrakt::OscGRA)
                        granEngines[(size_t) layer][(size_t) slot].startNote();

                    updateUnitEnvelopes (up, rt);
                    rt.adsr.noteOn();
                    rt.filterAdsr.noteOn();
                }
            }
        }

        const bool noiseRouteMatches = matchesStream (params.noiseArpRoute, ownerStream);
        const bool noiseOn = noiseRouteMatches && (params.noise.on != nullptr) && (params.noise.on->load (std::memory_order_relaxed) > 0.5f);
        if (noiseOn)
        {
            anyActive = true;
            noiseEngine.startNote (midiNote, velocity, params.noise);
        }
        else
        {
            noiseEngine.reset();
        }

        const bool smpRouteMatches = matchesStream (params.samplerArpRoute, ownerStream);
        const bool smpOn = smpRouteMatches && (params.sampler.on != nullptr) && (params.sampler.on->load (std::memory_order_relaxed) > 0.5f);
        if (smpOn)
        {
            anyActive = true;
            samplerEngine.startNote (midiNote, velocity, params.sampler);
        }
        else
        {
            samplerEngine.reset();
        }

        if (anyActive)
        {
            params.lastNote->store ((float) midiNote);
            noteId = params.noteCounter->fetch_add (1, std::memory_order_relaxed) + 1;
        }
        else
        {
            noteId = 0;
        }

        msegVelocity = velocity;
        msegNote = midiNote;
        if (params.msegEngine != nullptr)
            for (int m = 0; m < mseg::kNumMsegs; ++m)
                msegPlayers[m].noteOn (params.msegEngine->getConfig (m).mode);

        for (int l = 0; l < kNumLfos; ++l)
        {
            lfoPhase[l] = (params.lfoRetrig[l]->load() > 0.5f)
                              ? (double) params.lfoPhaseStart[l]->load() / 360.0
                              : (double) random.nextFloat();
            lfoHold[l] = (double) random.nextFloat() * 2.0 - 1.0;
            lfoRateOct[l] = 0.0;
        }
        lfoAge = 0.0;
        lfoPitch = lfoCut = lfoDetune = lfoPw = lfoReso = lfoSyncSemis = 0.0;
        lfoWtPos = lfoWtWarp = lfoGraPos = 0.0;
        lfoFrkPos = lfoFrkDetail = lfoFrkNoise = lfoFrkOrganic = lfoFrkSpread = lfoFrkFmAmt = 0.0;
        lfoHasFrkPos = false;
        lfoVol = 1.0f;
    }

    void stopNote (float, bool allowTailOff) override
    {
        noteHeld = false;
        if (allowTailOff)
        {
            if (params.msegEngine != nullptr)
                for (int m = 0; m < mseg::kNumMsegs; ++m)
                    msegPlayers[m].noteOff (params.msegEngine->getConfig (m).mode);

            for (int layer = 0; layer < diffrakt::kNumLayers; ++layer)
                for (int slot = 0; slot < diffrakt::kNumSlots; ++slot)
                {
                    auto& rt = units[(size_t) layer][(size_t) slot];
                    if (rt.activeInNote)
                    {
                        if (rt.activeKind == diffrakt::OscFM)
                        {
                            for (auto& fm : fmOscs[(size_t) layer][(size_t) slot])
                                fm.noteOff (true);
                        }
                        else
                        {
                            rt.adsr.noteOff();
                        }
                        rt.filterAdsr.noteOff();
                    }
                }
            noiseEngine.noteOff (true);
            samplerEngine.noteOff (true, params.sampler);
        }
        else
        {
            for (int layer = 0; layer < diffrakt::kNumLayers; ++layer)
                for (int slot = 0; slot < diffrakt::kNumSlots; ++slot)
                {
                    auto& rt = units[(size_t) layer][(size_t) slot];
                    rt.adsr.reset();
                    rt.filterAdsr.reset();
                    rt.filter.reset();
                    rt.activeInNote = false;
                    for (auto& fm : fmOscs[(size_t) layer][(size_t) slot])
                        fm.reset();
                    granEngines[(size_t) layer][(size_t) slot].reset();
                }
            noiseEngine.reset();
            samplerEngine.reset();
            arpSlideOverrideSec = -1.0f;
            clearCurrentNote();
        }
    }

    void pitchWheelMoved (int newValue) override
    {
        bendSemitones = wheelToSemitones (newValue);
    }

    void controllerMoved (int, int) override {}

    void renderNextBlock (juce::AudioBuffer<float>& out,
                          int startSample, int numSamples) override
    {
        if (! isVoiceActive() || numSamples <= 0)
            return;

        const double sr = getSampleRate();
        const double hostBpm = (double) params.bpm->load();
        bpm = hostBpm > 1.0 ? hostBpm : 120.0;

        for (int l = 0; l < kNumLfos; ++l)
        {
            auto& c = lfo[l];
            c.wave = (int) params.lfoWave[l]->load();
            c.sync = params.lfoSync[l]->load() > 0.5f;
            c.dest = (int) params.lfoDest[l]->load();
            c.rate = (double) params.lfoRate[l]->load();
            c.amtUni = (params.lfoAmtUni[l] != nullptr) && (params.lfoAmtUni[l]->load() > 0.5f);
            const double rawAmt = (double) params.lfoAmt[l]->load();
            c.amt    = c.amtUni ? (0.5 * (rawAmt + 1.0)) : rawAmt;
            c.fade = (double) params.lfoFade[l]->load();
            c.poly = params.lfoPoly[l]->load() > 0.5f;
        }

        for (int blockOff = 0; blockOff < numSamples; blockOff += kLfoControlRate)
        {
            const int chunk = juce::jmin (kLfoControlRate, numSamples - blockOff);
            updateLfos (sr, startSample + blockOff, chunk);
            // destinos MSEG de esta voz: activos solo mientras se calcula este trozo
            const MsegEngine::VoiceModulation msegVoiceMod (params.msegEngine, msegOut);

            for (int layer = 0; layer < diffrakt::kNumLayers; ++layer)
            {
                for (int slot = 0; slot < diffrakt::kNumSlots; ++slot)
                {
                    const auto& up = params.units[layer][slot];
                    auto& rt = units[(size_t) layer][(size_t) slot];

                    const int kind = readSlotKind (up);
                    const bool isOn = (kind != diffrakt::OscEmpty)
                                   && matchesStream (up.arpRoute, ownerStream)
                                   && (up.on != nullptr)
                                   && (up.on->load (std::memory_order_relaxed) > 0.5f);

                    if (kind != rt.activeKind)
                    {
                        rt.activeKind = kind;
                        rt.activeInNote = false;
                        rt.filter.reset();
                        rt.adsr.reset();
                        rt.filterAdsr.reset();
                        for (auto& fm : fmOscs[(size_t) layer][(size_t) slot])
                            fm.reset();
                        granEngines[(size_t) layer][(size_t) slot].reset();
                    }

                    if (! isOn)
                    {
                        rt.activeInNote = false;
                        rt.filter.reset();
                        rt.adsr.reset();
                        rt.filterAdsr.reset();
                        for (auto& fm : fmOscs[(size_t) layer][(size_t) slot])
                            fm.reset();
                        granEngines[(size_t) layer][(size_t) slot].reset();
                        continue;
                    }

                    if (! rt.activeInNote)
                    {
                        if (! noteHeld)
                            continue;

                        rt.activeInNote = true;
                        if (noteId == 0)
                            noteId = params.noteCounter->fetch_add (1, std::memory_order_relaxed) + 1;
                        rt.glideNote = targetNote;
                        rt.filter.reset();
                        const int nUni = juce::jlimit (1, kMaxUnison, (up.unison != nullptr) ? (int) up.unison->load() : 1);
                        const bool rst = (up.reset != nullptr) && (up.reset->load() > 0.5f);

                        if (kind == diffrakt::OscFM)
                        {
                            const auto fmP = up.fm.read();
                            rt.activeUnisonCount = nUni;
                            for (int u = 0; u < kMaxUnison; ++u)
                                fmOscs[(size_t) layer][(size_t) slot][(size_t) u].startNote (fmP, rst, (nUni > 1 && ! rst) ? random.nextFloat() : 0.0f);
                            rt.filterAdsr.setParameters (up.fAttack->load(), up.fDecay->load(), up.fSustain->load(), up.fRelease->load());
                            rt.filterAdsr.noteOn();
                        }
                        else
                        {
                            for (int u = 0; u < kMaxUnison; ++u)
                            {
                                rt.phase[u] = 0.0;
                                rt.masterPhase[u] = 0.0;
                                if (kind == diffrakt::OscWT)
                                    wtOscs[(size_t) layer][(size_t) slot][(size_t) u].resetPhase (0.0f);
                                else if (kind == diffrakt::OscFRK)
                                    frkOscs[(size_t) layer][(size_t) slot][(size_t) u].reset (0.0f);
                            }
                            if (kind == diffrakt::OscGRA)
                                granEngines[(size_t) layer][(size_t) slot].startNote();

                            updateUnitEnvelopes (up, rt);
                            rt.adsr.noteOn();
                            rt.filterAdsr.noteOn();
                        }
                    }

                    if (kind == diffrakt::OscFM)
                    {
                        rt.filterAdsr.setParameters (up.fAttack->load(), up.fDecay->load(), up.fSustain->load(), up.fRelease->load());
                        if (! fmOscs[(size_t) layer][(size_t) slot][0].isActive (up.fm.read()))
                        {
                            rt.activeInNote = false;
                            continue;
                        }
                    }
                    else
                    {
                        updateUnitEnvelopes (up, rt);
                        if (! rt.adsr.isActive())
                        {
                            rt.activeInNote = false;
                            continue;
                        }
                    }

                    renderUnitChunk (up, rt, layer, slot, kind, out, startSample + blockOff, chunk, sr,
                                     unitDispOwner[(size_t) layer][(size_t) slot] && (blockOff + chunk >= numSamples));
                }
            }

            if (noiseEngine.isActive())
            {
                if (! matchesStream (params.noiseArpRoute, ownerStream))
                    noiseEngine.noteOff (true);

                auto& targetBuf = (params.noiseBusBuffer != nullptr && params.noiseBusBuffer->getNumSamples() >= out.getNumSamples())
                                      ? *params.noiseBusBuffer
                                      : out;
                noiseEngine.renderChunk (params.noise, targetBuf, startSample + blockOff, chunk,
                                         noiseDispOwner && (blockOff + chunk >= numSamples));
            }

            if (samplerEngine.isActive())
            {
                if (! matchesStream (params.samplerArpRoute, ownerStream))
                    samplerEngine.noteOff (true, params.sampler);

                auto& targetBuf = (params.samplerBusBuffer != nullptr && params.samplerBusBuffer->getNumSamples() >= out.getNumSamples())
                                      ? *params.samplerBusBuffer
                                      : out;
                samplerEngine.renderChunk (params.sampler, targetBuf, startSample + blockOff, chunk,
                                           samplerDispOwner && (blockOff + chunk >= numSamples));
            }
        }

        bool anyAlive = noiseEngine.isActive() || samplerEngine.isActive();
        for (int layer = 0; layer < diffrakt::kNumLayers && ! anyAlive; ++layer)
            for (int slot = 0; slot < diffrakt::kNumSlots && ! anyAlive; ++slot)
            {
                const auto& rt = units[(size_t) layer][(size_t) slot];
                if (rt.activeKind == diffrakt::OscFM)
                {
                    const auto& up = params.units[layer][slot];
                    if (rt.activeInNote && fmOscs[(size_t) layer][(size_t) slot][0].isActive (up.fm.read()))
                        anyAlive = true;
                }
                else if (rt.adsr.isActive())
                {
                    anyAlive = true;
                }
            }

        if (! anyAlive)
        {
            arpSlideOverrideSec = -1.0f;
            clearCurrentNote();
        }
    }
private:
    static constexpr int kNumModes = 10;
    static constexpr int kModeSub = 7;
    static constexpr int kModeHarmonic = 8;
    static constexpr int kModeChord = 9;

    static constexpr int kIntervals[kNumModes][kMaxUnison] =
    {
        {  0,  0,   0,  0,   0,  0,   0,  0,   0,  0,   0,  0,   0,  0,   0,  0 },
        {  0, 12, -12, 24,   0, 12, -12, 24,   0, 12, -12, 24,   0, 12, -12, 24 },
        {  0,  7,  12, 19,   0,  7,  12, 19,   0,  7,  12, 19,   0,  7,  12, 19 },
        {  0,  4,   7, 12,  16, 19,  24, 28,   0,  4,   7, 12,  16, 19,  24, 28 },
        {  0,  3,   7, 12,  15, 19,  24, 27,   0,  3,   7, 12,  15, 19,  24, 27 },
        {  0,  4,   7, 11,  12, 16,  19, 23,   0,  4,   7, 11,  12, 16,  19, 23 },
        {  0,  3,   7, 10,  12, 15,  19, 22,   0,  3,   7, 10,  12, 15,  19, 22 },
        {  0,  0,   0,  0,   0,  0,   0,  0,   0,  0,   0,  0,   0,  0,   0,  0 },
        {  0,  0,   0,  0,   0,  0,   0,  0,   0,  0,   0,  0,   0,  0,   0,  0 },
        {  0,  0,   0,  0,   0,  0,   0,  0,   0,  0,   0,  0,   0,  0,   0,  0 }
    };

    static constexpr int kDestPitch    = 1;
    static constexpr int kDestCutoff   = 2;
    static constexpr int kDestReso     = 3;
    static constexpr int kDestVolume   = 4;
    static constexpr int kDestDetune   = 5;
    static constexpr int kDestPW       = 6;
    static constexpr int kDestSyncFreq = 7;
    static constexpr int kDestLfoRate  = kLfoDestFirstRate;
    static constexpr int kDestWtPos    = 12;
    static constexpr int kDestWtWarp   = 13;
    static constexpr int kDestGraPos    = 14;
    static constexpr int kDestFrkPos    = 15;
    static constexpr int kDestFrkDetail = 16;
    static constexpr int kDestFrkNoise  = 17;
    static constexpr int kDestFrkOrg    = 18;
    static constexpr int kDestFrkSpread = 19;
    static constexpr int kDestFrkFmAmt  = 20;
    static constexpr int kDestFiltMorph = 21;

    struct OscUnitRuntime
    {
        bool instantAttack = false;   // ONE SHOT: el ataque no se suaviza
        Envelope adsr;
        Envelope filterAdsr;
        CreativeFilter filter;

        double phase[kMaxUnison] {};
        double masterPhase[kMaxUnison] {};
        double syncDelta[kMaxUnison] {};
        double dt[kMaxUnison] {};
        float gainL[kMaxUnison] {};
        float gainR[kMaxUnison] {};
        float driftVal[kMaxUnison] {};
        float driftTarget[kMaxUnison] {};
        int driftTimer[kMaxUnison] {};

        double pwNow = 0.5;
        double syncRatio = 1.0;
        double tuneOffset = 0.0;
        double glideNote = 60.0;
        int activeUnisonCount = 1;
        int activeKind = diffrakt::OscEmpty;
        bool activeInNote = false;
    };

    static int readSlotKind (const OscUnitParams& up) noexcept
    {
        if (up.slotType == nullptr)
            return diffrakt::OscEmpty;
        return diffrakt::slotTypeToOscKind (juce::roundToInt (up.slotType->load (std::memory_order_relaxed)));
    }

    static bool matchesStream (const std::atomic<int>* routePtr, int stream) noexcept
    {
        const int r = (routePtr != nullptr) ? routePtr->load (std::memory_order_relaxed) : 0;
        return r == stream;
    }

    static double frac (double x) { return x - std::floor (x); }

    float wheelToSemitones (int wheel) const
    {
        const float range = (params.pbRange != nullptr) ? params.pbRange->load (std::memory_order_relaxed) : 2.0f;
        return ((float) wheel - 8192.0f) / 8192.0f * range;
    }

    static void updateUnitEnvelopes (const OscUnitParams& up, OscUnitRuntime& rt)
    {
        rt.adsr.setParameters (rt.instantAttack ? 0.0f : up.attack->load(), up.decay->load(), up.sustain->load(), up.release->load());
        rt.filterAdsr.setParameters (up.fAttack->load(), up.fDecay->load(), up.fSustain->load(), up.fRelease->load());
    }

    void updateLfos (double sr, int samplePos, int spanSamples)
    {
        lfoAge += (double) spanSamples / sr;

        double pitch = 0.0, cut = 0.0, vol = 0.0, det = 0.0, pwMod = 0.0;
        double reso = 0.0, syncSt = 0.0, wtPosMod = 0.0, wtWarpMod = 0.0, graPosMod = 0.0;
        double frkPosMod = 0.0, frkDetMod = 0.0, frkNoiMod = 0.0, frkOrgMod = 0.0, frkSprMod = 0.0, frkFmMod = 0.0;
        double filtMorphMod = 0.0;
        bool hasFrkPos = false;
        double rateNew[kNumLfos] = {};

        // Suma una fuente (LFO o MSEG) a su destino
        auto apply = [&] (int dest, double v, double amt)
        {
            switch (dest)
            {
                case kDestPitch:    pitch     += v * amt * std::abs (amt) * 12.0; break;
                case kDestCutoff:   cut       += v * amt * 5.0; break;
                case kDestReso:     reso      += v * amt; break;
                case kDestVolume:   vol       += v * amt; break;
                case kDestDetune:   det       += v * amt * 300.0; break;
                case kDestPW:       pwMod     += v * amt * 0.45; break;
                case kDestSyncFreq: syncSt    += v * amt * 36.0; break;
                case kDestWtPos:    wtPosMod  += v * amt; break;
                case kDestWtWarp:   wtWarpMod += v * amt; break;
                case kDestGraPos:   graPosMod += v * amt; break;
                case kDestFrkPos:
                    frkPosMod += v * amt;
                    if (std::abs (amt) > 1.0e-4)
                        hasFrkPos = true;
                    break;
                case kDestFrkDetail: frkDetMod += v * amt; break;
                case kDestFrkNoise:  frkNoiMod += v * amt; break;
                case kDestFrkOrg:    frkOrgMod += v * amt; break;
                case kDestFrkSpread: frkSprMod += v * amt; break;
                case kDestFrkFmAmt:  frkFmMod  += v * amt; break;
                case kDestFiltMorph:
                    filtMorphMod += v * amt;
                    break;
                default:
                    if (dest >= kDestLfoRate && dest < kDestLfoRate + kNumLfos)
                        rateNew[dest - kLfoDestFirstRate] += v * amt * 3.0;
                    break;
            }
        };

        for (int l = 0; l < kNumLfos; ++l)
        {
            const auto& c = lfo[l];
            double v;

            if (c.poly)
            {
                double hz = c.rate;
                if (c.sync)
                    hz = (bpm / 60.0) / kLfoSyncBeats[lfoSyncIndexFromRate (c.rate)];
                hz *= std::exp2 (lfoRateOct[l]);

                lfoPhase[l] += hz * (double) spanSamples / sr;
                if (lfoPhase[l] >= 1.0)
                {
                    lfoPhase[l] -= std::floor (lfoPhase[l]);
                    lfoHold[l] = (double) random.nextFloat() * 2.0 - 1.0;
                }

                v = lfoShape (c.wave, lfoPhase[l], lfoHold[l], params.lfoTable[l]);
                if (c.amtUni)
                    v = v + 1.0;
            }
            else
            {
                v = (params.globalLfo != nullptr) ? (double) params.globalLfo->getValue (l, samplePos) : 0.0;
            }

            if (c.fade > 0.0005)
                v *= juce::jmin (1.0, lfoAge / c.fade);

            apply (c.dest, v, c.amt);
        }

        if (params.msegEngine != nullptr)
        {
            const auto& engine = *params.msegEngine;
            const bool newest = msegDispOwner;

            for (int n = 0; n < mseg::kNumMsegs; ++n)
            {
                const auto& c = engine.getConfig (n);
                float v = 0.0f;

                if (c.poly)
                {
                    auto& player = msegPlayers[n];
                    // NOTE OFF espera en el valor inicial hasta soltar la tecla
                    v = engine.output (n, (float) player.pos, msegVelocity);
                    if (newest)
                        engine.setPolyPosition (n, player.active ? (float) player.pos : -1.0f);
                    player.advance ((double) spanSamples / sr * c.stepsPerSecond * engine.keyFactor (n, msegNote),
                                    c.mode, c.length, engine.getAudioShape (n));
                }
                else
                {
                    v = engine.getMonoValue (n, samplePos);
                }

                msegOut[n] = v;

                if (c.dest != 0)
                    apply (c.dest, (double) v, (double) c.amt);
            }
        }

        lfoPitch = pitch;
        lfoCut = cut;
        lfoReso = reso;
        lfoDetune = det;
        lfoPw = pwMod;
        lfoSyncSemis = syncSt;
        lfoWtPos = wtPosMod;
        lfoWtWarp = wtWarpMod;
        lfoGraPos = graPosMod;
        lfoFrkPos = frkPosMod;
        lfoFrkDetail = frkDetMod;
        lfoFrkNoise = frkNoiMod;
        lfoFrkOrganic = frkOrgMod;
        lfoFrkSpread = frkSprMod;
        lfoFrkFmAmt = frkFmMod;
        lfoHasFrkPos = hasFrkPos;
        lfoFiltMorph = filtMorphMod;
        for (int l = 0; l < kNumLfos; ++l)
            lfoRateOct[l] = rateNew[l];
        lfoVol = (float) juce::jlimit (0.0, 2.0, 1.0 + vol);
    }
    void controlUpdateUnit (const OscUnitParams& up, OscUnitRuntime& rt, double sr, int n, int stepSamples, bool single = false)
    {
        const double glideTime = (arpSlideOverrideSec >= 0.0f)
                                     ? (double) arpSlideOverrideSec
                                     : (double) up.glide->load();
        const double driftAmt  = single ? 0.0 : (double) up.drift->load();
        const int mode = single ? 0 : juce::jlimit (0, kNumModes - 1, (int) up.unisonMode->load());
        const double detuneCents = single ? 0.0 : (double) up.detune->load();
        const double stereoAmt = (double) up.stereo->load();
        const double tilt = (double) up.tilt->load();

        rt.tuneOffset = (double) up.octave->load() * 12.0
                      + (double) up.semi->load()
                      + (double) up.fine->load() / 100.0;

        if (glideTime > 0.0005)
        {
            const double tau = glideTime / 3.0;
            const double coef = 1.0 - std::exp (-(double) stepSamples / (sr * tau));
            rt.glideNote += (targetNote - rt.glideNote) * coef;
        }
        else
        {
            rt.glideNote = targetNote;
        }

        const double baseHz = (params.tuningTable != nullptr)
                                  ? params.tuningTable->fractionalNoteToHz (rt.glideNote)
                                  : (440.0 * std::exp2 ((rt.glideNote - 69.0) / 12.0));
        const double driftCoef = (double) stepSamples / (0.5 * sr);
        const double detuneEff = juce::jmax (0.0, detuneCents + lfoDetune);
        const bool harmonic = (mode == kModeHarmonic);

        double weight[kMaxUnison];
        double panArr[kMaxUnison];
        double sumW2 = 0.0;

        for (int u = 0; u < n; ++u)
        {
            if (rt.driftTimer[u]-- <= 0)
            {
                rt.driftTarget[u] = random.nextFloat() * 2.0f - 1.0f;
                rt.driftTimer[u] = (int) ((0.5 + (double) random.nextFloat()) * sr / (double) juce::jmax (1, stepSamples));
            }
            rt.driftVal[u] += (rt.driftTarget[u] - rt.driftVal[u]) * (float) driftCoef;

            const double pos = (n > 1) ? 2.0 * (double) u / (double) (n - 1) - 1.0 : 0.0;
            const double cents = pos * detuneEff + (double) rt.driftVal[u] * driftAmt * 20.0;

            double interval = (double) kIntervals[mode][u];
            if (mode == kModeSub && n >= 2 && (u % 3) == 1)
                interval = -12.0;
            else if (harmonic)
                interval = 12.0 * std::log2 ((double) (u + 1));
            else if (mode == kModeChord)
            {
                const int cnt = juce::jlimit (1, kMaxUnison, params.chordCount->load (std::memory_order_relaxed));
                interval = (double) params.chordIntervals[u % cnt].load (std::memory_order_relaxed);
            }

            const double semis = (double) bendSemitones + rt.tuneOffset + lfoPitch
                               + interval + cents / 100.0;

            const double dtRaw = baseHz * std::exp2 (semis / 12.0) / sr;

            if (harmonic && dtRaw > 0.45)
            {
                rt.dt[u] = 0.0;
                weight[u] = 0.0;
            }
            else
            {
                rt.dt[u] = juce::jmin (0.49, dtRaw);
                weight[u] = harmonic ? std::pow (1.0 / (double) (u + 1), tilt) : 1.0;
            }

            sumW2 += weight[u] * weight[u];
            panArr[u] = pos * stereoAmt;
        }

        const double norm = (sumW2 > 1.0e-9) ? 1.4142135 / std::sqrt (sumW2) : 0.0;

        for (int u = 0; u < n; ++u)
        {
            const double panPos = juce::jlimit (-1.0, 1.0, panArr[u]);
            const double angle = (panPos + 1.0) * juce::MathConstants<double>::pi / 4.0;
            rt.gainL[u] = (float) (std::cos (angle) * norm * weight[u]);
            rt.gainR[u] = (float) (std::sin (angle) * norm * weight[u]);
        }
    }

    void renderUnitChunk (const OscUnitParams& up, OscUnitRuntime& rt,
                          int layer, int slot, int osc,
                          juce::AudioBuffer<float>& out, int startPos, int chunk, double sr,
                          bool publishDisplay)
    {
        const bool isGra = (osc == diffrakt::OscGRA);
        const bool isFrk = (osc == diffrakt::OscFRK);
        const int n = isGra ? 1 : juce::jlimit (1, kMaxUnison, (int) up.unison->load());
        controlUpdateUnit (up, rt, sr, n, chunk, isGra);

        const double unitVol    = (double) up.vol->load (std::memory_order_relaxed);
        const int filterType    = (int) up.filterType->load();
        const double cutoffBase = (double) up.cutoff->load();
        const double envAmt     = (double) up.envAmount->load();
        const double resoBase   = (double) up.resonance->load();
        const double keyTrack   = (up.keyTrack != nullptr) ? (double) up.keyTrack->load (std::memory_order_relaxed) : 0.0;
        const double driveDb    = (up.filterDrive != nullptr) ? (double) up.filterDrive->load (std::memory_order_relaxed) : 0.0;
        rt.filter.setDrive (driveDb);

        const int waveType = (osc == diffrakt::OscVA && up.wave != nullptr) ? (int) up.wave->load() : 0;
        const bool syncOn  = (osc == diffrakt::OscVA && up.sync != nullptr) && (up.sync->load() > 0.5f);
        fm_synth::FMEngineParams fmParams;

        frakments::Controls frkCtl;
        const frakments::Snapshot* frkSnap = nullptr;
        if (osc == diffrakt::OscVA)
        {
            const double pwBase   = (up.pw != nullptr) ? (double) up.pw->load() : 0.5;
            const double syncBase = (up.syncFreq != nullptr) ? (double) up.syncFreq->load() : 0.0;
            rt.pwNow = juce::jlimit (0.05, 0.95, pwBase + lfoPw);
            rt.syncRatio = std::exp2 (juce::jlimit (0.0, 36.0, syncBase + lfoSyncSemis) / 12.0);
        }
        else if (osc == diffrakt::OscWT && up.wavetableData != nullptr)
        {
            const float effWtPos  = std::clamp (up.wtPos->load() + static_cast<float> (lfoWtPos), 0.0f, 1.0f);
            const float effWtWarp = std::clamp (up.wtWarpAmt->load() + static_cast<float> (lfoWtWarp), 0.0f, 1.0f);
            const float wtInterp  = up.wtInterp->load();
            const bool wtSpec     = up.wtMorphMode->load() > 0.5f;
            const bool wtOneShot  = up.wtOneShot->load() > 0.5f;
            const int wtWMode     = (int) up.wtWarpMode->load();
            const bool wtHq       = up.wtHighQuality->load() > 0.5f;

            for (int u = 0; u < n; ++u)
            {
                auto& wt = wtOscs[(size_t) layer][(size_t) slot][(size_t) u];
                wt.setPosition (effWtPos);
                wt.setInterpolation (wtInterp);
                wt.setSpectralMode (wtSpec);
                wt.setOneShot (wtOneShot);
                wt.setWarpMode (wtWMode);
                wt.setWarpAmount (effWtWarp);
                wt.setHighQuality (wtHq);
                wt.updateControl();
                if (rt.dt[u] > 0.0)
                    wt.setIncrement (static_cast<float> (rt.dt[u]), sr);
            }

            if (up.dispWt != nullptr && unitDispOwner[(size_t) layer][(size_t) slot])
            {
                up.dispWt->pos.store (effWtPos, std::memory_order_relaxed);
                up.dispWt->warp.store (effWtWarp, std::memory_order_relaxed);
            }
        }
        else if (osc == diffrakt::OscFM)
        {
            fmParams = up.fm.read();
            for (int u = 0; u < n; ++u)
            {
                auto& fm = fmOscs[(size_t) layer][(size_t) slot][(size_t) u];
                if (u >= rt.activeUnisonCount)
                    fm.syncEnvelopesFrom (fmOscs[(size_t) layer][(size_t) slot][0]);
                fm.updateControl (fmParams, rt.dt[u] * sr, chunk);
            }
            rt.activeUnisonCount = n;
        }
        else if (isGra)
        {
            const auto gp = up.gra.read();
            const double tunedNote = (params.tuningTable != nullptr)
                                         ? params.tuningTable->fractionalNoteToSemis (rt.glideNote)
                                         : rt.glideNote;
            const double semis = (double) bendSemitones + rt.tuneOffset + lfoPitch
                               + (gp.keyTrack ? (tunedNote - 60.0) : 0.0);
            const double sampleBpm = (up.infoGra != nullptr) ? (double) up.infoGra->bpm.load (std::memory_order_relaxed) : 0.0;
            granEngines[(size_t) layer][(size_t) slot].updateControl (gp, std::exp2 (semis / 12.0), bpm, (float) lfoGraPos, sampleBpm);
        }
        else if (isFrk)
        {
            frkCtl = up.frk.read();
            const double rawPos = static_cast<double> (frkCtl.pos) + lfoFrkPos;

            if (lfoHasFrkPos || std::abs (lfoFrkPos) > 1.0e-5)
            {
                double foldedPos = std::fmod (std::abs (rawPos), 2.0);
                if (foldedPos > 1.0)
                    foldedPos = 2.0 - foldedPos;
                frkCtl.pos = static_cast<float> (std::clamp (foldedPos, 0.0, 1.0));
            }
            else
            {
                frkCtl.pos = std::clamp (static_cast<float> (rawPos), 0.0f, 1.0f);
            }

            frkCtl.detail  = std::clamp (frkCtl.detail  + static_cast<float> (lfoFrkDetail),  0.0f, 1.0f);
            frkCtl.noise   = std::clamp (frkCtl.noise   + static_cast<float> (lfoFrkNoise),   0.0f, 1.0f);
            frkCtl.organic = std::clamp (frkCtl.organic + static_cast<float> (lfoFrkOrganic), 0.0f, 1.0f);
            frkCtl.spread  = std::clamp (frkCtl.spread  + static_cast<float> (lfoFrkSpread),  0.0f, 1.0f);
            frkCtl.fmAmt   = std::clamp (frkCtl.fmAmt   + static_cast<float> (lfoFrkFmAmt),   0.0f, 1.0f);

            frkSnap = up.frkSnapshot.get();
        }
        const double resoEff = juce::jlimit (0.0, 1.0, resoBase + lfoReso);

        auto& targetBuf = (up.busBuffer != nullptr && up.busBuffer->getNumSamples() >= out.getNumSamples())
                              ? *up.busBuffer
                              : out;
        float* outL = targetBuf.getWritePointer (0);
        float* outR = (targetBuf.getNumChannels() > 1) ? targetBuf.getWritePointer (1) : nullptr;

        for (int i = 0; i < chunk; ++i)
        {
            const float env  = (osc == diffrakt::OscFM) ? 1.0f : rt.adsr.getNextSample();
            const float fenv = rt.filterAdsr.getNextSample();

            if (osc != diffrakt::OscFM && ! rt.adsr.isActive())
                break;

            if (i == 0)
            {
                const double mod = std::pow (2.0, envAmt * 7.0 * (double) fenv + lfoCut);
                const double tunedNote = (params.tuningTable != nullptr)
                                             ? params.tuningTable->fractionalNoteToSemis (rt.glideNote)
                                             : rt.glideNote;
                const double keyOctaves = ((tunedNote - 60.0) / 12.0) * keyTrack;
                const double fc = juce::jlimit (20.0, 0.45 * sr, cutoffBase * mod * std::exp2 (keyOctaves));
                const double morphBase = (up.filterMorph != nullptr) ? (double) up.filterMorph->load (std::memory_order_relaxed) : 0.0;
                const double morphEff = juce::jlimit (0.0, 1.0, morphBase + lfoFiltMorph);
                rt.filter.setCustomStore (up.customFilterStore);
                rt.filter.setCustomMorph (morphEff);
                rt.filter.setParams (filterType, fc, resoEff);

                if (up.dispFilter != nullptr && unitDispOwner[(size_t) layer][(size_t) slot])
                {
                    up.dispFilter->cutoff.store ((float) fc, std::memory_order_relaxed);
                    up.dispFilter->reso.store ((float) resoEff, std::memory_order_relaxed);
                    up.dispFilter->morph.store ((float) morphEff, std::memory_order_relaxed);
                    up.dispFilter->writes.fetch_add (1, std::memory_order_relaxed);
                }
            }

            double sumL = 0.0, sumR = 0.0;

            if (osc == diffrakt::OscFM)
            {
                for (int u = 0; u < n; ++u)
                {
                    if (rt.dt[u] <= 0.0)
                        continue;

                    const double o = static_cast<double> (fmOscs[(size_t) layer][(size_t) slot][(size_t) u].processSample (fmParams));
                    sumL += o * static_cast<double> (rt.gainL[u]);
                    sumR += o * static_cast<double> (rt.gainR[u]);
                }
            }
            else if (isGra)
            {
                float gl = 0.0f, gr = 0.0f;
                granEngines[(size_t) layer][(size_t) slot].process (gl, gr);
                sumL = (double) gl;
                sumR = (double) gr;
            }
            else if (isFrk)
            {
                auto& fOscs = frkOscs[(size_t) layer][(size_t) slot];
                for (int u = 0; u < n; ++u)
                {
                    if (rt.dt[u] <= 0.0)
                        continue;

                    const double seed = (n > 1) ? ((double) u / (double) (n - 1)) : 0.35;
                    float oL = 0.0f, oR = 0.0f;
                    fOscs[(size_t) u].processStereoSample (frkSnap, frkCtl, rt.dt[u], seed, oL, oR);
                    sumL += (double) oL * (double) rt.gainL[u];
                    sumR += (double) oR * (double) rt.gainR[u];
                }
            }
            else if (osc == diffrakt::OscWT)
            {
                for (int u = 0; u < n; ++u)
                {
                    if (rt.dt[u] <= 0.0)
                        continue;

                    const double o = (double) wtOscs[(size_t) layer][(size_t) slot][(size_t) u].processSample();
                    sumL += o * (double) rt.gainL[u];
                    sumR += o * (double) rt.gainR[u];
                }
            }
            else
            {
                for (int u = 0; u < n; ++u)
                {
                    const double dtM = rt.dt[u];
                    if (dtM <= 0.0)
                        continue;

                    double o;
                    if (! syncOn)
                    {
                        o = (double) oscillator (waveType, (float) rt.phase[u], (float) dtM, (float) rt.pwNow);
                        rt.phase[u] = frac (rt.phase[u] + dtM);
                        rt.masterPhase[u] = rt.phase[u];
                    }
                    else
                    {
                        const double dtS = juce::jmin (0.49, dtM * rt.syncRatio);
                        const double mph = rt.masterPhase[u];

                        o = (double) oscillator (waveType, (float) rt.phase[u], (float) dtS, (float) rt.pwNow);

                        const double toWrap = (1.0 - mph) / dtM;
                        const double slaveAtWrap = frac (rt.phase[u] + dtS * toWrap);

                        if (mph > 1.0 - dtM)
                        {
                            const double delta = (double) naiveShape (waveType, 0.0f, (float) rt.pwNow)
                                               - (double) naiveShape (waveType, (float) slaveAtWrap, (float) rt.pwNow);
                            o += 0.5 * delta * (double) polyBlep ((float) mph, (float) dtM);
                        }
                        else if (mph < dtM)
                        {
                            o += 0.5 * rt.syncDelta[u] * (double) polyBlep ((float) mph, (float) dtM);
                        }

                        rt.phase[u] = frac (rt.phase[u] + dtS);
                        double mnext = mph + dtM;
                        if (mnext >= 1.0)
                        {
                            const double over = mnext - 1.0;
                            rt.syncDelta[u] = (double) naiveShape (waveType, 0.0f, (float) rt.pwNow)
                                            - (double) naiveShape (waveType, (float) slaveAtWrap, (float) rt.pwNow);
                            rt.phase[u] = frac (over / dtM * dtS);
                            mnext = over;
                        }
                        rt.masterPhase[u] = mnext;
                    }

                    sumL += o * (double) rt.gainL[u];
                    sumR += o * (double) rt.gainR[u];
                }
            }

            float sampleL = 0.0f, sampleR = 0.0f;
            rt.filter.processStereo (sumL * unitVol, sumR * unitVol, sampleL, sampleR);

            const float amp = env * level * lfoVol;
            outL[startPos + i] += sampleL * amp;
            if (outR != nullptr)
                outR[startPos + i] += sampleR * amp;
        }

        if (isGra && publishDisplay && up.dispGra != nullptr)
            granEngines[(size_t) layer][(size_t) slot].publish (*up.dispGra);

        if (isFrk && publishDisplay && up.dispFrk != nullptr)
            up.dispFrk->playhead01.store (frkCtl.pos, std::memory_order_relaxed);
    }
    static float polyBlep (float t, float dt)
    {
        if (t < dt)
        {
            t /= dt;
            return t + t - t * t - 1.0f;
        }
        if (t > 1.0f - dt)
        {
            t = (t - 1.0f) / dt;
            return t * t + t + t + 1.0f;
        }
        return 0.0f;
    }

    static float naiveShape (int type, float ph, float pw)
    {
        switch (type)
        {
            case 0:  return std::sin (ph * juce::MathConstants<float>::twoPi);
            case 1:  return ph < 0.25f ? 4.0f * ph : (ph < 0.75f ? 2.0f - 4.0f * ph : 4.0f * ph - 4.0f);
            case 2:  return 2.0f * ph - 1.0f;
            default: return ph < pw ? 1.0f : -1.0f;
        }
    }

    static float oscillator (int type, float ph, float dt, float pw)
    {
        switch (type)
        {
            case 0:
                return std::sin (ph * juce::MathConstants<float>::twoPi);

            case 1:
                return ph < 0.25f ? 4.0f * ph : (ph < 0.75f ? 2.0f - 4.0f * ph : 4.0f * ph - 4.0f);

            case 2:
                return 2.0f * ph - 1.0f - polyBlep (ph, dt);

            default:
            {
                float v = ph < pw ? 1.0f : -1.0f;
                v += polyBlep (ph, dt);
                float t2 = ph - pw;
                if (t2 < 0.0f)
                    t2 += 1.0f;
                v -= polyBlep (t2, dt);
                return v - (2.0f * pw - 1.0f);
            }
        }
    }

    struct LfoCfg
    {
        int wave = 0, dest = 0;
        double rate = 1.0, amt = 0.0, fade = 0.0;
        bool sync = false, poly = true, amtUni = false;
    };

    VoiceParams params;
    juce::Random random;

    std::array<std::array<OscUnitRuntime, diffrakt::kNumSlots>, diffrakt::kNumLayers> units;
    std::array<std::array<std::array<wavetable::WTOscillator, kMaxUnison>, diffrakt::kNumSlots>, diffrakt::kNumLayers> wtOscs;
    std::array<std::array<std::array<fm_synth::FMOscillator, kMaxUnison>, diffrakt::kNumSlots>, diffrakt::kNumLayers> fmOscs;
    std::array<std::array<std::array<frakments::FrakmentsOscillator, kMaxUnison>, diffrakt::kNumSlots>, diffrakt::kNumLayers> frkOscs;
    std::array<std::array<granular::GranularEngine, diffrakt::kNumSlots>, diffrakt::kNumLayers> granEngines;
    NoiseVoiceEngine noiseEngine;
    SamplerVoiceEngine samplerEngine;

    LfoCfg lfo[kNumLfos];
    double lfoPhase[kNumLfos] {};
    double lfoHold[kNumLfos] {};
    double lfoRateOct[kNumLfos] {};
    double lfoAge = 0.0;
    double lfoPitch = 0.0, lfoCut = 0.0, lfoDetune = 0.0, lfoPw = 0.0;
    double lfoReso = 0.0, lfoSyncSemis = 0.0;
    double lfoWtPos = 0.0, lfoWtWarp = 0.0, lfoGraPos = 0.0;
    double lfoFrkPos = 0.0, lfoFrkDetail = 0.0, lfoFrkNoise = 0.0, lfoFrkOrganic = 0.0, lfoFrkSpread = 0.0, lfoFrkFmAmt = 0.0;
    bool lfoHasFrkPos = false;
    double lfoFiltMorph = 0.0;
    float lfoVol = 1.0f;

    mseg::Player msegPlayers[mseg::kNumMsegs];
    float msegVelocity = 1.0f;
    int msegNote = 60;
    float msegOut[mseg::kNumMsegs] {};
    double bpm = 120.0;

    double targetNote = 60.0;
    bool noteHeld = false;
    float bendSemitones = 0.0f;
    float level = 0.0f;
    int noteId = 0;

    std::array<std::array<bool, diffrakt::kNumSlots>, diffrakt::kNumLayers> unitDispOwner {};
    bool noiseDispOwner = false;
    bool samplerDispOwner = false;
    bool msegDispOwner = false;

    int ownerStream = 0;
    int ownerChannel = 1;
    float arpVelo2 = 1.0f;
    float arpSlideOverrideSec = -1.0f;
};
