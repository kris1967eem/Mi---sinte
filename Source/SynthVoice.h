#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <cmath>
#include "Wavetable/WTOscillator.h"

constexpr int kLfoTableSize = 2048;
constexpr int kNumLfos = 4;
constexpr int kLfoControlRate = 16;
constexpr int kMaxGlobalSteps = 2048;
constexpr int kMaxOscLayers = 2; // Capa 1 activa + Capa 2 preparada

inline constexpr int kNumLfoSyncs = 19;
inline constexpr double kLfoBeats[kNumLfoSyncs] =
{
    1.0,
    32.0, 16.0, 8.0, 4.0, 2.0, 1.0, 0.5, 0.25, 0.125,
    64.0 / 3.0, 32.0 / 3.0, 16.0 / 3.0, 8.0 / 3.0, 4.0 / 3.0,
    2.0 / 3.0, 1.0 / 3.0, 1.0 / 6.0, 1.0 / 12.0
};

inline constexpr int kLfoDestFirstRate = 8;

struct GlobalLfoBank;

// Parametros por capa de oscilador (facilita anadir Oscilador 2 en el futuro)
struct OscLayerParams
{
    std::atomic<float>* oscType       = nullptr; // 0 = VA, 1 = WT
    std::atomic<float>* wave          = nullptr;
    std::atomic<float>* octave        = nullptr;
    std::atomic<float>* semi          = nullptr;
    std::atomic<float>* fine          = nullptr;
    std::atomic<float>* pw            = nullptr;
    std::atomic<float>* sync          = nullptr;
    std::atomic<float>* syncFreq      = nullptr;
    std::atomic<float>* reset         = nullptr;
    std::atomic<float>* oscVol        = nullptr;

    std::atomic<float>* wtPos         = nullptr;
    std::atomic<float>* wtInterp      = nullptr;
    std::atomic<float>* wtMorphMode   = nullptr;
    std::atomic<float>* wtOneShot     = nullptr;
    std::atomic<float>* wtWarpMode    = nullptr;
    std::atomic<float>* wtWarpAmt     = nullptr;
    std::atomic<float>* wtHighQuality = nullptr;
    std::shared_ptr<const wavetable::WavetableData> wavetableData = nullptr;
};

struct VoiceParams
{
    OscLayerParams oscLayers[kMaxOscLayers];

    // Envolvente de amplitud
    std::atomic<float>* attack  = nullptr;
    std::atomic<float>* decay   = nullptr;
    std::atomic<float>* sustain = nullptr;
    std::atomic<float>* release = nullptr;

    // Filtro y su envolvente
    std::atomic<float>* filterType = nullptr;
    std::atomic<float>* cutoff     = nullptr;
    std::atomic<float>* resonance  = nullptr;
    std::atomic<float>* envAmount  = nullptr;
    std::atomic<float>* fAttack    = nullptr;
    std::atomic<float>* fDecay     = nullptr;
    std::atomic<float>* fSustain   = nullptr;
    std::atomic<float>* fRelease   = nullptr;

    // Unison, drift y glide
    std::atomic<float>* unison     = nullptr;
    std::atomic<float>* unisonMode = nullptr;
    std::atomic<float>* detune     = nullptr;
    std::atomic<float>* stereo     = nullptr;
    std::atomic<float>* tilt       = nullptr;
    std::atomic<float>* drift      = nullptr;
    std::atomic<float>* glide      = nullptr;

    // LFOs
    std::atomic<float>* lfoWave[kNumLfos]       {};
    std::atomic<float>* lfoRate[kNumLfos]       {};
    std::atomic<float>* lfoSync[kNumLfos]       {};
    std::atomic<float>* lfoAmt[kNumLfos]        {};
    std::atomic<float>* lfoDest[kNumLfos]       {};
    std::atomic<float>* lfoRetrig[kNumLfos]     {};
    std::atomic<float>* lfoFade[kNumLfos]       {};
    std::atomic<float>* lfoPhaseStart[kNumLfos] {};
    std::atomic<float>* lfoPoly[kNumLfos]       {};
    const std::atomic<float>* lfoTable[kNumLfos] {};

    std::atomic<float>* bpm = nullptr;
    const GlobalLfoBank* globalLfo = nullptr;
    std::atomic<float>* lastNote = nullptr;

    // Displays en vivo (filtro y modulacion de wavetable)
    std::atomic<float>* dispCutoff  = nullptr;
    std::atomic<float>* dispReso    = nullptr;
    std::atomic<int>*   dispWrites  = nullptr;
    std::atomic<float>* dispWtPos   = nullptr;
    std::atomic<float>* dispWtWarp  = nullptr;
    std::atomic<int>*   noteCounter = nullptr;

    const std::atomic<int>* chordIntervals = nullptr;
    const std::atomic<int>* chordCount     = nullptr;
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
        case 2:  return 2.0 * ph - 1.0;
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

        struct Cfg { bool global; bool retrig; int wave, sync, dest; double rate, amt, startPhase; };
        Cfg cfg[kNumLfos];
        for (int l = 0; l < kNumLfos; ++l)
        {
            cfg[l].global     = params.lfoPoly[l]->load() < 0.5f;
            cfg[l].retrig     = params.lfoRetrig[l]->load() > 0.5f;
            cfg[l].wave       = (int) params.lfoWave[l]->load();
            cfg[l].sync       = juce::jlimit (0, kNumLfoSyncs - 1, (int) params.lfoSync[l]->load());
            cfg[l].dest       = (int) params.lfoDest[l]->load();
            cfg[l].rate       = (double) params.lfoRate[l]->load();
            cfg[l].amt        = (double) params.lfoAmt[l]->load();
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

                const double v = lfoShape (c.wave, phase[l], hold[l], params.lfoTable[l]);
                values[l][(size_t) s] = (float) v;

                double hz = c.rate;
                if (c.sync > 0)
                    hz = (bpm / 60.0) / kLfoBeats[c.sync];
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
        for (int layer = 0; layer < kMaxOscLayers; ++layer)
            for (auto& osc : wtOscs[layer])
                osc.setWavetable (params.oscLayers[layer].wavetableData);
    }

    void setWavetable (int layer, std::shared_ptr<const wavetable::WavetableData> wt)
    {
        if (layer < 0 || layer >= kMaxOscLayers)
            return;

        params.oscLayers[layer].wavetableData = wt;
        for (auto& osc : wtOscs[layer])
            osc.setWavetable (wt);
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
            adsr.setSampleRate (newRate);
            filterAdsr.setSampleRate (newRate);

            for (int layer = 0; layer < kMaxOscLayers; ++layer)
            {
                for (auto& osc : wtOscs[layer])
                {
                    osc.prepare (newRate);
                    osc.setWavetable (params.oscLayers[layer].wavetableData);
                }
            }
        }
    }

    void startNote (int midiNote, float velocity,
                    juce::SynthesiserSound*, int pitchWheelPos) override
    {
        targetNote = (double) midiNote;
        bendSemitones = wheelToSemitones (pitchWheelPos);
        level = velocity * 0.2f;

        const double glideTime = (double) params.glide->load();
        const double last = (double) params.lastNote->load();
        glideNote = (glideTime > 0.0005 && last >= 0.0) ? last : targetNote;
        params.lastNote->store ((float) midiNote);
        noteId = params.noteCounter->fetch_add (1, std::memory_order_relaxed) + 1;

        const auto& osc1 = params.oscLayers[0];
        const int n = juce::jlimit (1, kMaxUnison, (int) params.unison->load());
        const bool resetPhase = (osc1.reset != nullptr) && (osc1.reset->load() > 0.5f);
        const bool oneShot = (osc1.wtOneShot != nullptr) && (osc1.wtOneShot->load() > 0.5f);

        for (int u = 0; u < kMaxUnison; ++u)
        {
            phase[u] = (n > 1 && ! resetPhase) ? (double) random.nextFloat() : 0.0;
            masterPhase[u] = phase[u];

            auto& osc = wtOscs[0][(size_t) u];
            osc.setOneShot (oneShot);
            osc.resetPhase (oneShot ? 0.0f : static_cast<float> (phase[u]));

            syncDelta[u] = 0.0;
            driftVal[u] = driftTarget[u] = random.nextFloat() * 2.0f - 1.0f;
            driftTimer[u] = 0;
            dt[u] = 0.0;
            gainL[u] = gainR[u] = 0.0f;
        }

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
        lfoWtPos = lfoWtWarp = 0.0;
        lfoOsc2WtPos = lfoOsc2WtWarp = 0.0;
        lfoVol = 1.0f;

        sL1 = sL2 = sR1 = sR2 = 0.0;
        coefCounter = 0;
        updateEnvelopes();
        adsr.noteOn();
        filterAdsr.noteOn();
    }

    void stopNote (float, bool allowTailOff) override
    {
        if (allowTailOff)
        {
            adsr.noteOff();
            filterAdsr.noteOff();
        }
        else
        {
            adsr.reset();
            filterAdsr.reset();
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
        if (! isVoiceActive())
            return;

        updateEnvelopes();

        const auto& osc1 = params.oscLayers[0];
        const double sr = getSampleRate();
        const int waveType = (osc1.wave != nullptr) ? (int) osc1.wave->load() : 0;
        const int filterType = (int) params.filterType->load();
        const double cutoff = (double) params.cutoff->load();
        const double amount = (double) params.envAmount->load();
        const double resoBase = (double) params.resonance->load();
        const double pwBase = (osc1.pw != nullptr) ? (double) osc1.pw->load() : 0.5;
        const bool syncOn = (osc1.sync != nullptr) && (osc1.sync->load() > 0.5f);
        const double syncBase = (osc1.syncFreq != nullptr) ? (double) osc1.syncFreq->load() : 0.0;
        const double tilt = (double) params.tilt->load();
        const double oscVol = osc1.oscVol != nullptr
                                ? (double) osc1.oscVol->load (std::memory_order_relaxed)
                                : 1.0;

        const int n = juce::jlimit (1, kMaxUnison, (int) params.unison->load());
        const int mode = juce::jlimit (0, kNumModes - 1, (int) params.unisonMode->load());
        const double detuneCents = (double) params.detune->load();
        const double stereoAmt = (double) params.stereo->load();
        const double driftAmt = (double) params.drift->load();
        const double glideTime = (double) params.glide->load();

        const int oscType = (osc1.oscType != nullptr) ? (int) osc1.oscType->load() : 0;
        const bool isWavetable = (oscType == 1) && (osc1.wavetableData != nullptr);

        const float baseWtPos     = (osc1.wtPos != nullptr)         ? osc1.wtPos->load() : 0.0f;
        const float wtInterp      = (osc1.wtInterp != nullptr)      ? osc1.wtInterp->load() : 1.0f;
        const bool wtSpectral     = (osc1.wtMorphMode != nullptr)   ? (osc1.wtMorphMode->load() > 0.5f) : false;
        const bool wtOneShot      = (osc1.wtOneShot != nullptr)     ? (osc1.wtOneShot->load() > 0.5f) : false;
        const int wtWarpMode      = (osc1.wtWarpMode != nullptr)    ? (int) osc1.wtWarpMode->load() : 0;
        const float baseWtWarpAmt = (osc1.wtWarpAmt != nullptr)     ? osc1.wtWarpAmt->load() : 0.0f;
        const bool wtHq           = (osc1.wtHighQuality != nullptr) ? (osc1.wtHighQuality->load() > 0.5f) : true;

        if (isWavetable)
        {
            for (int u = 0; u < n; ++u)
            {
                auto& osc = wtOscs[0][(size_t) u];
                osc.setInterpolation (wtInterp);
                osc.setSpectralMode (wtSpectral);
                osc.setOneShot (wtOneShot);
                osc.setWarpMode (wtWarpMode);
                osc.setHighQuality (wtHq);
            }
        }

        tuneOffset = ((osc1.octave != nullptr) ? (double) osc1.octave->load() * 12.0 : 0.0)
                   + ((osc1.semi != nullptr)   ? (double) osc1.semi->load() : 0.0)
                   + ((osc1.fine != nullptr)   ? (double) osc1.fine->load() / 100.0 : 0.0);

        const double hostBpm = (double) params.bpm->load();
        bpm = hostBpm > 1.0 ? hostBpm : 120.0;
        for (int l = 0; l < kNumLfos; ++l)
        {
            auto& c = lfo[l];
            c.wave = (int) params.lfoWave[l]->load();
            c.sync = juce::jlimit (0, kNumLfoSyncs - 1, (int) params.lfoSync[l]->load());
            c.dest = (int) params.lfoDest[l]->load();
            c.rate = (double) params.lfoRate[l]->load();
            c.amt  = (double) params.lfoAmt[l]->load();
            c.fade = (double) params.lfoFade[l]->load();
            c.poly = params.lfoPoly[l]->load() > 0.5f;
        }

        for (int i = 0; i < numSamples; ++i)
        {
            const float env = adsr.getNextSample();
            const float fenv = filterAdsr.getNextSample();

            if (! adsr.isActive())
            {
                clearCurrentNote();
                break;
            }

            if (coefCounter-- <= 0)
            {
                coefCounter = 15;
                updateLfos (sr, startSample + i);

                pwNow = juce::jlimit (0.05, 0.95, pwBase + lfoPw);
                syncRatio = std::exp2 (juce::jlimit (0.0, 36.0, syncBase + lfoSyncSemis) / 12.0);

                const double resoEff = juce::jlimit (0.0, 1.0, resoBase + lfoReso);
                k = 1.0 / (0.5 * std::pow (40.0, resoEff));

                controlUpdate (sr, n, mode, detuneCents, stereoAmt, driftAmt, glideTime, tilt);

                const float effWtPos  = std::clamp (baseWtPos + static_cast<float> (lfoWtPos), 0.0f, 1.0f);
                const float effWtWarp = std::clamp (baseWtWarpAmt + static_cast<float> (lfoWtWarp), 0.0f, 1.0f);

                if (isWavetable)
                {
                    for (int u = 0; u < n; ++u)
                    {
                        auto& osc = wtOscs[0][(size_t) u];
                        osc.setPosition (effWtPos);
                        osc.setWarpAmount (effWtWarp);
                        osc.updateControl();
                        if (dt[u] > 0.0)
                            osc.setIncrement (static_cast<float> (dt[u]), sr);
                    }
                }

                const double mod = std::pow (2.0, amount * 7.0 * (double) fenv + lfoCut);
                const double fc = juce::jlimit (20.0, 0.45 * sr, cutoff * mod);
                g = std::tan (juce::MathConstants<double>::pi * fc / sr);
                h = 1.0 / (1.0 + g * (g + k));

                if (noteId == params.noteCounter->load (std::memory_order_relaxed))
                {
                    params.dispCutoff->store ((float) fc, std::memory_order_relaxed);
                    params.dispReso->store ((float) resoEff, std::memory_order_relaxed);
                    params.dispWrites->fetch_add (1, std::memory_order_relaxed);

                    if (params.dispWtPos != nullptr)
                        params.dispWtPos->store (effWtPos, std::memory_order_relaxed);
                    if (params.dispWtWarp != nullptr)
                        params.dispWtWarp->store (effWtWarp, std::memory_order_relaxed);
                }
            }

            double sumL = 0.0, sumR = 0.0;

            if (isWavetable)
            {
                for (int u = 0; u < n; ++u)
                {
                    if (dt[u] <= 0.0)
                        continue;

                    const double o = (double) wtOscs[0][(size_t) u].processSample();
                    sumL += o * (double) gainL[u];
                    sumR += o * (double) gainR[u];
                }
            }
            else
            {
                for (int u = 0; u < n; ++u)
                {
                    const double dtM = dt[u];
                    if (dtM <= 0.0)
                        continue;

                    double o;
                    if (! syncOn)
                    {
                        o = (double) oscillator (waveType, (float) phase[u], (float) dtM, (float) pwNow);
                        phase[u] = frac (phase[u] + dtM);
                        masterPhase[u] = phase[u];
                    }
                    else
                    {
                        const double dtS = juce::jmin (0.49, dtM * syncRatio);
                        const double mph = masterPhase[u];

                        o = (double) oscillator (waveType, (float) phase[u], (float) dtS, (float) pwNow);

                        const double toWrap = (1.0 - mph) / dtM;
                        const double slaveAtWrap = frac (phase[u] + dtS * toWrap);

                        if (mph > 1.0 - dtM)
                        {
                            const double delta = (double) naiveShape (waveType, 0.0f, (float) pwNow)
                                               - (double) naiveShape (waveType, (float) slaveAtWrap, (float) pwNow);
                            o += 0.5 * delta * (double) polyBlep ((float) mph, (float) dtM);
                        }
                        else if (mph < dtM)
                        {
                            o += 0.5 * syncDelta[u] * (double) polyBlep ((float) mph, (float) dtM);
                        }

                        phase[u] = frac (phase[u] + dtS);
                        double mnext = mph + dtM;
                        if (mnext >= 1.0)
                        {
                            const double over = mnext - 1.0;
                            syncDelta[u] = (double) naiveShape (waveType, 0.0f, (float) pwNow)
                                         - (double) naiveShape (waveType, (float) slaveAtWrap, (float) pwNow);
                            phase[u] = frac (over / dtM * dtS);
                            mnext = over;
                        }
                        masterPhase[u] = mnext;
                    }

                    sumL += o * (double) gainL[u];
                    sumR += o * (double) gainR[u];
                }
            }

            const float amp = env * level * lfoVol;
            const float outL = (float) processFilter (sumL * oscVol, filterType, sL1, sL2) * amp;
            const float outR = (float) processFilter (sumR * oscVol, filterType, sR1, sR2) * amp;

            for (int c = 0; c < out.getNumChannels(); ++c)
                out.addSample (c, startSample + i, c == 0 ? outL : outR);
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

    // Destinos de modulacion LFO (12..13 = WT capa 1; 14..15 reservados para capa 2)
    static constexpr int kDestPitch      = 1;
    static constexpr int kDestCutoff     = 2;
    static constexpr int kDestReso       = 3;
    static constexpr int kDestVolume     = 4;
    static constexpr int kDestDetune     = 5;
    static constexpr int kDestPW         = 6;
    static constexpr int kDestSyncFreq   = 7;
    static constexpr int kDestLfoRate    = kLfoDestFirstRate; // 8..11
    static constexpr int kDestWtPos      = 12;
    static constexpr int kDestWtWarp     = 13;
    static constexpr int kDestOsc2WtPos  = 14;
    static constexpr int kDestOsc2WtWarp = 15;

    static double frac (double x) { return x - std::floor (x); }

    void updateLfos (double sr, int samplePos)
    {
        lfoAge += 16.0 / sr;

        double pitch = 0.0, cut = 0.0, vol = 0.0, det = 0.0, pwMod = 0.0;
        double reso = 0.0, syncSt = 0.0, wtPosMod = 0.0, wtWarpMod = 0.0;
        double osc2PosMod = 0.0, osc2WarpMod = 0.0;
        double rateNew[kNumLfos] = {};

        for (int l = 0; l < kNumLfos; ++l)
        {
            const auto& c = lfo[l];
            double v;

            if (c.poly)
            {
                double hz = c.rate;
                if (c.sync > 0)
                    hz = (bpm / 60.0) / kLfoBeats[c.sync];
                hz *= std::exp2 (lfoRateOct[l]);

                lfoPhase[l] += hz * 16.0 / sr;
                if (lfoPhase[l] >= 1.0)
                {
                    lfoPhase[l] -= std::floor (lfoPhase[l]);
                    lfoHold[l] = (double) random.nextFloat() * 2.0 - 1.0;
                }

                v = lfoShape (c.wave, lfoPhase[l], lfoHold[l], params.lfoTable[l]);
            }
            else
            {
                v = (params.globalLfo != nullptr) ? (double) params.globalLfo->getValue (l, samplePos) : 0.0;
            }

            if (c.fade > 0.0005)
                v *= juce::jmin (1.0, lfoAge / c.fade);

            switch (c.dest)
            {
                case kDestPitch:      pitch       += v * c.amt * std::abs (c.amt) * 12.0; break;
                case kDestCutoff:     cut         += v * c.amt * 5.0; break;
                case kDestReso:       reso        += v * c.amt; break;
                case kDestVolume:     vol         += v * c.amt; break;
                case kDestDetune:     det         += v * c.amt * 300.0; break;
                case kDestPW:         pwMod       += v * c.amt * 0.45; break;
                case kDestSyncFreq:   syncSt      += v * c.amt * 36.0; break;
                case kDestWtPos:      wtPosMod    += v * c.amt; break;
                case kDestWtWarp:     wtWarpMod   += v * c.amt; break;
                case kDestOsc2WtPos:  osc2PosMod  += v * c.amt; break;
                case kDestOsc2WtWarp: osc2WarpMod += v * c.amt; break;
                default:
                    if (c.dest >= kDestLfoRate && c.dest < kDestLfoRate + kNumLfos)
                        rateNew[c.dest - kDestLfoRate] += v * c.amt * 3.0;
                    break;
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
        lfoOsc2WtPos = osc2PosMod;
        lfoOsc2WtWarp = osc2WarpMod;
        for (int l = 0; l < kNumLfos; ++l)
            lfoRateOct[l] = rateNew[l];
        lfoVol = (float) juce::jlimit (0.0, 2.0, 1.0 + vol);
    }

    void controlUpdate (double sr, int n, int mode, double detuneCents,
                        double stereoAmt, double driftAmt, double glideTime, double tilt)
    {
        if (glideTime > 0.0005)
        {
            const double tau = glideTime / 3.0;
            const double coef = 1.0 - std::exp (-16.0 / (sr * tau));
            glideNote += (targetNote - glideNote) * coef;
        }
        else
        {
            glideNote = targetNote;
        }

        const double baseHz = 440.0 * std::exp2 ((glideNote - 69.0) / 12.0);
        const double driftCoef = 16.0 / (0.5 * sr);
        const double detuneEff = juce::jmax (0.0, detuneCents + lfoDetune);
        const bool harmonic = (mode == kModeHarmonic);

        double weight[kMaxUnison];
        double panArr[kMaxUnison];
        double sumW2 = 0.0;

        for (int u = 0; u < n; ++u)
        {
            if (driftTimer[u]-- <= 0)
            {
                driftTarget[u] = random.nextFloat() * 2.0f - 1.0f;
                driftTimer[u] = (int) ((0.5 + (double) random.nextFloat()) * sr / 16.0);
            }
            driftVal[u] += (driftTarget[u] - driftVal[u]) * (float) driftCoef;

            const double pos = (n > 1) ? 2.0 * (double) u / (double) (n - 1) - 1.0 : 0.0;
            const double cents = pos * detuneEff + (double) driftVal[u] * driftAmt * 20.0;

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

            const double semis = (double) bendSemitones + tuneOffset + lfoPitch
                               + interval + cents / 100.0;

            const double dtRaw = baseHz * std::exp2 (semis / 12.0) / sr;

            if (harmonic && dtRaw > 0.45)
            {
                dt[u] = 0.0;
                weight[u] = 0.0;
            }
            else
            {
                dt[u] = juce::jmin (0.49, dtRaw);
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
            gainL[u] = (float) (std::cos (angle) * norm * weight[u]);
            gainR[u] = (float) (std::sin (angle) * norm * weight[u]);
        }
    }

    static float wheelToSemitones (int wheel)
    {
        return ((float) wheel - 8192.0f) / 8192.0f * 2.0f;
    }

    double processFilter (double x, int type, double& st1, double& st2)
    {
        const double hp = (x - (k + g) * st1 - st2) * h;
        const double bp = g * hp + st1;
        const double lp = g * bp + st2;
        st1 = g * hp + bp;
        st2 = g * bp + lp;

        switch (type)
        {
            case 0:  return lp;
            case 1:  return hp;
            case 2:  return k * bp;
            default: return hp + lp;
        }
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

    void updateEnvelopes()
    {
        adsr.setParameters (params.attack->load(),
                            params.decay->load(),
                            params.sustain->load(),
                            params.release->load());

        filterAdsr.setParameters (params.fAttack->load(),
                                  params.fDecay->load(),
                                  params.fSustain->load(),
                                  params.fRelease->load());
    }

    struct LfoCfg
    {
        int wave = 0, sync = 0, dest = 0;
        double rate = 1.0, amt = 0.0, fade = 0.0;
        bool poly = true;
    };

    VoiceParams params;
    Envelope adsr;
    Envelope filterAdsr;
    juce::Random random;

    double phase[kMaxUnison] {};
    double masterPhase[kMaxUnison] {};
    double syncDelta[kMaxUnison] {};
    double dt[kMaxUnison] {};
    float gainL[kMaxUnison] {};
    float gainR[kMaxUnison] {};
    float driftVal[kMaxUnison] {};
    float driftTarget[kMaxUnison] {};
    int driftTimer[kMaxUnison] {};

    LfoCfg lfo[kNumLfos];
    double lfoPhase[kNumLfos] {};
    double lfoHold[kNumLfos] {};
    double lfoRateOct[kNumLfos] {};
    double lfoAge = 0.0;
    double lfoPitch = 0.0, lfoCut = 0.0, lfoDetune = 0.0, lfoPw = 0.0;
    double lfoReso = 0.0, lfoSyncSemis = 0.0;
    double lfoWtPos = 0.0, lfoWtWarp = 0.0;
    double lfoOsc2WtPos = 0.0, lfoOsc2WtWarp = 0.0;
    float lfoVol = 1.0f;
    double bpm = 120.0;

    double pwNow = 0.5;
    double syncRatio = 1.0;
    double tuneOffset = 0.0;
    double targetNote = 60.0;
    double glideNote = 60.0;
    float bendSemitones = 0.0f;
    float level = 0.0f;

    double sL1 = 0.0, sL2 = 0.0, sR1 = 0.0, sR2 = 0.0;
    double g = 0.0, h = 1.0, k = 1.0;
    int coefCounter = 0;
    int noteId = 0;

    std::array<std::array<wavetable::WTOscillator, kMaxUnison>, kMaxOscLayers> wtOscs;
};
