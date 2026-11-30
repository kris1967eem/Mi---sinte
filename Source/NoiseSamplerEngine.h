#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>
#include "FilterResponseDisplay.h"

// Envolvente y Filtro SVF ligeros compartidos por Noise y Sampler
namespace ns_dsp
{
    class Env
    {
    public:
        void setSampleRate (double newRate)
        {
            if (newRate > 0.0)
            {
                sampleRate = newRate;
                recalc();
            }
        }

        void setParameters (float a, float d, float s, float r)
        {
            const float sLim = std::clamp (s, 0.0f, 1.0f);
            if (attack == a && decay == d && sustain == sLim && release == r)
                return;
            attack = a; decay = d; sustain = sLim; release = r;
            recalc();
        }

        void noteOn()  { state = State::attack; }
        void noteOff() { if (state != State::idle) state = State::release; }
        void reset()   { state = State::idle; level = 0.0f; }
        bool isActive() const noexcept { return state != State::idle; }

        float getNextSample() noexcept
        {
            switch (state)
            {
                case State::idle:
                    return 0.0f;
                case State::attack:
                    level += attackInc;
                    if (level >= 1.0f) { level = 1.0f; state = State::decay; }
                    break;
                case State::decay:
                    level = sustain + (level - sustain) * decayCoef;
                    if (std::abs (level - sustain) <= kSilence) { level = sustain; state = State::sustain; }
                    break;
                case State::sustain:
                    level += (sustain - level) * sustainSmooth;
                    break;
                case State::release:
                    level *= releaseCoef;
                    if (level <= kSilence) { level = 0.0f; state = State::idle; }
                    break;
            }
            return level;
        }

    private:
        enum class State { idle, attack, decay, sustain, release };
        static constexpr float kSilence = 0.0001f;

        void recalc()
        {
            const double lnSil = std::log ((double) kSilence);
            attackInc     = (float) (1.0 / ((double) std::max (attack, 0.0005f) * sampleRate));
            decayCoef     = (float) std::exp (lnSil / ((double) std::max (decay, 0.0005f) * sampleRate));
            releaseCoef   = (float) std::exp (lnSil / ((double) std::max (release, 0.0005f) * sampleRate));
            sustainSmooth = (float) (1.0 - std::exp (-1.0 / (0.005 * sampleRate)));
        }

        State state = State::idle;
        double sampleRate = 44100.0;
        float level = 0.0f;
        float attack = 0.01f, decay = 0.3f, sustain = 0.7f, release = 0.3f;
        float attackInc = 0.01f, decayCoef = 0.99f, releaseCoef = 0.99f, sustainSmooth = 0.01f;
    };

    struct SvfFilter
    {
        void reset() noexcept { sL1 = sL2 = sR1 = sR2 = 0.0; }

        void setCoeffs (double fc, double reso01, double sr) noexcept
        {
            const double r = std::clamp (reso01, 0.0, 1.0);
            k = 1.0 / (0.5 * std::pow (40.0, r));
            const double fLim = std::clamp (fc, 20.0, 0.45 * sr);
            g = std::tan (3.14159265358979323846 * fLim / sr);
            h = 1.0 / (1.0 + g * (g + k));
        }

        double processChannel (double x, int type, double& st1, double& st2) const noexcept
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

        double sL1 = 0.0, sL2 = 0.0, sR1 = 0.0, sR2 = 0.0;
        double g = 0.0, h = 1.0, k = 1.0;
    };
}

// ============================================================================
//  NoiseParams + NoiseEngine (White, Pink, Brown, Blue, Vinyl, Thor S&H)
//  con su propio Filtro, Filter Env y Amp Env. 0% CPU cuando esta en OFF.
// ============================================================================
struct NoiseParams
{
    std::atomic<float>* on     = nullptr;
    std::atomic<float>* vol    = nullptr;
    std::atomic<float>* type   = nullptr;
    std::atomic<float>* lp     = nullptr;
    std::atomic<float>* hp     = nullptr;
    std::atomic<float>* width  = nullptr;
    std::atomic<float>* rate   = nullptr;

    std::atomic<float>* ftype     = nullptr;
    std::atomic<float>* cutoff    = nullptr;
    std::atomic<float>* resonance = nullptr;
    std::atomic<float>* envamt    = nullptr;

    std::atomic<float>* attack  = nullptr;
    std::atomic<float>* decay   = nullptr;
    std::atomic<float>* sustain = nullptr;
    std::atomic<float>* release = nullptr;

    std::atomic<float>* fattack  = nullptr;
    std::atomic<float>* fdecay   = nullptr;
    std::atomic<float>* fsustain = nullptr;
    std::atomic<float>* frelease = nullptr;

    FilterDisplayState* dispFilter = nullptr;
};

class NoiseEngine
{
public:
    enum NoiseType { White = 0, Pink, Brown, Blue, Vinyl, SampleAndHold };

    void prepare (double sr)
    {
        if (sr > 0.0)
            sampleRate = sr;

        ampEnv.setSampleRate (sampleRate);
        filtEnv.setSampleRate (sampleRate);
        reset();
    }

    void reset()
    {
        ampEnv.reset();
        filtEnv.reset();
        svf.reset();
        heldNotes = 0;

        for (auto& c : ch)
            c = ChannelState();
        shPhase = 0.0;
        shValL = shValR = 0.0f;
    }

    void processMidi (const juce::MidiBuffer& midi, bool isOn) noexcept
    {
        for (const auto meta : midi)
        {
            const auto msg = meta.getMessage();
            if (msg.isNoteOn())
            {
                if (heldNotes == 0 && isOn)
                {
                    ampEnv.noteOn();
                    filtEnv.noteOn();
                }
                ++heldNotes;
            }
            else if (msg.isNoteOff())
            {
                heldNotes = std::max (0, heldNotes - 1);
                if (heldNotes == 0)
                {
                    ampEnv.noteOff();
                    filtEnv.noteOff();
                }
            }
            else if (msg.isAllNotesOff() || msg.isAllSoundOff())
            {
                heldNotes = 0;
                ampEnv.noteOff();
                filtEnv.noteOff();
            }
        }
    }

    void process (juce::AudioBuffer<float>& buffer, const NoiseParams& p) noexcept
    {
        const bool enabled = (p.on != nullptr) && (p.on->load (std::memory_order_relaxed) > 0.5f);
        if (! enabled)
        {
            ampEnv.reset();
            filtEnv.reset();
            svf.reset();
            return;
        }

        ampEnv.setParameters (p.attack->load(), p.decay->load(), p.sustain->load(), p.release->load());
        filtEnv.setParameters (p.fattack->load(), p.fdecay->load(), p.fsustain->load(), p.frelease->load());

        if (! ampEnv.isActive())
            return;

        const float vol = p.vol->load (std::memory_order_relaxed);
        const int n = buffer.getNumSamples();
        const int numCh = buffer.getNumChannels();
        if (n <= 0 || numCh < 1)
            return;

        const int type       = (int) p.type->load();
        const float lpHz     = p.lp->load();
        const float hpHz     = p.hp->load();
        const float width    = std::clamp (p.width->load(), 0.0f, 1.0f) * 1.4f;
        const float rateHz   = p.rate->load();
        const int ftype      = (int) p.ftype->load();
        const double cutBase = (double) p.cutoff->load();
        const double reso    = (double) p.resonance->load();
        const double envAmt  = (double) p.envamt->load();

        updateToneFilters (lpHz, hpHz);

        const double shInc = (double) std::clamp (rateHz, 20.0f, 20000.0f) / sampleRate;
        const float vinylProb = std::clamp ((rateHz - 20.0f) / 19980.0f, 0.01f, 1.0f) * 0.0035f;

        float* outL = buffer.getWritePointer (0);
        float* outR = (numCh > 1) ? buffer.getWritePointer (1) : nullptr;

        for (int i = 0; i < n; ++i)
        {
            const float env  = ampEnv.getNextSample();
            const float fenv = filtEnv.getNextSample();
            if (! ampEnv.isActive())
                break;

            if ((i & 15) == 0)
            {
                const double mod = std::pow (2.0, envAmt * 7.0 * (double) fenv);
                const double fc = std::clamp (cutBase * mod, 20.0, 0.45 * sampleRate);
                svf.setCoeffs (fc, reso, sampleRate);

                if (i == 0 && p.dispFilter != nullptr)
                {
                    p.dispFilter->cutoff.store ((float) fc, std::memory_order_relaxed);
                    p.dispFilter->reso.store ((float) reso, std::memory_order_relaxed);
                    p.dispFilter->writes.fetch_add (1, std::memory_order_relaxed);
                }
            }

            float l = 0.0f, r = 0.0f;
            const float wL = nextWhite (rngL);
            const float wR = nextWhite (rngR);

            switch (type)
            {
                case White:
                    l = wL * 0.55f;
                    r = wR * 0.55f;
                    break;
                case Pink:
                    l = nextPink (ch[0], wL) * 0.45f;
                    r = nextPink (ch[1], wR) * 0.45f;
                    break;
                case Brown:
                    ch[0].brown = (ch[0].brown + 0.035f * wL) / 1.035f;
                    ch[1].brown = (ch[1].brown + 0.035f * wR) / 1.035f;
                    l = ch[0].brown * 2.8f;
                    r = ch[1].brown * 2.8f;
                    break;
                case Blue:
                    l = (wL - ch[0].prevWhite) * 0.42f;
                    r = (wR - ch[1].prevWhite) * 0.42f;
                    ch[0].prevWhite = wL;
                    ch[1].prevWhite = wR;
                    break;
                case Vinyl:
                {
                    const float baseL = nextPink (ch[0], wL) * 0.12f;
                    const float baseR = nextPink (ch[1], wR) * 0.12f;
                    float popL = 0.0f, popR = 0.0f;
                    if ((nextWhite (rngL) * 0.5f + 0.5f) < vinylProb) popL = nextWhite (rngL) * 0.85f;
                    if ((nextWhite (rngR) * 0.5f + 0.5f) < vinylProb) popR = nextWhite (rngR) * 0.85f;
                    ch[0].crackle = ch[0].crackle * 0.82f + popL;
                    ch[1].crackle = ch[1].crackle * 0.82f + popR;
                    l = baseL + ch[0].crackle;
                    r = baseR + ch[1].crackle;
                    break;
                }
                case SampleAndHold:
                default:
                    shPhase += shInc;
                    if (shPhase >= 1.0)
                    {
                        shPhase -= std::floor (shPhase);
                        shValL = wL * 0.65f;
                        shValR = wR * 0.65f;
                    }
                    l = shValL;
                    r = shValR;
                    break;
            }

            const float mid  = 0.5f * (l + r);
            const float side = 0.5f * (l - r) * width;
            l = processToneFilters (ch[0], mid + side);
            r = processToneFilters (ch[1], mid - side);

            const float outLVal = (float) svf.processChannel ((double) l, ftype, svf.sL1, svf.sL2);
            const float outRVal = (float) svf.processChannel ((double) r, ftype, svf.sR1, svf.sR2);

            const float g = env * vol * 0.42f;
            outL[i] += outLVal * g;
            if (outR != nullptr)
                outR[i] += outRVal * g;
        }
    }

private:
    struct ChannelState
    {
        float b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;
        float brown = 0.0f, prevWhite = 0.0f, crackle = 0.0f;
        float lp1 = 0.0f, lp2 = 0.0f, hp1 = 0.0f, hp2 = 0.0f;
    };

    static float nextWhite (std::uint32_t& state) noexcept
    {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return (float) (std::int32_t) state * (1.0f / 2147483648.0f);
    }

    static float nextPink (ChannelState& s, float w) noexcept
    {
        s.b0 = 0.99886f * s.b0 + w * 0.0555179f;
        s.b1 = 0.99332f * s.b1 + w * 0.0750759f;
        s.b2 = 0.96900f * s.b2 + w * 0.1538520f;
        s.b3 = 0.86650f * s.b3 + w * 0.3104856f;
        s.b4 = 0.55000f * s.b4 + w * 0.5329522f;
        s.b5 = -0.7616f * s.b5 - w * 0.0168980f;
        const float pink = s.b0 + s.b1 + s.b2 + s.b3 + s.b4 + s.b5 + s.b6 + w * 0.5362f;
        s.b6 = w * 0.115926f;
        return pink * 0.18f;
    }

    void updateToneFilters (float lpHz, float hpHz) noexcept
    {
        const double fcLp = std::clamp ((double) lpHz, 60.0, 0.48 * sampleRate);
        const double gLp = std::tan (3.14159265358979 * fcLp / sampleRate);
        lpG = (float) (gLp / (1.0 + gLp));

        const double fcHp = std::clamp ((double) hpHz, 20.0, 0.45 * sampleRate);
        const double gHp = std::tan (3.14159265358979 * fcHp / sampleRate);
        hpG = (float) (gHp / (1.0 + gHp));
    }

    float processToneFilters (ChannelState& s, float x) const noexcept
    {
        float v = (x - s.lp1) * lpG;
        float y = v + s.lp1; s.lp1 = y + v;
        v = (y - s.lp2) * lpG;
        y = v + s.lp2; s.lp2 = y + v;

        float vh = (y - s.hp1) * hpG;
        float lp = vh + s.hp1; s.hp1 = lp + vh;
        float h1 = y - lp;

        vh = (h1 - s.hp2) * hpG;
        lp = vh + s.hp2; s.hp2 = lp + vh;
        return h1 - lp;
    }

    double sampleRate = 44100.0;
    ChannelState ch[2];
    ns_dsp::Env ampEnv, filtEnv;
    ns_dsp::SvfFilter svf;
    std::uint32_t rngL = 0x12345678u;
    std::uint32_t rngR = 0x9abcdef1u;
    double shPhase = 0.0;
    float shValL = 0.0f, shValR = 0.0f;
    float lpG = 0.9f, hpG = 0.01f;
    int heldNotes = 0;
};

// ============================================================================
//  SamplerData + SamplerLoader + SamplerVoiceEngine (ADSR + Filtro + Filter Env)
// ============================================================================
struct SamplerData
{
    static constexpr int kPeakBuckets = 256;

    std::vector<float> ch0;
    std::vector<float> ch1;
    int numChannels = 1;
    int numSamples = 0;
    double sampleRate = 44100.0;
    juce::String name;

    std::array<float, kPeakBuckets> peaksMin {};
    std::array<float, kPeakBuckets> peaksMax {};
};

class SamplerLoader
{
public:
    SamplerLoader() { formatManager.registerBasicFormats(); }

    std::shared_ptr<SamplerData> loadFromFile (const juce::File& file)
    {
        if (! file.existsAsFile())
            return nullptr;

        std::unique_ptr<juce::AudioFormatReader> reader (formatManager.createReaderFor (file));
        if (reader == nullptr || reader->lengthInSamples < 8 || reader->numChannels < 1)
            return nullptr;

        constexpr juce::int64 kMaxSamples = 48000 * 60;
        const int len = (int) juce::jmin (reader->lengthInSamples, kMaxSamples);
        const int ch  = (int) juce::jmin<unsigned int> (reader->numChannels, 2);

        juce::AudioBuffer<float> buf (ch, len);
        if (! reader->read (&buf, 0, len, 0, true, ch > 1))
            return nullptr;

        auto data = std::make_shared<SamplerData>();
        data->name = file.getFileNameWithoutExtension();
        data->sampleRate = reader->sampleRate > 0.0 ? reader->sampleRate : 44100.0;
        data->numChannels = ch;
        data->numSamples = len;

        data->ch0.assign (buf.getReadPointer (0), buf.getReadPointer (0) + len);
        if (ch > 1)
            data->ch1.assign (buf.getReadPointer (1), buf.getReadPointer (1) + len);

        for (int b = 0; b < SamplerData::kPeakBuckets; ++b)
        {
            const int iStart = (b * len) / SamplerData::kPeakBuckets;
            const int iEnd   = std::max (iStart + 1, ((b + 1) * len) / SamplerData::kPeakBuckets);
            float mn = 1.0f, mx = -1.0f;
            for (int i = iStart; i < iEnd && i < len; ++i)
            {
                float s = data->ch0[(size_t) i];
                if (ch > 1)
                    s = 0.5f * (s + data->ch1[(size_t) i]);
                mn = std::min (mn, s);
                mx = std::max (mx, s);
            }
            data->peaksMin[(size_t) b] = mn;
            data->peaksMax[(size_t) b] = mx;
        }

        return data;
    }

private:
    juce::AudioFormatManager formatManager;
};

struct SamplerParams
{
    std::atomic<float>* on        = nullptr;
    std::atomic<float>* vol       = nullptr;
    std::atomic<float>* oct       = nullptr;
    std::atomic<float>* semi      = nullptr;
    std::atomic<float>* fine      = nullptr;
    std::atomic<float>* start     = nullptr;
    std::atomic<float>* loopStart = nullptr;
    std::atomic<float>* loopEnd   = nullptr;
    std::atomic<float>* dirMode   = nullptr;
    std::atomic<float>* loopOn    = nullptr;
    std::atomic<float>* oneShot   = nullptr;

    std::atomic<float>* ftype     = nullptr;
    std::atomic<float>* cutoff    = nullptr;
    std::atomic<float>* resonance = nullptr;
    std::atomic<float>* envamt    = nullptr;

    std::atomic<float>* attack  = nullptr;
    std::atomic<float>* decay   = nullptr;
    std::atomic<float>* sustain = nullptr;
    std::atomic<float>* release = nullptr;

    std::atomic<float>* fattack  = nullptr;
    std::atomic<float>* fdecay   = nullptr;
    std::atomic<float>* fsustain = nullptr;
    std::atomic<float>* frelease = nullptr;

    std::shared_ptr<const SamplerData> data = nullptr;
    std::atomic<float>* dispPlayhead01 = nullptr;
    FilterDisplayState* dispFilter     = nullptr;
};

class SamplerVoiceEngine
{
public:
    void setSampleRate (double sr)
    {
        if (sr > 0.0)
        {
            hostSr = sr;
            ampEnv.setSampleRate (sr);
            filtEnv.setSampleRate (sr);
        }
    }

    void setData (std::shared_ptr<const SamplerData> newData) { data = std::move (newData); }

    void startNote (int midiNote, float velocity, const SamplerParams& p)
    {
        if (data == nullptr || data->numSamples < 8)
        {
            reset();
            return;
        }

        baseNote = midiNote;
        velGain = velocity * 0.45f;
        active = true;
        svf.reset();

        ampEnv.setParameters (p.attack->load(), p.decay->load(), p.sustain->load(), p.release->load());
        filtEnv.setParameters (p.fattack->load(), p.fdecay->load(), p.fsustain->load(), p.frelease->load());
        ampEnv.noteOn();
        filtEnv.noteOn();

        const double start01  = (p.start != nullptr)     ? (double) p.start->load() : 0.0;
        const double lStart01 = (p.loopStart != nullptr) ? (double) p.loopStart->load() : 0.0;
        const double lEnd01   = (p.loopEnd != nullptr)   ? (double) p.loopEnd->load() : 1.0;
        const int dir         = (p.dirMode != nullptr)   ? (int) p.dirMode->load() : 0;
        const bool isLoop     = (p.loopOn != nullptr)    && (p.loopOn->load() > 0.5f);

        const double maxIdx = (double) (data->numSamples - 1);
        const double sIdx = std::clamp (start01, 0.0, 0.98) * maxIdx;
        const double eIdx = isLoop ? (std::clamp (std::max (lEnd01, lStart01 + 0.01), 0.01, 1.0) * maxIdx) : maxIdx;

        if (dir == 1)
        {
            pos = eIdx;
            movingForward = false;
        }
        else
        {
            pos = sIdx;
            movingForward = true;
        }
    }

    void noteOff (bool allowTailOff, const SamplerParams& p)
    {
        if (! active)
            return;

        const bool oneShot = (p.oneShot != nullptr) && (p.oneShot->load() > 0.5f);
        if (oneShot && allowTailOff)
            return;

        if (allowTailOff)
        {
            ampEnv.noteOff();
            filtEnv.noteOff();
        }
        else
        {
            reset();
        }
    }

    void reset()
    {
        active = false;
        ampEnv.reset();
        filtEnv.reset();
        svf.reset();
    }

    bool isActive() const noexcept { return active && ampEnv.isActive(); }

    void renderChunk (const SamplerParams& p, juce::AudioBuffer<float>& out,
                      int startPos, int chunk, bool publishDisplays) noexcept
    {
        if (! isActive() || data == nullptr || data->numSamples < 8)
        {
            reset();
            return;
        }

        const bool isOn = (p.on != nullptr) && (p.on->load (std::memory_order_relaxed) > 0.5f);
        if (! isOn)
        {
            reset();
            return;
        }

        ampEnv.setParameters (p.attack->load(), p.decay->load(), p.sustain->load(), p.release->load());
        filtEnv.setParameters (p.fattack->load(), p.fdecay->load(), p.fsustain->load(), p.frelease->load());

        const float vol      = p.vol->load (std::memory_order_relaxed);
        const double oct     = (double) p.oct->load();
        const double semi    = (double) p.semi->load();
        const double fine    = (double) p.fine->load();
        const int dir        = (int) p.dirMode->load();
        const bool loopOn    = p.loopOn->load() > 0.5f;
        const bool oneShot   = p.oneShot->load() > 0.5f;

        const int ftype      = (int) p.ftype->load();
        const double cutBase = (double) p.cutoff->load();
        const double reso    = (double) p.resonance->load();
        const double envAmt  = (double) p.envamt->load();

        const double maxIdx = (double) (data->numSamples - 1);
        const double sIdx   = std::clamp ((double) p.start->load(), 0.0, 0.98) * maxIdx;
        double lStart       = std::clamp ((double) p.loopStart->load(), 0.0, 0.98) * maxIdx;
        double lEnd         = std::clamp ((double) p.loopEnd->load(), 0.02, 1.0) * maxIdx;
        if (lEnd < lStart + 64.0)
            lEnd = std::min (maxIdx, lStart + 64.0);

        const double semis = ((double) baseNote - 60.0) + oct * 12.0 + semi + fine / 100.0;
        const double inc = std::exp2 (semis / 12.0) * (data->sampleRate / hostSr);

        const float* src0 = data->ch0.data();
        const float* src1 = (data->numChannels > 1) ? data->ch1.data() : src0;
        float* outL = out.getWritePointer (0);
        float* outR = (out.getNumChannels() > 1) ? out.getWritePointer (1) : nullptr;

        for (int i = 0; i < chunk; ++i)
        {
            const float env  = ampEnv.getNextSample();
            const float fenv = filtEnv.getNextSample();
            if (! ampEnv.isActive())
            {
                reset();
                break;
            }

            if (i == 0)
            {
                const double mod = std::pow (2.0, envAmt * 7.0 * (double) fenv);
                const double fc = std::clamp (cutBase * mod, 20.0, 0.45 * hostSr);
                svf.setCoeffs (fc, reso, hostSr);

                if (publishDisplays && p.dispFilter != nullptr)
                {
                    p.dispFilter->cutoff.store ((float) fc, std::memory_order_relaxed);
                    p.dispFilter->reso.store ((float) reso, std::memory_order_relaxed);
                    p.dispFilter->writes.fetch_add (1, std::memory_order_relaxed);
                }
            }

            const int i0 = std::clamp ((int) pos, 0, data->numSamples - 1);
            const int i1 = std::min (i0 + 1, data->numSamples - 1);
            const float fr = (float) (pos - (double) i0);

            const float sL = src0[i0] + (src0[i1] - src0[i0]) * fr;
            const float sR = src1[i0] + (src1[i1] - src1[i0]) * fr;

            const float fL = (float) svf.processChannel ((double) sL, ftype, svf.sL1, svf.sL2);
            const float fR = (float) svf.processChannel ((double) sR, ftype, svf.sR1, svf.sR2);

            const float g = env * velGain * vol;
            outL[startPos + i] += fL * g;
            if (outR != nullptr)
                outR[startPos + i] += fR * g;

            if (dir == 1)
            {
                pos -= inc;
                if (loopOn && ! oneShot)
                {
                    if (pos < lStart)
                        pos = lEnd - std::fmod (lStart - pos, std::max (1.0, lEnd - lStart));
                }
                else if (pos <= sIdx)
                {
                    reset();
                    break;
                }
            }
            else if (dir == 2)
            {
                const double boundMin = (loopOn && ! oneShot) ? lStart : sIdx;
                const double boundMax = (loopOn && ! oneShot) ? lEnd   : maxIdx;

                if (movingForward)
                {
                    pos += inc;
                    if (pos >= boundMax)
                    {
                        pos = boundMax - (pos - boundMax);
                        movingForward = false;
                    }
                }
                else
                {
                    pos -= inc;
                    if (pos <= boundMin)
                    {
                        if (loopOn && ! oneShot)
                        {
                            pos = boundMin + (boundMin - pos);
                            movingForward = true;
                        }
                        else
                        {
                            reset();
                            break;
                        }
                    }
                }
            }
            else
            {
                pos += inc;
                if (loopOn && ! oneShot)
                {
                    if (pos >= lEnd)
                        pos = lStart + std::fmod (pos - lStart, std::max (1.0, lEnd - lStart));
                }
                else if (pos >= maxIdx)
                {
                    reset();
                    break;
                }
            }
        }

        if (publishDisplays && p.dispPlayhead01 != nullptr)
            p.dispPlayhead01->store (active ? (float) (pos / maxIdx) : -1.0f, std::memory_order_relaxed);
    }

private:
    std::shared_ptr<const SamplerData> data;
    double hostSr = 44100.0;
    double pos = 0.0;
    int baseNote = 60;
    float velGain = 0.0f;
    ns_dsp::Env ampEnv, filtEnv;
    ns_dsp::SvfFilter svf;
    bool active = false;
    bool movingForward = true;
};
