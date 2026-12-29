#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>
#include "CreativeFilter.h"
#include "FilterResponseDisplay.h"
#include "signalsmith-stretch.h"

namespace ns_dsp
{
    constexpr double kPi = 3.14159265358979323846;

    inline float raisedCosine01 (float t) noexcept
    {
        const float x = std::clamp (t, 0.0f, 1.0f);
        return 0.5f * (1.0f - std::cos (static_cast<float> (kPi) * x));
    }

    inline float dbToGainClamped (float db) noexcept
    {
        const float clamped = std::clamp (db, -12.0f, 24.0f);
        return std::pow (10.0f, clamped * 0.05f);
    }

    inline float softLimitPeak (float x, float thresh = 1.15f) noexcept
    {
        const float ax = std::abs (x);
        if (ax <= thresh)
            return x;
        constexpr float kHeadroom = 0.45f;
        const float excess = (ax - thresh) / kHeadroom;
        const float limited = thresh + kHeadroom * std::tanh (excess);
        return (x >= 0.0f) ? limited : -limited;
    }

    inline float hermite4 (float xm1, float x0, float x1, float x2, float t) noexcept
    {
        const float c0 = x0;
        const float c1 = 0.5f * (x1 - xm1);
        const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
        const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
        return ((c3 * t + c2) * t + c1) * t + c0;
    }

    inline void readSampleHQ (double idx, double inc, const float* src0, const float* src1,
                              int numSamples, float& outL, float& outR) noexcept
    {
        if (numSamples <= 0)
        {
            outL = 0.0f;
            outR = 0.0f;
            return;
        }

        const int maxIdx = numSamples - 1;
        const double clamped = std::clamp (idx, 0.0, static_cast<double> (maxIdx));
        const int i0 = static_cast<int> (std::floor (clamped));
        const double frac = clamped - static_cast<double> (i0);

        if (inc <= 1.05)
        {
            const int im1 = std::max (0, i0 - 1);
            const int i1  = std::min (maxIdx, i0 + 1);
            const int i2  = std::min (maxIdx, i0 + 2);
            const float t = static_cast<float> (frac);
            outL = hermite4 (src0[im1], src0[i0], src0[i1], src0[i2], t);
            outR = hermite4 (src1[im1], src1[i0], src1[i1], src1[i2], t);
            return;
        }

        // Windowed-sinc (Blackman) anti-aliasing cuando se reproduce mas rapido (inc > 1.05)
        const double effInc = std::min (inc, 8.0);
        const double cutoff = std::clamp (0.45 / effInc, 0.04, 0.45);
        const int halfWidth = std::clamp (static_cast<int> (std::ceil (2.5 * std::min (effInc, 4.0))), 4, 10);
        const double span = static_cast<double> (halfWidth) + 0.5;

        double accL = 0.0;
        double accR = 0.0;
        double wSum = 0.0;

        for (int k = -halfWidth; k <= halfWidth; ++k)
        {
            const int sIdx = std::clamp (i0 + k, 0, maxIdx);
            const double d = static_cast<double> (k) - frac;
            const double ad = std::abs (d);
            if (ad >= span)
                continue;

            const double norm = (d / span + 1.0) * 0.5; // [0..1]
            const double win = 0.42 - 0.5 * std::cos (2.0 * kPi * norm)
                               + 0.08 * std::cos (4.0 * kPi * norm);

            const double x = 2.0 * cutoff * d;
            const double sinc = (std::abs (x) < 1.0e-6) ? 1.0
                                                        : (std::sin (kPi * x) / (kPi * x));
            const double w = sinc * win;

            accL += static_cast<double> (src0[sIdx]) * w;
            accR += static_cast<double> (src1[sIdx]) * w;
            wSum += w;
        }

        if (wSum > 1.0e-6)
        {
            const double inv = 1.0 / wSum;
            outL = static_cast<float> (accL * inv);
            outR = static_cast<float> (accR * inv);
        }
        else
        {
            outL = src0[i0];
            outR = src1[i0];
        }
    }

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
            const double lnSil = std::log (static_cast<double> (kSilence));
            attackInc     = static_cast<float> (1.0 / (static_cast<double> (std::max (attack, 0.0005f)) * sampleRate));
            decayCoef     = static_cast<float> (std::exp (lnSil / (static_cast<double> (std::max (decay, 0.0005f)) * sampleRate)));
            releaseCoef   = static_cast<float> (std::exp (lnSil / (static_cast<double> (std::max (release, 0.0005f)) * sampleRate)));
            sustainSmooth = static_cast<float> (1.0 - std::exp (-1.0 / (0.005 * sampleRate)));
        }

        State state = State::idle;
        double sampleRate = 44100.0;
        float level = 0.0f;
        float attack = 0.01f, decay = 0.3f, sustain = 0.7f, release = 0.3f;
        float attackInc = 0.01f, decayCoef = 0.99f, releaseCoef = 0.99f, sustainSmooth = 0.01f;
    };

    inline void computeStereoPanMatrix (float pan, float& gLL, float& gLR, float& gRL, float& gRR) noexcept
    {
        const float p = std::clamp (pan, -1.0f, 1.0f);
        const float angle = (p + 1.0f) * 0.7853981633974483f; // (p + 1) * pi / 4
        constexpr float kSqrt2 = 1.4142135623730951f;
        const float cL = std::cos (angle) * kSqrt2;
        const float cR = std::sin (angle) * kSqrt2;

        if (p <= 0.0f)
        {
            gRR = cR;
            gRL = 0.0f;
            gLR = 0.7071067811865475f * (1.0f - cR);
            gLL = cL - gLR;
        }
        else
        {
            gLL = cL;
            gLR = 0.0f;
            gRL = 0.7071067811865475f * (1.0f - cL);
            gRR = cR - gRL;
        }
    }
}

struct NoiseParams
{
    std::atomic<float>* on     = nullptr;
    std::atomic<float>* vol    = nullptr;
    std::atomic<float>* pan    = nullptr;
    std::atomic<float>* type   = nullptr;
    std::atomic<float>* lp     = nullptr;
    std::atomic<float>* hp     = nullptr;
    std::atomic<float>* width  = nullptr;
    std::atomic<float>* rate   = nullptr;

    std::atomic<float>* ftype     = nullptr;
    std::atomic<float>* cutoff    = nullptr;
    std::atomic<float>* resonance = nullptr;
    std::atomic<float>* envamt    = nullptr;
    std::atomic<float>* keytrack  = nullptr;
    std::atomic<float>* drive     = nullptr;
    std::atomic<float>* morph     = nullptr;
    custom_filter::CustomFilterStore* customStore = nullptr;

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
        filter.prepare (sampleRate);
        reset();
    }

    void reset()
    {
        ampEnv.reset();
        filtEnv.reset();
        filter.reset();
        heldNotes = 0;
        lastMidiNote = 60;

        for (auto& c : ch)
            c = ChannelState();
        shPhase = 0.0;
        shValL = shValR = 0.0f;
        panInitialized = false;
        panSmooth = 0.0f;
        panGLL = 1.0f; panGLR = 0.0f; panGRL = 0.0f; panGRR = 1.0f;
    }

    void processMidi (const juce::MidiBuffer& midi, bool isOn) noexcept
    {
        for (const auto meta : midi)
        {
            const auto msg = meta.getMessage();
            if (msg.isNoteOn())
            {
                lastMidiNote = msg.getNoteNumber();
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
            filter.reset();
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

        const float targetPan = (p.pan != nullptr) ? p.pan->load (std::memory_order_relaxed) : 0.0f;
        if (! panInitialized)
        {
            panSmooth = targetPan;
            ns_dsp::computeStereoPanMatrix (panSmooth, panGLL, panGLR, panGRL, panGRR);
            panInitialized = true;
        }
        const float panStepAlpha = 1.0f - std::exp (-16.0f / (0.012f * static_cast<float> (sampleRate)));

        const int type        = static_cast<int> (p.type->load());
        const float lpHz      = p.lp->load();
        const float hpHz      = p.hp->load();
        const float width     = std::clamp (p.width->load(), 0.0f, 1.0f) * 1.4f;
        const float rateHz    = p.rate->load();
        const int ftype       = static_cast<int> (p.ftype->load());
        const double cutBase  = static_cast<double> (p.cutoff->load());
        const double reso     = static_cast<double> (p.resonance->load());
        const double envAmt   = static_cast<double> (p.envamt->load());
        const double keyTrack = (p.keytrack != nullptr) ? static_cast<double> (p.keytrack->load (std::memory_order_relaxed)) : 0.0;
        const double driveDb  = (p.drive != nullptr)    ? static_cast<double> (p.drive->load (std::memory_order_relaxed))    : 0.0;
        filter.setDrive (driveDb);

        updateToneFilters (lpHz, hpHz);

        const double shInc = static_cast<double> (std::clamp (rateHz, 20.0f, 20000.0f)) / sampleRate;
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
                const double mod = std::pow (2.0, envAmt * 7.0 * static_cast<double> (fenv));
                const double keyOctaves = ((static_cast<double> (lastMidiNote) - 60.0) / 12.0) * keyTrack;
                const double fc = std::clamp (cutBase * mod * std::exp2 (keyOctaves), 20.0, 0.45 * sampleRate);
                filter.setCustomStore (p.customStore);
                const double morphVal = (p.morph != nullptr) ? static_cast<double> (p.morph->load (std::memory_order_relaxed)) : 0.0;
                filter.setCustomMorph (morphVal);
                filter.setParams (ftype, fc, reso);

                if (i == 0 && p.dispFilter != nullptr)
                {
                    p.dispFilter->cutoff.store (static_cast<float> (fc), std::memory_order_relaxed);
                    p.dispFilter->reso.store (static_cast<float> (reso), std::memory_order_relaxed);
                    p.dispFilter->morph.store (static_cast<float> (morphVal), std::memory_order_relaxed);
                    p.dispFilter->writes.fetch_add (1, std::memory_order_relaxed);
                }

                if (std::abs (targetPan - panSmooth) > 1.0e-4f)
                {
                    panSmooth += (targetPan - panSmooth) * panStepAlpha;
                    if (std::abs (targetPan - panSmooth) < 1.0e-4f)
                        panSmooth = targetPan;
                    ns_dsp::computeStereoPanMatrix (panSmooth, panGLL, panGLR, panGRL, panGRR);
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

            float outLVal = 0.0f, outRVal = 0.0f;
            filter.processStereo (static_cast<double> (l), static_cast<double> (r), outLVal, outRVal);

            const float panL = panGLL * outLVal + panGLR * outRVal;
            const float panR = panGRL * outLVal + panGRR * outRVal;
            const float g = env * vol * 0.42f;
            outL[i] += panL * g;
            if (outR != nullptr)
                outR[i] += panR * g;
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
        return static_cast<float> (static_cast<std::int32_t> (state)) * (1.0f / 2147483648.0f);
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
        const double fcLp = std::clamp (static_cast<double> (lpHz), 60.0, 0.48 * sampleRate);
        const double gLp = std::tan (ns_dsp::kPi * fcLp / sampleRate);
        lpG = static_cast<float> (gLp / (1.0 + gLp));

        const double fcHp = std::clamp (static_cast<double> (hpHz), 20.0, 0.45 * sampleRate);
        const double gHp = std::tan (ns_dsp::kPi * fcHp / sampleRate);
        hpG = static_cast<float> (gHp / (1.0 + gHp));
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
    CreativeFilter filter;
    std::uint32_t rngL = 0x12345678u;
    std::uint32_t rngR = 0x9abcdef1u;
    double shPhase = 0.0;
    float shValL = 0.0f, shValR = 0.0f;
    float lpG = 0.9f, hpG = 0.01f;
    int heldNotes = 0;
    int lastMidiNote = 60;
    bool panInitialized = false;
    float panSmooth = 0.0f;
    float panGLL = 1.0f, panGLR = 0.0f, panGRL = 0.0f, panGRR = 1.0f;
};

struct TransientCandidate
{
    float pos01 = 0.0f;
    float strength = 0.0f;
};

struct SamplerData
{
    static constexpr int kPeakBuckets = 256;

    std::vector<float> ch0;
    std::vector<float> ch1;
    int numChannels = 1;
    int numSamples = 0;
    double sampleRate = 44100.0;
    juce::String name;

    // Analisis de tempo y duracion para el modo WARP y la rejilla visual
    float detectedBpm = 0.0f;
    int detectedBeats = 0;
    double lengthSec = 0.0;

    // Transitorios precalculados fuera del hilo de audio para el modo SLICER
    std::vector<TransientCandidate> transients;

    std::array<float, kPeakBuckets> peaksMin {};
    std::array<float, kPeakBuckets> peaksMax {};
};

struct SliceMeta
{
    float tuneSemis = 0.0f; // -12..+12 semitonos enteros
    float pan       = 0.0f; // -1.0 (L100) .. +1.0 (R100)
};

struct SliceTable
{
    static constexpr int kMinSlices  = 2;
    static constexpr int kMaxSlices  = 64;
    static constexpr int kMaxMarkers = kMaxSlices + 1;

    // Marcadores normalizados [0.0..1.0], estrictamente crecientes: markers[0]=0, markers[count]=1
    std::array<float, kMaxMarkers> markers {};
    std::array<SliceMeta, kMaxSlices> meta {};
    int count = 0;
    bool isCustom = false;

    bool hasCustomMeta() const noexcept
    {
        const int n = std::clamp (count, 0, kMaxSlices);
        for (int i = 0; i < n; ++i)
        {
            if (std::abs (meta[static_cast<size_t> (i)].tuneSemis) > 1.0e-4f
                || std::abs (meta[static_cast<size_t> (i)].pan) > 1.0e-4f)
                return true;
        }
        return false;
    }
};

// Cola lock-free de audicion (UI -> hilo de audio)
class SliceAuditionQueue
{
public:
    void requestSlice (int sliceIdx) const noexcept
    {
        pending.store (std::max (0, sliceIdx), std::memory_order_release);
    }

    void requestStop() const noexcept
    {
        pending.store (-2, std::memory_order_release);
    }

    // Devuelve >= 0 para reproducir slice, -2 para parar, -1 si no hay peticion pendiente
    int consume() const noexcept
    {
        return pending.exchange (-1, std::memory_order_acq_rel);
    }

    void clear() const noexcept
    {
        pending.store (-1, std::memory_order_relaxed);
    }

private:
    mutable std::atomic<int> pending { -1 };
};

// Publicador lock-free para cortes del Slicer (patron inmutable + reclaim desde timer UI)
class SliceSlot
{
public:
    SliceSlot() = default;
    ~SliceSlot()
    {
        delete active.exchange (nullptr, std::memory_order_relaxed);
        const juce::ScopedLock sl (gcLock);
        for (auto& item : gcQueue)
            delete item.ptr;
        gcQueue.clear();
    }

    SliceSlot (const SliceSlot&) = delete;
    SliceSlot& operator= (const SliceSlot&) = delete;

    // Solo desde UI / carga (nunca desde el hilo de audio)
    void publish (std::unique_ptr<const SliceTable> next)
    {
        const SliceTable* raw = next.release();
        const juce::ScopedLock sl (gcLock);
        const SliceTable* old = active.exchange (raw, std::memory_order_release);
        if (old != nullptr)
            gcQueue.push_back ({ old, 0 });
    }

    // Seguro y wait-free en el hilo de audio (cero locks, cero allocations)
    const SliceTable* load() const noexcept
    {
        return active.load (std::memory_order_acquire);
    }

    bool copyCurrent (SliceTable& out) const noexcept
    {
        const SliceTable* cur = active.load (std::memory_order_acquire);
        if (cur == nullptr || cur->count < SliceTable::kMinSlices)
            return false;
        out = *cur;
        return true;
    }

    // Llamar periodicamente desde timerCallback() de la UI
    void reclaim()
    {
        const juce::ScopedLock sl (gcLock);
        for (auto it = gcQueue.begin(); it != gcQueue.end();)
        {
            ++it->age;
            if (it->age >= 6)
            {
                delete it->ptr;
                it = gcQueue.erase (it);
            }
            else
            {
                ++it;
            }
        }
    }

    mutable SliceAuditionQueue audition;
    mutable std::atomic<int> selectedSlice { -1 };
    mutable std::atomic<bool> snapZeroCrossing { true };
    mutable std::atomic<int> pitchMode { 0 }; // 0 = STRETCH, 1 = LOCK, 2 = REPITCH
    mutable std::atomic<float> auditionPlayhead01 { -1.0f };
    mutable std::atomic<int> auditionActiveSlice { -1 };
    mutable std::atomic<uint32_t> lastNoteSeq { 0u };
    mutable std::atomic<float> sampleGainDb { 0.0f };

private:
    struct RetiredItem
    {
        const SliceTable* ptr = nullptr;
        int age = 0;
    };

    std::atomic<const SliceTable*> active { nullptr };
    juce::CriticalSection gcLock;
    std::vector<RetiredItem> gcQueue;
};

namespace slicer
{
    inline juce::String noteNameFromMidi (int midiNote)
    {
        static const char* const kNames[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        const int clamped = std::clamp (midiNote, 0, 127);
        const int oct = (clamped / 12) - 2; // Convencion interna: MIDI 60 = C3
        return juce::String (kNames[clamped % 12]) + juce::String (oct);
    }

    inline juce::String formatTuneShort (float semis)
    {
        const int st = static_cast<int> (std::round (std::clamp (semis, -12.0f, 12.0f)));
        if (st == 0)
            return "0";
        return (st > 0 ? "+" : "") + juce::String (st);
    }

    inline juce::String formatTuneLabel (float semis)
    {
        const int st = static_cast<int> (std::round (std::clamp (semis, -12.0f, 12.0f)));
        if (st == 0)
            return "0 st";
        return (st > 0 ? "+" : "") + juce::String (st) + " st";
    }

    inline juce::String formatPanShort (float pan)
    {
        const int pct = static_cast<int> (std::round (std::clamp (pan, -1.0f, 1.0f) * 100.0f));
        if (pct == 0)
            return "C";
        return (pct < 0 ? "L" : "R") + juce::String (std::abs (pct));
    }

    inline juce::String formatPanLabel (float pan)
    {
        const int pct = static_cast<int> (std::round (std::clamp (pan, -1.0f, 1.0f) * 100.0f));
        if (pct == 0)
            return "C";
        return (pct < 0 ? "L" : "R") + juce::String (std::abs (pct));
    }

    inline juce::String pitchModeName (int mode)
    {
        switch (std::clamp (mode, 0, 2))
        {
            case 1:  return "LOCK";
            case 2:  return "REPITCH";
            default: return "STRETCH";
        }
    }

    inline float minGapNormalized (const SamplerData* data, int sliceCount) noexcept
    {
        const int n = std::clamp (sliceCount, SliceTable::kMinSlices, SliceTable::kMaxSlices);
        const float maxAllowed = 0.42f / static_cast<float> (n);
        if (data == nullptr || data->lengthSec <= 0.05)
            return std::min (maxAllowed, 0.004f);
        const float twentyFiveMs = static_cast<float> (0.025 / data->lengthSec);
        return std::clamp (twentyFiveMs, 0.001f, maxAllowed);
    }

    inline float snapToZeroCrossing (const SamplerData* data, float pos01, float maxDelta01 = 0.008f) noexcept
    {
        if (data == nullptr || data->numSamples < 16)
            return std::clamp (pos01, 0.0001f, 0.9999f);

        const int len = data->numSamples;
        const int center = std::clamp (static_cast<int> (std::round (pos01 * static_cast<float> (len - 1))), 1, len - 2);
        const int searchByMs = std::max (8, static_cast<int> (std::round (data->sampleRate * 0.006))); // +/-6 ms
        const int searchByNorm = std::max (8, static_cast<int> (std::round (maxDelta01 * static_cast<float> (len - 1))));
        const int radius = std::min (searchByMs, searchByNorm);

        const int lo = std::max (1, center - radius);
        const int hi = std::min (len - 2, center + radius);

        const float* c0 = data->ch0.data();
        const float* c1 = (data->numChannels > 1) ? data->ch1.data() : nullptr;

        auto sampleAt = [c0, c1] (int idx) noexcept -> float
        {
            return (c1 != nullptr) ? 0.5f * (c0[idx] + c1[idx]) : c0[idx];
        };

        int bestIdx = center;
        float bestScore = 1.0e9f;

        for (int i = lo; i <= hi; ++i)
        {
            const float prev = sampleAt (i - 1);
            const float cur  = sampleAt (i);
            const bool crosses = (prev <= 0.0f && cur >= 0.0f) || (prev >= 0.0f && cur <= 0.0f);
            if (! crosses)
                continue;

            const float dist = static_cast<float> (std::abs (i - center)) / static_cast<float> (std::max (1, radius));
            const float amp  = std::abs (cur);
            const float score = dist * 0.65f + amp * 2.0f;
            if (score < bestScore)
            {
                bestScore = score;
                bestIdx = i;
            }
        }

        return std::clamp (static_cast<float> (bestIdx) / static_cast<float> (len - 1), 0.0001f, 0.9999f);
    }

    inline void analyzeTransients (SamplerData& data)
    {
        data.transients.clear();
        const int len = data.numSamples;
        if (len < 128 || data.sampleRate <= 0.0)
            return;

        const double sr = data.sampleRate;
        const int hop = std::max (32, static_cast<int> (std::round (sr * 0.0025))); // ~2.5 ms
        const int win = std::max (hop * 2, static_cast<int> (std::round (sr * 0.005))); // ~5 ms
        const int numFrames = (len - win) / hop;
        if (numFrames < 4)
            return;

        const float* c0 = data.ch0.data();
        const float* c1 = (data.numChannels > 1) ? data.ch1.data() : nullptr;

        std::vector<float> env (static_cast<size_t> (numFrames), 0.0f);
        std::vector<float> flux (static_cast<size_t> (numFrames), 0.0f);

        float prevVal = 0.0f;
        float slowEnv = 0.0f;
        float maxFlux = 0.0f;
        double sumFlux = 0.0;
        double sumFluxSq = 0.0;

        for (int f = 0; f < numFrames; ++f)
        {
            const int start = f * hop;
            double e = 0.0;
            double hf = 0.0;
            for (int i = 0; i < win; ++i)
            {
                const int idx = start + i;
                float s = c0[idx];
                if (c1 != nullptr)
                    s = 0.5f * (s + c1[idx]);
                e += static_cast<double> (s * s);
                const float d = s - prevVal;
                hf += static_cast<double> (d * d);
                prevVal = s;
            }
            const float rms = static_cast<float> (std::sqrt ((e + 0.35 * hf) / static_cast<double> (win)));
            env[static_cast<size_t> (f)] = rms;

            const float prevE = (f > 0) ? env[static_cast<size_t> (f - 1)] : 0.0f;
            slowEnv = slowEnv * 0.90f + rms * 0.10f;
            const float diff = std::max (0.0f, rms - prevE);
            const float rise = std::max (0.0f, rms - slowEnv * 1.15f);
            const float onset = diff + 0.5f * rise;

            flux[static_cast<size_t> (f)] = onset;
            maxFlux = std::max (maxFlux, onset);
            sumFlux += static_cast<double> (onset);
            sumFluxSq += static_cast<double> (onset * onset);
        }

        if (maxFlux <= 1.0e-5f)
            return;

        const double mean = sumFlux / static_cast<double> (numFrames);
        const double var  = std::max (0.0, (sumFluxSq / static_cast<double> (numFrames)) - (mean * mean));
        const float thresh = std::max (maxFlux * 0.03f, static_cast<float> (mean + 0.30 * std::sqrt (var)));
        const int minSpacingFrames = std::max (2, static_cast<int> (std::round (0.025 * sr / static_cast<double> (hop))));

        std::vector<TransientCandidate> picked;
        picked.reserve (128);

        for (int f = 1; f < numFrames - 1; ++f)
        {
            const float v = flux[static_cast<size_t> (f)];
            if (v < thresh)
                continue;
            if (v < flux[static_cast<size_t> (f - 1)] || v < flux[static_cast<size_t> (f + 1)])
                continue;

            int refine = f;
            const int lookBack = std::min (f, 2);
            for (int b = 1; b <= lookBack; ++b)
            {
                if (env[static_cast<size_t> (f - b)] < env[static_cast<size_t> (refine)] * 0.55f)
                    refine = f - b;
            }

            const int sampleIdx = std::clamp (refine * hop, 1, len - 2);
            float pos01 = static_cast<float> (sampleIdx) / static_cast<float> (len - 1);
            pos01 = snapToZeroCrossing (&data, pos01, 0.004f);

            if (! picked.empty())
            {
                const int prevFrame = static_cast<int> (picked.back().pos01 * static_cast<float> (numFrames));
                if (refine - prevFrame < minSpacingFrames)
                {
                    if (v > picked.back().strength)
                    {
                        picked.back().pos01 = pos01;
                        picked.back().strength = v;
                    }
                    continue;
                }
            }

            picked.push_back ({ pos01, v });
        }

        std::sort (picked.begin(), picked.end(),
                   [] (const TransientCandidate& a, const TransientCandidate& b) { return a.strength > b.strength; });
        if (picked.size() > 128)
            picked.resize (128);

        data.transients = std::move (picked);
    }

    inline std::unique_ptr<SliceTable> buildSlices (const SamplerData* data, int targetCount)
    {
        auto table = std::make_unique<SliceTable>();
        const int count = std::clamp (targetCount, SliceTable::kMinSlices, SliceTable::kMaxSlices);
        table->count = count;
        table->isCustom = false;
        table->meta.fill ({ 0.0f, 0.0f });

        const int internalNeeded = count - 1;
        const float minGap = minGapNormalized (data, count);

        std::vector<float> internal;
        internal.reserve (static_cast<size_t> (internalNeeded));

        if (data != nullptr && ! data->transients.empty())
        {
            for (const auto& cand : data->transients)
            {
                if (static_cast<int> (internal.size()) >= internalNeeded)
                    break;
                if (cand.pos01 <= minGap || cand.pos01 >= 1.0f - minGap)
                    continue;

                bool tooClose = false;
                for (float existing : internal)
                {
                    if (std::abs (cand.pos01 - existing) < minGap)
                    {
                        tooClose = true;
                        break;
                    }
                }
                if (! tooClose)
                    internal.push_back (cand.pos01);
            }
        }

        std::sort (internal.begin(), internal.end());

        while (static_cast<int> (internal.size()) < internalNeeded)
        {
            float bestSpan = -1.0f;
            float bestLeft = 0.0f;
            float bestRight = 1.0f;

            float prev = 0.0f;
            for (size_t i = 0; i <= internal.size(); ++i)
            {
                const float next = (i < internal.size()) ? internal[i] : 1.0f;
                const float span = next - prev;
                if (span > bestSpan)
                {
                    bestSpan = span;
                    bestLeft = prev;
                    bestRight = next;
                }
                prev = next;
            }

            if (bestSpan <= 1.0e-5f)
                break;

            float mid = 0.5f * (bestLeft + bestRight);
            if (data != nullptr)
                mid = std::clamp (snapToZeroCrossing (data, mid, 0.004f), bestLeft + 1.0e-4f, bestRight - 1.0e-4f);
            internal.push_back (mid);
            std::sort (internal.begin(), internal.end());
        }

        table->markers[0] = 0.0f;
        for (int i = 0; i < internalNeeded; ++i)
        {
            const float fallback = static_cast<float> (i + 1) / static_cast<float> (count);
            float m = (i < static_cast<int> (internal.size())) ? internal[static_cast<size_t> (i)] : fallback;
            m = std::clamp (m, table->markers[static_cast<size_t> (i)] + 1.0e-4f, 0.9999f);
            table->markers[static_cast<size_t> (i + 1)] = m;
        }
        table->markers[static_cast<size_t> (count)] = 1.0f;

        for (int i = count - 1; i >= 1; --i)
        {
            const float maxM = table->markers[static_cast<size_t> (i + 1)] - 1.0e-4f;
            if (table->markers[static_cast<size_t> (i)] > maxM)
                table->markers[static_cast<size_t> (i)] = std::max (1.0e-4f * static_cast<float> (i), maxM);
        }

        return table;
    }

    inline juce::String serialiseMarkers (const SliceTable& table)
    {
        if (table.count < SliceTable::kMinSlices || table.count > SliceTable::kMaxSlices)
            return {};

        juce::StringArray parts;
        parts.add (juce::String (table.count));
        for (int i = 1; i < table.count; ++i)
            parts.add (juce::String (table.markers[static_cast<size_t> (i)], 6));
        return parts.joinIntoString (",");
    }

    inline bool deserialiseMarkers (const juce::String& text, SliceTable& out)
    {
        if (text.isEmpty())
            return false;

        juce::StringArray parts;
        parts.addTokens (text, ",", "");
        parts.removeEmptyStrings();
        if (parts.size() < 2)
            return false;

        const int count = parts[0].getIntValue();
        if (count < SliceTable::kMinSlices || count > SliceTable::kMaxSlices)
            return false;
        if (parts.size() != count)
            return false;

        SliceTable candidate;
        candidate.count = count;
        candidate.isCustom = true;
        candidate.meta.fill ({ 0.0f, 0.0f });
        candidate.markers[0] = 0.0f;
        for (int i = 1; i < count; ++i)
        {
            const float v = parts[i].getFloatValue();
            if (! std::isfinite (v) || v <= candidate.markers[static_cast<size_t> (i - 1)] || v >= 1.0f)
                return false;
            candidate.markers[static_cast<size_t> (i)] = v;
        }
        candidate.markers[static_cast<size_t> (count)] = 1.0f;
        out = candidate;
        return true;
    }

    inline juce::String serialiseSliceMeta (const SliceTable& table)
    {
        if (table.count < SliceTable::kMinSlices || table.count > SliceTable::kMaxSlices)
            return {};

        juce::StringArray parts;
        parts.add (juce::String (table.count));
        for (int i = 0; i < table.count; ++i)
        {
            const auto& m = table.meta[static_cast<size_t> (i)];
            const float t = std::round (std::clamp (m.tuneSemis, -12.0f, 12.0f));
            const float p = std::clamp (m.pan, -1.0f, 1.0f);
            parts.add (juce::String (t, 0) + ":" + juce::String (p, 3));
        }
        return parts.joinIntoString (",");
    }

    inline bool deserialiseSliceMeta (const juce::String& text, SliceTable& out)
    {
        if (text.isEmpty() || out.count < SliceTable::kMinSlices)
            return false;

        juce::StringArray parts;
        parts.addTokens (text, ",", "");
        parts.removeEmptyStrings();
        if (parts.size() < 2)
            return false;

        const int savedCount = std::clamp (parts[0].getIntValue(), 0, SliceTable::kMaxSlices);
        const int n = std::min (savedCount, std::min (out.count, parts.size() - 1));
        bool anyLoaded = false;

        for (int i = 0; i < n; ++i)
        {
            const auto token = parts[i + 1];
            const int sep = token.indexOfChar (':');
            if (sep <= 0)
                continue;
            const float t = std::round (std::clamp (token.substring (0, sep).getFloatValue(), -12.0f, 12.0f));
            const float p = std::clamp (token.substring (sep + 1).getFloatValue(), -1.0f, 1.0f);
            if (std::isfinite (t) && std::isfinite (p))
            {
                out.meta[static_cast<size_t> (i)] = { t, p };
                anyLoaded = true;
            }
        }
        return anyLoaded;
    }
}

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
        const int len = static_cast<int> (juce::jmin (reader->lengthInSamples, kMaxSamples));
        const int ch  = static_cast<int> (juce::jmin<unsigned int> (reader->numChannels, 2));

        juce::AudioBuffer<float> buf (ch, len);
        if (! reader->read (&buf, 0, len, 0, true, ch > 1))
            return nullptr;

        auto data = std::make_shared<SamplerData>();
        data->name = file.getFileNameWithoutExtension();
        data->sampleRate = reader->sampleRate > 0.0 ? reader->sampleRate : 44100.0;
        data->numChannels = ch;
        data->numSamples = len;
        data->lengthSec = static_cast<double> (len) / data->sampleRate;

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
                float s = data->ch0[static_cast<size_t> (i)];
                if (ch > 1)
                    s = 0.5f * (s + data->ch1[static_cast<size_t> (i)]);
                mn = std::min (mn, s);
                mx = std::max (mx, s);
            }
            data->peaksMin[static_cast<size_t> (b)] = mn;
            data->peaksMax[static_cast<size_t> (b)] = mx;
        }

        slicer::analyzeTransients (*data);
        return data;
    }

private:
    juce::AudioFormatManager formatManager;
};

struct SamplerParams
{
    std::atomic<float>* on        = nullptr;
    std::atomic<float>* vol       = nullptr;
    std::atomic<float>* pan       = nullptr;
    std::atomic<float>* oct       = nullptr;
    std::atomic<float>* semi      = nullptr;
    std::atomic<float>* fine      = nullptr;
    std::atomic<float>* start     = nullptr;
    std::atomic<float>* loopStart = nullptr;
    std::atomic<float>* loopEnd   = nullptr;
    std::atomic<float>* dirMode   = nullptr;
    std::atomic<float>* loopOn    = nullptr;
    std::atomic<float>* oneShot   = nullptr;

    std::atomic<float>* warpOn    = nullptr;
    std::atomic<float>* warpMode  = nullptr;
    std::atomic<float>* formants  = nullptr;
    std::atomic<float>* bpmSync   = nullptr;
    std::atomic<float>* hostBpm   = nullptr;

    // Parametros del modo SLICER
    std::atomic<float>* slicerOn    = nullptr;
    std::atomic<float>* slicerMode  = nullptr; // 0 = Sync, 1 = Keys
    std::atomic<float>* slicerCount = nullptr; // 2..64
    std::atomic<float>* slicerDecay = nullptr; // 0..1 (1 = FULL)
    std::atomic<float>* slicerBase  = nullptr; // MIDI 0..108 (defecto 60 = C3)
    std::atomic<float>* slicerChoke = nullptr; // >0.5 = Choke, sino Poly
    const SliceSlot*    sliceSlot   = nullptr;
    std::atomic<uint32_t>* slicerVoiceGen = nullptr;
    std::atomic<int>*   dispActiveSlice   = nullptr;

    std::atomic<float>* ftype     = nullptr;
    std::atomic<float>* cutoff    = nullptr;
    std::atomic<float>* resonance = nullptr;
    std::atomic<float>* envamt    = nullptr;
    std::atomic<float>* keytrack  = nullptr;
    std::atomic<float>* drive     = nullptr;
    std::atomic<float>* morph     = nullptr;
    custom_filter::CustomFilterStore* customStore = nullptr;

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

    bool isAudition = false;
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
            filter.prepare (sr);
            prepareWarpBuffers (sr);
        }
    }

    void setData (std::shared_ptr<const SamplerData> newData) { data = std::move (newData); }

    void stopAuditionSoftly() noexcept
    {
        if (active)
            sliceChoking = true;
    }

    void startNote (int midiNote, float velocity, const SamplerParams& p)
    {
        if (data == nullptr || data->numSamples < 8)
        {
            reset();
            return;
        }

        const bool wantSlicer = p.isAudition
                                || ((p.slicerOn != nullptr) && (p.slicerOn->load (std::memory_order_relaxed) > 0.5f));
        const SliceTable* sliceTable = (wantSlicer && p.sliceSlot != nullptr) ? p.sliceSlot->load() : nullptr;

        if (wantSlicer && sliceTable != nullptr && sliceTable->count >= SliceTable::kMinSlices)
        {
            const int sMode = p.isAudition
                                  ? 1
                                  : ((p.slicerMode != nullptr) ? std::clamp (static_cast<int> (p.slicerMode->load (std::memory_order_relaxed)), 0, 1) : 0);
            const int baseMap = (p.slicerBase != nullptr)
                                    ? std::clamp (static_cast<int> (std::round (p.slicerBase->load (std::memory_order_relaxed))), 0, 127)
                                    : 60;
            const int dir = (p.dirMode != nullptr)
                                ? std::clamp (static_cast<int> (p.dirMode->load (std::memory_order_relaxed)), 0, 2)
                                : 0;
            const bool choke = (! p.isAudition)
                               && ((p.slicerChoke == nullptr) || (p.slicerChoke->load (std::memory_order_relaxed) > 0.5f));

            int initSlice = 0;
            if (p.isAudition)
            {
                initSlice = std::clamp (midiNote, 0, sliceTable->count - 1);
            }
            else if (sMode == 1)
            {
                initSlice = midiNote - baseMap;
                if (initSlice < 0 || initSlice >= sliceTable->count)
                {
                    reset();
                    return;
                }
            }
            else
            {
                initSlice = (dir == 1) ? (sliceTable->count - 1) : 0;
            }

            if (choke && p.slicerVoiceGen != nullptr)
                mySliceGen = p.slicerVoiceGen->fetch_add (1, std::memory_order_relaxed) + 1u;
            else
                mySliceGen = 0u;

            if (! p.isAudition && p.sliceSlot != nullptr)
                myNoteSeq = p.sliceSlot->lastNoteSeq.fetch_add (1, std::memory_order_relaxed) + 1u;
            else
                myNoteSeq = 0u;

            baseNote = p.isAudition ? 60 : midiNote;
            velGain = velocity * 0.45f;
            active = true;
            sliceModeActive = true;
            slicePlayMode = sMode;
            activeSliceIdx = initSlice;
            prevReportedSlice = initSlice;
            sliceElapsedSec = 0.0;
            sliceChoking = false;
            sliceFadeGain = 1.0;
            sliceFadeInGain = 0.0;
            repitchFadeSlot.active = false;
            repitchXfade = 1.0;

            const double maxIdx = static_cast<double> (data->numSamples - 1);
            const double st01 = std::clamp (static_cast<double> (sliceTable->markers[static_cast<size_t> (initSlice)]), 0.0, 1.0);
            const double en01 = std::clamp (static_cast<double> (sliceTable->markers[static_cast<size_t> (initSlice + 1)]), st01 + 1.0e-5, 1.0);
            sliceStartSample = st01 * maxIdx;
            sliceEndSample = std::max (sliceStartSample + 1.0, en01 * maxIdx);

            movingForward = (dir != 1);
            pos = (dir == 1) ? sliceEndSample : sliceStartSample;

            slicerStretchActive = false;
            slicerStretchMode = (p.sliceSlot != nullptr)
                                    ? std::clamp (p.sliceSlot->pitchMode.load (std::memory_order_relaxed), 0, 2)
                                    : 0;
            slicerLoopForward = (dir != 1);
            slicerLoopDir = dir;
            slicerStretchPos = (dir == 1) ? maxIdx : 0.0;
            slicerNoteOnGain = 0.0;
            slicerLastPitchSemis = 0.0;
            slicerLastFormAmt = 0.0;

            const float basePan = (p.pan != nullptr) ? p.pan->load (std::memory_order_relaxed) : 0.0f;
            const float slicePan = sliceTable->meta[static_cast<size_t> (initSlice)].pan;
            panSmooth = std::clamp (basePan + slicePan, -1.0f, 1.0f);
            ns_dsp::computeStereoPanMatrix (panSmooth, panGLL, panGLR, panGRL, panGRR);

            filter.reset();
            ampEnv.setParameters (p.attack->load(), p.decay->load(), p.sustain->load(), p.release->load());
            filtEnv.setParameters (p.fattack->load(), p.fdecay->load(), p.fsustain->load(), p.frelease->load());
            ampEnv.noteOn();
            filtEnv.noteOn();

            wasWarpActive = false;
            stretchInputEnded = false;
            stretchTailRemaining = 0;

            if (sMode == 0 && slicerStretchMode != 2)
            {
                if (preparedSr != hostSr)
                    prepareWarpBuffers (hostSr);

                const double oct  = (p.oct  != nullptr) ? static_cast<double> (p.oct->load (std::memory_order_relaxed))  : 0.0;
                const double semi = (p.semi != nullptr) ? static_cast<double> (p.semi->load (std::memory_order_relaxed)) : 0.0;
                const double fine = (p.fine != nullptr) ? static_cast<double> (p.fine->load (std::memory_order_relaxed)) : 0.0;
                const double sliceTune = static_cast<double> (sliceTable->meta[static_cast<size_t> (initSlice)].tuneSemis);
                const double initSemis = std::clamp ((static_cast<double> (baseNote) - 60.0) + oct * 12.0 + semi + fine / 100.0 + sliceTune, -48.0, 48.0);
                const double formParam = (p.formants != nullptr)
                                             ? std::clamp (static_cast<double> (p.formants->load (std::memory_order_relaxed)), 0.0, 1.0)
                                             : 1.0;
                const double initFormAmt = (slicerStretchMode == 1) ? formParam : 0.0;
                const double inRate = computeSlicerSyncInRate (p, maxIdx);

                slicerStretchPos = (dir == 1) ? maxIdx : 0.0;
                slicerLoopForward = (dir != 1);
                primeSlicerLoopStretch (slicerStretchPos, dir == 1, inRate, maxIdx, initSemis, initFormAmt);
                slicerStretchActive = true;
            }

            if (p.isAudition)
            {
                if (p.sliceSlot != nullptr)
                {
                    p.sliceSlot->auditionActiveSlice.store (activeSliceIdx, std::memory_order_relaxed);
                    p.sliceSlot->auditionPlayhead01.store (static_cast<float> (std::clamp (pos / std::max (1.0, maxIdx), 0.0, 1.0)),
                                                           std::memory_order_relaxed);
                }
            }
            else
            {
                if (p.dispActiveSlice != nullptr)
                    p.dispActiveSlice->store (activeSliceIdx, std::memory_order_relaxed);
                if (p.dispPlayhead01 != nullptr)
                {
                    const double visPos = slicerStretchActive ? slicerStretchPos : pos;
                    p.dispPlayhead01->store (static_cast<float> (std::clamp (visPos / std::max (1.0, maxIdx), 0.0, 1.0)),
                                             std::memory_order_relaxed);
                }
            }
            return;
        }

        // Modo Sampler clasico
        sliceModeActive = false;
        sliceChoking = false;
        slicerStretchActive = false;
        repitchFadeSlot.active = false;
        activeSliceIdx = -1;

        if (p.sliceSlot != nullptr)
            myNoteSeq = p.sliceSlot->lastNoteSeq.fetch_add (1, std::memory_order_relaxed) + 1u;
        else
            myNoteSeq = 0u;

        baseNote = midiNote;
        velGain = velocity * 0.45f;
        active = true;
        filter.reset();

        panSmooth = (p.pan != nullptr) ? p.pan->load (std::memory_order_relaxed) : 0.0f;
        ns_dsp::computeStereoPanMatrix (panSmooth, panGLL, panGLR, panGRL, panGRR);

        ampEnv.setParameters (p.attack->load(), p.decay->load(), p.sustain->load(), p.release->load());
        filtEnv.setParameters (p.fattack->load(), p.fdecay->load(), p.fsustain->load(), p.frelease->load());
        ampEnv.noteOn();
        filtEnv.noteOn();

        const double start01  = (p.start != nullptr)     ? static_cast<double> (p.start->load()) : 0.0;
        const double lStart01 = (p.loopStart != nullptr) ? static_cast<double> (p.loopStart->load()) : 0.0;
        const double lEnd01   = (p.loopEnd != nullptr)   ? static_cast<double> (p.loopEnd->load()) : 1.0;
        const int dir         = (p.dirMode != nullptr)   ? static_cast<int> (p.dirMode->load()) : 0;
        const bool isLoop     = (p.loopOn != nullptr)    && (p.loopOn->load() > 0.5f);
        const bool oneShot    = (p.oneShot != nullptr)   && (p.oneShot->load() > 0.5f);

        const double maxIdx = static_cast<double> (data->numSamples - 1);
        const double sIdx   = std::clamp (start01, 0.0, 0.98) * maxIdx;
        double lStart       = std::clamp (lStart01, 0.0, 0.98) * maxIdx;
        double lEnd         = std::clamp (lEnd01, 0.02, 1.0) * maxIdx;
        if (lEnd < lStart + 64.0)
            lEnd = std::min (maxIdx, lStart + 64.0);

        if (dir == 1)
        {
            pos = (isLoop && ! oneShot) ? lEnd : maxIdx;
            movingForward = false;
        }
        else
        {
            pos = sIdx;
            movingForward = true;
        }

        const bool warpActive = (p.warpOn != nullptr) && (p.warpOn->load (std::memory_order_relaxed) > 0.5f);
        const int warpMode    = (p.warpMode != nullptr) ? static_cast<int> (p.warpMode->load (std::memory_order_relaxed)) : 2;
        wasWarpActive = warpActive;
        lastWarpMode = warpMode;
        stretchInputEnded = false;
        stretchTailRemaining = 0;

        if (warpActive)
        {
            if (warpMode == 2)
            {
                const double speedRate = computeWarpSpeedRate (p);
                primeProStretch (speedRate, dir, sIdx, lStart, lEnd, maxIdx, isLoop, oneShot);
            }
            else
            {
                resetWsolaState();
            }
        }
    }

    void noteOff (bool allowTailOff, const SamplerParams& p)
    {
        if (! active)
            return;

        if (sliceModeActive)
        {
            if (! allowTailOff)
            {
                reset();
                return;
            }

            // Audicion UI: corte suave de 3 ms si se suelta el clic
            if (p.isAudition)
            {
                sliceChoking = true;
                return;
            }

            // Notas MIDI normales en Slicer: respetar 1-SHOT en Keys; en el resto usar ampEnv/filtEnv RELEASE
            const bool oneShot = (p.oneShot != nullptr) && (p.oneShot->load (std::memory_order_relaxed) > 0.5f);
            if (slicePlayMode == 1 && oneShot)
                return;

            ampEnv.noteOff();
            filtEnv.noteOff();
            return;
        }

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
        sliceModeActive = false;
        sliceChoking = false;
        slicerStretchActive = false;
        repitchFadeSlot.active = false;
        repitchXfade = 1.0;
        activeSliceIdx = -1;
        prevReportedSlice = -1;
        sliceFadeGain = 1.0;
        sliceFadeInGain = 0.0;
        slicerNoteOnGain = 0.0;
        slicerLastPitchSemis = 0.0;
        slicerLastFormAmt = 0.0;
        mySliceGen = 0u;
        myNoteSeq = 0u;
        wasWarpActive = false;
        stretchInputEnded = false;
        stretchTailRemaining = 0;
        ampEnv.reset();
        filtEnv.reset();
        filter.reset();
        panSmooth = 0.0f;
        panGLL = 1.0f; panGLR = 0.0f; panGRL = 0.0f; panGRR = 1.0f;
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

        const bool isOn = p.isAudition
                          || ((p.on != nullptr) && (p.on->load (std::memory_order_relaxed) > 0.5f));
        if (! isOn)
        {
            reset();
            return;
        }

        ampEnv.setParameters (p.attack->load(), p.decay->load(), p.sustain->load(), p.release->load());
        filtEnv.setParameters (p.fattack->load(), p.fdecay->load(), p.fsustain->load(), p.frelease->load());

        const float vol     = p.isAudition ? 0.90f : p.vol->load (std::memory_order_relaxed);
        const float gainDb  = (p.sliceSlot != nullptr) ? p.sliceSlot->sampleGainDb.load (std::memory_order_relaxed) : 0.0f;
        const float gainLin = ns_dsp::dbToGainClamped (gainDb);

        const double oct     = static_cast<double> (p.oct->load());
        const double semi    = static_cast<double> (p.semi->load());
        const double fine    = static_cast<double> (p.fine->load());
        const int dir        = std::clamp (static_cast<int> (p.dirMode->load()), 0, 2);
        const bool loopOn    = p.loopOn->load() > 0.5f;
        const bool oneShot   = p.oneShot->load() > 0.5f;

        const int ftype       = static_cast<int> (p.ftype->load());
        const double cutBase  = static_cast<double> (p.cutoff->load());
        const double reso     = static_cast<double> (p.resonance->load());
        const double envAmt   = static_cast<double> (p.envamt->load());
        const double keyTrack = (p.keytrack != nullptr) ? static_cast<double> (p.keytrack->load (std::memory_order_relaxed)) : 0.0;
        const double driveDb  = (p.drive != nullptr)    ? static_cast<double> (p.drive->load (std::memory_order_relaxed))    : 0.0;
        filter.setDrive (driveDb);

        const float basePan = (p.pan != nullptr) ? p.pan->load (std::memory_order_relaxed) : 0.0f;
        float slicePanOffset = 0.0f;
        if (sliceModeActive && p.sliceSlot != nullptr)
        {
            if (const SliceTable* tbl = p.sliceSlot->load())
            {
                if (activeSliceIdx >= 0 && activeSliceIdx < tbl->count)
                    slicePanOffset = tbl->meta[static_cast<size_t> (activeSliceIdx)].pan;
            }
        }
        const float targetPan = std::clamp (basePan + slicePanOffset, -1.0f, 1.0f);
        const float panAlpha = 1.0f - std::exp (-static_cast<float> (chunk) / (0.012f * static_cast<float> (hostSr)));
        panSmooth += (targetPan - panSmooth) * panAlpha;
        if (std::abs (targetPan - panSmooth) < 1.0e-4f)
            panSmooth = targetPan;

        float tGLL = 1.0f, tGLR = 0.0f, tGRL = 0.0f, tGRR = 1.0f;
        ns_dsp::computeStereoPanMatrix (panSmooth, tGLL, tGLR, tGRL, tGRR);
        const float invChunk = 1.0f / static_cast<float> (std::max (1, chunk));
        const float dGLL = (tGLL - panGLL) * invChunk;
        const float dGLR = (tGLR - panGLR) * invChunk;
        const float dGRL = (tGRL - panGRL) * invChunk;
        const float dGRR = (tGRR - panGRR) * invChunk;
        float curGLL = panGLL, curGLR = panGLR, curGRL = panGRL, curGRR = panGRR;

        const double maxIdx = static_cast<double> (data->numSamples - 1);
        const float* src0 = data->ch0.data();
        const float* src1 = (data->numChannels > 1) ? data->ch1.data() : src0;
        float* outL = out.getWritePointer (0);
        float* outR = (out.getNumChannels() > 1) ? out.getWritePointer (1) : nullptr;

        if (sliceModeActive)
        {
            renderSlicerChunk (p, vol, gainLin, oct, semi, fine, dir, ftype, cutBase, reso, envAmt, keyTrack,
                               maxIdx, src0, src1, outL, outR, startPos, chunk,
                               dGLL, dGLR, dGRL, dGRR, curGLL, curGLR, curGRL, curGRR,
                               publishDisplays);

            if (isActive())
            {
                panGLL = tGLL;
                panGLR = tGLR;
                panGRL = tGRL;
                panGRR = tGRR;
            }

            const double visPos = slicerStretchActive ? slicerStretchPos : pos;
            const float normPos = active ? static_cast<float> (std::clamp (visPos / std::max (1.0, maxIdx), 0.0, 1.0)) : -1.0f;

            if (p.isAudition)
            {
                if (p.sliceSlot != nullptr)
                {
                    p.sliceSlot->auditionPlayhead01.store (normPos, std::memory_order_relaxed);
                    p.sliceSlot->auditionActiveSlice.store (active ? activeSliceIdx : -1, std::memory_order_relaxed);
                }
            }
            else if (publishDisplays && ownsMainPlayhead (p))
            {
                if (p.dispPlayhead01 != nullptr)
                    p.dispPlayhead01->store (normPos, std::memory_order_relaxed);
                if (p.dispActiveSlice != nullptr)
                    p.dispActiveSlice->store (active ? activeSliceIdx : -1, std::memory_order_relaxed);
            }
            return;
        }

        const double sIdx   = std::clamp (static_cast<double> (p.start->load()), 0.0, 0.98) * maxIdx;
        double lStart       = std::clamp (static_cast<double> (p.loopStart->load()), 0.0, 0.98) * maxIdx;
        double lEnd         = std::clamp (static_cast<double> (p.loopEnd->load()), 0.02, 1.0) * maxIdx;
        if (lEnd < lStart + 64.0)
            lEnd = std::min (maxIdx, lStart + 64.0);

        const double semis = std::clamp ((static_cast<double> (baseNote) - 60.0) + oct * 12.0 + semi + fine / 100.0, -48.0, 48.0);
        const bool warpActive = (p.warpOn != nullptr) && (p.warpOn->load (std::memory_order_relaxed) > 0.5f);
        const int warpMode    = (p.warpMode != nullptr) ? std::clamp (static_cast<int> (p.warpMode->load (std::memory_order_relaxed)), 0, 2) : 2;

        if (! warpActive)
        {
            wasWarpActive = false;
            const double inc = std::exp2 (semis / 12.0) * (data->sampleRate / hostSr);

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
                    updateFilterAndDisplay (p, ftype, cutBase, reso, envAmt, keyTrack, fenv, publishDisplays, p.dispFilter);

                float sL = 0.0f, sR = 0.0f;
                ns_dsp::readSampleHQ (pos, inc, src0, src1, data->numSamples, sL, sR);

                float fL = 0.0f, fR = 0.0f;
                filter.processStereo (static_cast<double> (sL), static_cast<double> (sR), fL, fR);

                curGLL += dGLL; curGLR += dGLR; curGRL += dGRL; curGRR += dGRR;
                const float panL = curGLL * fL + curGLR * fR;
                const float panR = curGRL * fL + curGRR * fR;

                const float g = env * velGain * vol * gainLin;
                outL[startPos + i] += panL * g;
                if (outR != nullptr)
                    outR[startPos + i] += panR * g;

                if (stepSamplePos (pos, inc, movingForward, dir, loopOn, oneShot, sIdx, lStart, lEnd, maxIdx))
                {
                    reset();
                    break;
                }
            }
        }
        else
        {
            if (preparedSr != hostSr)
                prepareWarpBuffers (hostSr);

            const double speedRate = computeWarpSpeedRate (p);

            if (! wasWarpActive || lastWarpMode != warpMode)
            {
                wasWarpActive = true;
                lastWarpMode = warpMode;
                stretchInputEnded = false;
                stretchTailRemaining = 0;

                if (warpMode == 2)
                    primeProStretch (speedRate, dir, sIdx, lStart, lEnd, maxIdx, loopOn, oneShot);
                else
                    resetWsolaState();
            }

            const double formAmt = (p.formants != nullptr)
                                       ? std::clamp (static_cast<double> (p.formants->load (std::memory_order_relaxed)), 0.0, 1.0)
                                       : 1.0;

            int offset = 0;
            while (offset < chunk && isActive())
            {
                const int sub = std::min (chunk - offset, kMaxWarpOut);
                bool finishedAfterChunk = false;
                int produced = sub;

                if (warpMode == 2)
                {
                    produced = renderProSubChunk (sub, speedRate, semis, formAmt,
                                                  dir, loopOn, oneShot, sIdx, lStart, lEnd, maxIdx,
                                                  src0, src1, finishedAfterChunk);
                }
                else
                {
                    const double pitchRatio = std::exp2 (semis / 12.0);
                    produced = renderWsolaSubChunk (sub, warpMode, speedRate, pitchRatio,
                                                    dir, loopOn, oneShot, sIdx, lStart, lEnd, maxIdx,
                                                    src0, src1, finishedAfterChunk);
                }

                for (int i = 0; i < produced; ++i)
                {
                    const float env  = ampEnv.getNextSample();
                    const float fenv = filtEnv.getNextSample();
                    if (! ampEnv.isActive())
                    {
                        reset();
                        break;
                    }

                    if (offset == 0 && i == 0)
                        updateFilterAndDisplay (p, ftype, cutBase, reso, envAmt, keyTrack, fenv, publishDisplays, p.dispFilter);

                    float fL = 0.0f, fR = 0.0f;
                    filter.processStereo (static_cast<double> (outBufL[static_cast<size_t> (i)]),
                                          static_cast<double> (outBufR[static_cast<size_t> (i)]), fL, fR);

                    curGLL += dGLL; curGLR += dGLR; curGRL += dGRL; curGRR += dGRR;
                    const float panL = curGLL * fL + curGLR * fR;
                    const float panR = curGRL * fL + curGRR * fR;

                    const float g = env * velGain * vol * gainLin;
                    outL[startPos + offset + i] += panL * g;
                    if (outR != nullptr)
                        outR[startPos + offset + i] += panR * g;
                }

                if (finishedAfterChunk)
                {
                    reset();
                    break;
                }

                offset += sub;
            }
        }

        if (isActive())
        {
            panGLL = tGLL;
            panGLR = tGLR;
            panGRL = tGRL;
            panGRR = tGRR;
        }

        if (publishDisplays && ownsMainPlayhead (p) && p.dispPlayhead01 != nullptr)
            p.dispPlayhead01->store (active ? static_cast<float> (std::clamp (pos / std::max (1.0, maxIdx), 0.0, 1.0)) : -1.0f,
                                     std::memory_order_relaxed);
    }

private:
    static constexpr int kMaxWarpOut = 256;
    static constexpr int kMaxWarpIn  = 2048;

    struct RepitchSlot
    {
        bool active = false;
        double pos = 0.0;
        double start = 0.0;
        double end = 0.0;
        double inc = 1.0;
        bool forward = true;
        double elapsedSec = 0.0;
    };

    bool ownsMainPlayhead (const SamplerParams& p) const noexcept
    {
        if (p.sliceSlot == nullptr || myNoteSeq == 0u)
            return true;
        return p.sliceSlot->lastNoteSeq.load (std::memory_order_relaxed) == myNoteSeq;
    }

    static int findSliceForPos01 (const SliceTable* table, float pos01) noexcept
    {
        if (table == nullptr || table->count < SliceTable::kMinSlices)
            return 0;
        const float p01 = std::clamp (pos01, 0.0f, 1.0f);
        for (int i = 0; i < table->count; ++i)
        {
            if (p01 < table->markers[static_cast<size_t> (i + 1)])
                return i;
        }
        return table->count - 1;
    }

    double computeLoopBeats() const noexcept
    {
        if (data == nullptr)
            return 4.0;
        if (data->detectedBeats >= 1)
            return static_cast<double> (data->detectedBeats);

        const double lenSec = (data->lengthSec > 0.0)
                                  ? data->lengthSec
                                  : (static_cast<double> (data->numSamples) / std::max (1.0, data->sampleRate));
        const double rawBeats = std::max (0.5, lenSec * 2.0);
        static constexpr double kMusicalBeats[] = { 1.0, 2.0, 4.0, 8.0, 16.0, 32.0 };
        double best = 4.0;
        double bestDist = 1.0e9;
        for (double cand : kMusicalBeats)
        {
            const double d = std::abs (rawBeats - cand);
            if (d < bestDist)
            {
                bestDist = d;
                best = cand;
            }
        }
        return best;
    }

    double computeSlicerSyncInRate (const SamplerParams& p, double maxIdx) const noexcept
    {
        if (data == nullptr || maxIdx < 1.0 || hostSr <= 0.0)
            return 1.0;

        const double bpm = (p.hostBpm != nullptr)
                               ? std::clamp (static_cast<double> (p.hostBpm->load (std::memory_order_relaxed)), 20.0, 300.0)
                               : 120.0;
        const double totalBeats = computeLoopBeats();
        const double loopSamplesHost = std::max (64.0, totalBeats * (60.0 / bpm) * hostSr);
        return std::clamp (maxIdx / loopSamplesHost, 0.20, 4.0);
    }

    void primeSlicerLoopStretch (double startSamplePos, bool reverse, double inRate, double maxIdx,
                                 double initSemis, double initFormAmt) noexcept
    {
        stretch.reset();
        stretchInAccum = 0.0;
        stretchInputEnded = false;
        stretchTailRemaining = 0;
        slicerNoteOnGain = 0.0;
        slicerLastPitchSemis = initSemis;
        slicerLastFormAmt = initFormAmt;

        if (data == nullptr || data->numSamples < 8 || seekBufL.empty())
            return;

        // Establecer pitch y formantes ANTES de outputSeek para evitar el subidon inicial
        stretch.setTransposeSemitones (static_cast<float> (initSemis));
        stretch.setFormantBase (0.0f);
        stretch.setFormantSemitones (static_cast<float> (initSemis * (1.0 - initFormAmt)), true);

        int seekLen = stretch.outputSeekLength (static_cast<float> (inRate));
        seekLen = std::clamp (seekLen, 0, static_cast<int> (seekBufL.size()));
        if (seekLen <= 0)
            return;

        const float* src0 = data->ch0.data();
        const float* src1 = (data->numChannels > 1) ? data->ch1.data() : src0;
        const int preRoll = std::min (stretchInLatency, seekLen);
        const double dirSign = reverse ? -1.0 : 1.0;

        // Zero-pad fuera de [0, maxIdx] (no envolver el final ruidoso del loop hacia el ataque)
        for (int k = 0; k < preRoll; ++k)
        {
            const double idx = startSamplePos - dirSign * static_cast<double> (preRoll - k);
            if (idx >= 0.0 && idx <= maxIdx)
                readInterpolated (idx, src0, src1, seekBufL[static_cast<size_t> (k)], seekBufR[static_cast<size_t> (k)]);
            else
                seekBufL[static_cast<size_t> (k)] = seekBufR[static_cast<size_t> (k)] = 0.0f;
        }

        double pCur = startSamplePos;
        bool fwdCur = ! reverse;
        for (int k = preRoll; k < seekLen; ++k)
        {
            readInterpolated (pCur, src0, src1, seekBufL[static_cast<size_t> (k)], seekBufR[static_cast<size_t> (k)]);
            pCur = advanceLoopStretchPos (pCur, fwdCur, slicerLoopDir, maxIdx);
        }

        slicerStretchPos = pCur;
        slicerLoopForward = fwdCur;

        float* seekPtrs[2] = { seekBufL.data(), seekBufR.data() };
        stretch.outputSeek (seekPtrs, seekLen);
    }

    static double advanceLoopStretchPos (double pCur, bool& fwdCur, int dir, double maxIdx) noexcept
    {
        if (dir == 1)
        {
            pCur -= 1.0;
            if (pCur < 0.0)
                pCur = maxIdx + std::fmod (pCur, std::max (1.0, maxIdx));
            return std::clamp (pCur, 0.0, maxIdx);
        }
        if (dir == 2)
        {
            if (fwdCur)
            {
                pCur += 1.0;
                if (pCur >= maxIdx)
                {
                    pCur = maxIdx - (pCur - maxIdx);
                    fwdCur = false;
                }
            }
            else
            {
                pCur -= 1.0;
                if (pCur <= 0.0)
                {
                    pCur = -pCur;
                    fwdCur = true;
                }
            }
            return std::clamp (pCur, 0.0, maxIdx);
        }
        pCur += 1.0;
        if (pCur >= maxIdx)
            pCur = std::fmod (pCur, std::max (1.0, maxIdx));
        return std::clamp (pCur, 0.0, maxIdx);
    }

    void renderSlicerStretchSync (const SamplerParams& p, const SliceTable* table, int curPitchMode,
                                  float vol, float gainLin, double oct, double semi, double fine, int dir,
                                  int ftype, double cutBase, double reso, double envAmt, double keyTrack,
                                  double maxIdx, const float* src0, const float* src1,
                                  float* outL, float* outR, int startPos, int chunk,
                                  float dGLL, float dGLR, float dGRL, float dGRR,
                                  float& curGLL, float& curGLR, float& curGRL, float& curGRR,
                                  bool publishDisplays) noexcept
    {
        if (preparedSr != hostSr)
            prepareWarpBuffers (hostSr);

        const double inRate = computeSlicerSyncInRate (p, maxIdx);
        const double sliceTune = (table != nullptr && activeSliceIdx >= 0 && activeSliceIdx < table->count)
                                     ? static_cast<double> (table->meta[static_cast<size_t> (activeSliceIdx)].tuneSemis)
                                     : 0.0;
        const double semis = std::clamp ((static_cast<double> (baseNote) - 60.0) + oct * 12.0 + semi + fine / 100.0 + sliceTune, -48.0, 48.0);
        const double formParam = (p.formants != nullptr)
                                     ? std::clamp (static_cast<double> (p.formants->load (std::memory_order_relaxed)), 0.0, 1.0)
                                     : 1.0;
        const double formAmt = (curPitchMode == 1) ? formParam : 0.0;

        if (! slicerStretchActive || slicerStretchMode != curPitchMode || slicerLoopDir != dir)
        {
            slicerStretchMode = curPitchMode;
            slicerLoopDir = dir;
            if (dir == 1)
                slicerLoopForward = false;
            else if (dir == 0)
                slicerLoopForward = true;
            primeSlicerLoopStretch (slicerStretchPos, ! slicerLoopForward, inRate, maxIdx, semis, formAmt);
            slicerStretchActive = true;
        }

        const double decay01 = (p.slicerDecay != nullptr)
                                   ? std::clamp (static_cast<double> (p.slicerDecay->load (std::memory_order_relaxed)), 0.0, 1.0)
                                   : 1.0;
        const bool fullDecay = (decay01 >= 0.995);
        const double decayTauSec = fullDecay ? 1.0e6 : (0.008 * std::pow (2.5 / 0.008, decay01));
        const double invSr = 1.0 / std::max (1.0, hostSr);
        const double noteOnRampStep = 1.0 / std::max (16.0, hostSr * 0.003); // 3 ms raised-cosine anti-burst
        const double microFadeOutStep = 1.0 / std::max (16.0, hostSr * 0.003);

        int offset = 0;
        while (offset < chunk && isActive())
        {
            const int sub = std::min (chunk - offset, kMaxWarpOut);

            stretch.setTransposeSemitones (static_cast<float> (semis));
            stretch.setFormantBase (0.0f);
            stretch.setFormantSemitones (static_cast<float> (semis * (1.0 - formAmt)), true);

            stretchInAccum += static_cast<double> (sub) * inRate;
            const int inCount = std::clamp (static_cast<int> (std::floor (stretchInAccum)), 0, kMaxWarpIn);
            stretchInAccum -= static_cast<double> (inCount);

            for (int k = 0; k < inCount; ++k)
            {
                readInterpolated (slicerStretchPos, src0, src1, inBufL[static_cast<size_t> (k)], inBufR[static_cast<size_t> (k)]);
                slicerStretchPos = advanceLoopStretchPos (slicerStretchPos, slicerLoopForward, dir, maxIdx);
            }

            float* inPtrs[2]  = { inBufL.data(), inBufR.data() };
            float* outPtrs[2] = { outBufL.data(), outBufR.data() };
            stretch.process (inPtrs, inCount, outPtrs, sub);

            if (table != nullptr && table->count >= SliceTable::kMinSlices)
            {
                const float normP = static_cast<float> (std::clamp (slicerStretchPos / std::max (1.0, maxIdx), 0.0, 1.0));
                const int newSlice = findSliceForPos01 (table, normP);
                if (newSlice != prevReportedSlice)
                {
                    prevReportedSlice = newSlice;
                    activeSliceIdx = newSlice;
                    sliceElapsedSec = 0.0;
                }
            }

            for (int i = 0; i < sub; ++i)
            {
                const float env  = ampEnv.getNextSample();
                const float fenv = filtEnv.getNextSample();
                if (! ampEnv.isActive())
                {
                    reset();
                    break;
                }

                if (offset == 0 && i == 0)
                    updateFilterAndDisplay (p, ftype, cutBase, reso, envAmt, keyTrack, fenv, publishDisplays, p.dispFilter);

                if (sliceChoking)
                {
                    sliceFadeGain -= microFadeOutStep;
                    if (sliceFadeGain <= 0.0)
                    {
                        reset();
                        break;
                    }
                }

                if (slicerNoteOnGain < 1.0)
                    slicerNoteOnGain = std::min (1.0, slicerNoteOnGain + noteOnRampStep);

                const float noteOnEnv = ns_dsp::raisedCosine01 (static_cast<float> (slicerNoteOnGain));
                const double decayGain = fullDecay ? 1.0 : std::exp (-sliceElapsedSec / decayTauSec);
                sliceElapsedSec += invSr;

                const float rawL = ns_dsp::softLimitPeak (outBufL[static_cast<size_t> (i)], 1.15f);
                const float rawR = ns_dsp::softLimitPeak (outBufR[static_cast<size_t> (i)], 1.15f);
                const float sliceEnv = static_cast<float> (decayGain * sliceFadeGain) * noteOnEnv;

                float fL = 0.0f, fR = 0.0f;
                filter.processStereo (static_cast<double> (rawL * sliceEnv),
                                      static_cast<double> (rawR * sliceEnv), fL, fR);

                curGLL += dGLL; curGLR += dGLR; curGRL += dGRL; curGRR += dGRR;
                const float panL = curGLL * fL + curGLR * fR;
                const float panR = curGRL * fL + curGRR * fR;

                const float g = env * velGain * vol * gainLin;
                outL[startPos + offset + i] += panL * g;
                if (outR != nullptr)
                    outR[startPos + offset + i] += panR * g;
            }

            offset += sub;
        }
    }

    void renderSlicerChunk (const SamplerParams& p, float vol, float gainLin, double oct, double semi, double fine,
                            int dir, int ftype, double cutBase, double reso, double envAmt, double keyTrack,
                            double maxIdx, const float* src0, const float* src1, float* outL, float* outR,
                            int startPos, int chunk,
                            float dGLL, float dGLR, float dGRL, float dGRR,
                            float& curGLL, float& curGLR, float& curGRL, float& curGRR,
                            bool publishDisplays) noexcept
    {
        if (! p.isAudition)
        {
            const bool slicerStillOn = (p.slicerOn != nullptr) && (p.slicerOn->load (std::memory_order_relaxed) > 0.5f);
            if (! slicerStillOn)
                sliceChoking = true;

            const bool chokeOn = (p.slicerChoke == nullptr) || (p.slicerChoke->load (std::memory_order_relaxed) > 0.5f);
            if (chokeOn && mySliceGen != 0u && p.slicerVoiceGen != nullptr
                && p.slicerVoiceGen->load (std::memory_order_relaxed) != mySliceGen)
            {
                sliceChoking = true;
            }
        }

        const SliceTable* table = (p.sliceSlot != nullptr) ? p.sliceSlot->load() : nullptr;
        int sliceCount = 0;
        if (table != nullptr && table->count >= SliceTable::kMinSlices)
        {
            sliceCount = table->count;
            if (activeSliceIdx >= sliceCount)
                activeSliceIdx = (slicePlayMode == 0) ? (activeSliceIdx % sliceCount) : (sliceCount - 1);
            if (activeSliceIdx < 0)
                activeSliceIdx = 0;

            const double st01 = std::clamp (static_cast<double> (table->markers[static_cast<size_t> (activeSliceIdx)]), 0.0, 1.0);
            const double en01 = std::clamp (static_cast<double> (table->markers[static_cast<size_t> (activeSliceIdx + 1)]), st01 + 1.0e-5, 1.0);
            sliceStartSample = st01 * maxIdx;
            sliceEndSample = std::max (sliceStartSample + 1.0, en01 * maxIdx);
        }
        else if (slicePlayMode == 0)
        {
            sliceChoking = true;
        }

        const int curPitchMode = (p.sliceSlot != nullptr)
                                     ? std::clamp (p.sliceSlot->pitchMode.load (std::memory_order_relaxed), 0, 2)
                                     : 0;

        // Sync + STRETCH (0) / LOCK (1): streaming continuo con SignalsmithStretch
        if (slicePlayMode == 0 && curPitchMode != 2 && table != nullptr && sliceCount >= SliceTable::kMinSlices)
        {
            renderSlicerStretchSync (p, table, curPitchMode, vol, gainLin, oct, semi, fine, dir,
                                     ftype, cutBase, reso, envAmt, keyTrack, maxIdx, src0, src1,
                                     outL, outR, startPos, chunk,
                                     dGLL, dGLR, dGRL, dGRR, curGLL, curGLR, curGRL, curGRR,
                                     publishDisplays);
            return;
        }

        slicerStretchActive = false;

        const double decay01 = (p.slicerDecay != nullptr)
                                   ? std::clamp (static_cast<double> (p.slicerDecay->load (std::memory_order_relaxed)), 0.0, 1.0)
                                   : 1.0;
        const bool fullDecay = (decay01 >= 0.995);
        const double decayTauSec = fullDecay ? 1.0e6 : (0.008 * std::pow (2.5 / 0.008, decay01));
        const double invSr = 1.0 / std::max (1.0, hostSr);

        const double microFadeSamples = std::max (16.0, hostSr * 0.0025);
        const double microFadeOutStep = 1.0 / std::max (16.0, hostSr * 0.003);
        const double microFadeInStep  = 1.0 / std::max (8.0, hostSr * 0.0015);
        const double xfadeStep = 1.0 / microFadeSamples;

        const double baseSemis = (slicePlayMode == 0)
                                     ? ((static_cast<double> (baseNote) - 60.0) + oct * 12.0 + semi + fine / 100.0)
                                     : (oct * 12.0 + semi + fine / 100.0);

        auto computeSliceInc = [&] (int sIdx) noexcept -> double
        {
            const double sTune = (table != nullptr && sIdx >= 0 && sIdx < sliceCount)
                                     ? static_cast<double> (table->meta[static_cast<size_t> (sIdx)].tuneSemis)
                                     : 0.0;
            const double totalSemis = std::clamp (baseSemis + sTune, -48.0, 48.0);
            return std::exp2 (totalSemis / 12.0) * (data->sampleRate / hostSr);
        };

        double curInc = computeSliceInc (activeSliceIdx);
        if (dir == 0)
            movingForward = true;
        else if (dir == 1)
            movingForward = false;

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
                updateFilterAndDisplay (p, ftype, cutBase, reso, envAmt, keyTrack, fenv, publishDisplays, p.dispFilter);

            if (sliceChoking)
            {
                sliceFadeGain -= microFadeOutStep;
                if (sliceFadeGain <= 0.0)
                {
                    reset();
                    break;
                }
            }

            float sL = 0.0f, sR = 0.0f;
            ns_dsp::readSampleHQ (pos, curInc, src0, src1, data->numSamples, sL, sR);

            // Fade en el borde de salida real (en PING-PONG Keys no apagar en la ida porque rebota)
            double edgeFade = 1.0;
            if (slicePlayMode == 1)
            {
                const bool isFinalLeg = (dir != 2) || (! movingForward);
                if (isFinalLeg)
                {
                    const double distToEndSamples = movingForward
                                                        ? ((sliceEndSample - pos) / std::max (1.0e-6, curInc))
                                                        : ((pos - sliceStartSample) / std::max (1.0e-6, curInc));
                    if (distToEndSamples < microFadeSamples)
                        edgeFade = static_cast<double> (ns_dsp::raisedCosine01 (static_cast<float> (distToEndSamples / microFadeSamples)));
                }
            }

            if (sliceFadeInGain < 1.0)
                sliceFadeInGain = std::min (1.0, sliceFadeInGain + microFadeInStep);

            const double decayGain = fullDecay ? 1.0 : std::exp (-sliceElapsedSec / decayTauSec);
            sliceElapsedSec += invSr;

            const float fadeInRC = ns_dsp::raisedCosine01 (static_cast<float> (sliceFadeInGain));
            float mixL = sL * fadeInRC * static_cast<float> (edgeFade * decayGain);
            float mixR = sR * fadeInRC * static_cast<float> (edgeFade * decayGain);

            // Crossfade dual de 2.5 ms en transiciones REPITCH
            if (repitchFadeSlot.active && repitchXfade < 1.0)
            {
                float oldL = 0.0f, oldR = 0.0f;
                ns_dsp::readSampleHQ (repitchFadeSlot.pos, repitchFadeSlot.inc, src0, src1, data->numSamples, oldL, oldR);
                const double oldDecay = fullDecay ? 1.0 : std::exp (-repitchFadeSlot.elapsedSec / decayTauSec);
                repitchFadeSlot.elapsedSec += invSr;
                repitchFadeSlot.pos = std::clamp (repitchFadeSlot.pos + (repitchFadeSlot.forward ? repitchFadeSlot.inc : -repitchFadeSlot.inc),
                                                  repitchFadeSlot.start, repitchFadeSlot.end);

                const float wNew = ns_dsp::raisedCosine01 (static_cast<float> (repitchXfade));
                const float wOld = 1.0f - wNew;
                mixL = sL * static_cast<float> (decayGain) * wNew + oldL * static_cast<float> (oldDecay) * wOld;
                mixR = sR * static_cast<float> (decayGain) * wNew + oldR * static_cast<float> (oldDecay) * wOld;

                repitchXfade += xfadeStep;
                if (repitchXfade >= 1.0)
                {
                    repitchXfade = 1.0;
                    repitchFadeSlot.active = false;
                }
            }

            // Avanzar posicion
            pos += movingForward ? curInc : -curInc;
            const bool reachedEnd = movingForward ? (pos >= sliceEndSample) : (pos <= sliceStartSample);

            if (reachedEnd)
            {
                if (slicePlayMode == 0 && table != nullptr && sliceCount >= SliceTable::kMinSlices)
                {
                    repitchFadeSlot.active = true;
                    repitchFadeSlot.pos = std::clamp (pos, sliceStartSample, sliceEndSample);
                    repitchFadeSlot.start = sliceStartSample;
                    repitchFadeSlot.end = sliceEndSample;
                    repitchFadeSlot.inc = curInc;
                    repitchFadeSlot.forward = movingForward;
                    repitchFadeSlot.elapsedSec = sliceElapsedSec;
                    repitchXfade = 0.0;

                    if (dir == 1)
                    {
                        activeSliceIdx = (activeSliceIdx - 1 + sliceCount) % sliceCount;
                        movingForward = false;
                    }
                    else if (dir == 2)
                    {
                        if (movingForward)
                        {
                            if (activeSliceIdx + 1 < sliceCount)
                            {
                                ++activeSliceIdx;
                            }
                            else
                            {
                                // Llego al final del ultimo slice: rebota hacia atras
                                movingForward = false;
                            }
                        }
                        else
                        {
                            if (activeSliceIdx > 0)
                            {
                                --activeSliceIdx;
                            }
                            else
                            {
                                // Llego al principio del primer slice: rebota hacia delante
                                movingForward = true;
                            }
                        }
                    }
                    else
                    {
                        activeSliceIdx = (activeSliceIdx + 1) % sliceCount;
                        movingForward = true;
                    }

                    const double st01 = std::clamp (static_cast<double> (table->markers[static_cast<size_t> (activeSliceIdx)]), 0.0, 1.0);
                    const double en01 = std::clamp (static_cast<double> (table->markers[static_cast<size_t> (activeSliceIdx + 1)]), st01 + 1.0e-5, 1.0);
                    sliceStartSample = st01 * maxIdx;
                    sliceEndSample = std::max (sliceStartSample + 1.0, en01 * maxIdx);
                    pos = movingForward ? sliceStartSample : sliceEndSample;
                    sliceElapsedSec = 0.0;
                    curInc = computeSliceInc (activeSliceIdx);
                }
                else
                {
                    // Modo Keys / Audicion
                    if (dir == 2 && movingForward)
                    {
                        pos = std::clamp (sliceEndSample - (pos - sliceEndSample), sliceStartSample, sliceEndSample);
                        movingForward = false;
                    }
                    else
                    {
                        reset();
                        break;
                    }
                }
            }

            float fL = 0.0f, fR = 0.0f;
            filter.processStereo (static_cast<double> (mixL * static_cast<float> (sliceFadeGain)),
                                  static_cast<double> (mixR * static_cast<float> (sliceFadeGain)), fL, fR);

            curGLL += dGLL; curGLR += dGLR; curGRL += dGRL; curGRR += dGRR;
            const float panL = curGLL * fL + curGLR * fR;
            const float panR = curGRL * fL + curGRR * fR;

            const float g = env * velGain * vol * gainLin;
            outL[startPos + i] += panL * g;
            if (outR != nullptr)
                outR[startPos + i] += panR * g;
        }
    }

    void prepareWarpBuffers (double sr)
    {
        preparedSr = sr;
        stretch.presetCheaper (2, static_cast<float> (sr));
        stretchInLatency = stretch.inputLatency();

        inBufL.assign (kMaxWarpIn, 0.0f);
        inBufR.assign (kMaxWarpIn, 0.0f);
        outBufL.assign (kMaxWarpOut, 0.0f);
        outBufR.assign (kMaxWarpOut, 0.0f);

        const int maxSeek = std::max (8192, stretch.outputSeekLength (4.0f) + 256);
        seekBufL.assign (static_cast<size_t> (maxSeek), 0.0f);
        seekBufR.assign (static_cast<size_t> (maxSeek), 0.0f);
    }

    double computeWarpSpeedRate (const SamplerParams& p) const noexcept
    {
        double tempoRatio = 1.0;
        const bool syncOn = (p.bpmSync != nullptr) && (p.bpmSync->load (std::memory_order_relaxed) > 0.5f);
        if (syncOn && data != nullptr && data->detectedBpm > 1.0f && p.hostBpm != nullptr)
        {
            const double dawBpm = std::clamp (static_cast<double> (p.hostBpm->load (std::memory_order_relaxed)), 20.0, 300.0);
            tempoRatio = dawBpm / static_cast<double> (data->detectedBpm);
        }
        return std::clamp (tempoRatio * (data->sampleRate / hostSr), 0.05, 4.0);
    }

    void updateFilterAndDisplay (const SamplerParams& params, int ftype, double cutBase, double reso, double envAmt, double keyTrack,
                                 float fenv, bool publishDisplays, FilterDisplayState* dispFilter) noexcept
    {
        const double mod = std::pow (2.0, envAmt * 7.0 * static_cast<double> (fenv));
        const double keyOctaves = ((static_cast<double> (baseNote) - 60.0) / 12.0) * keyTrack;
        const double fc = std::clamp (cutBase * mod * std::exp2 (keyOctaves), 20.0, 0.45 * hostSr);
        filter.setCustomStore (params.customStore);
        const double morphVal = (params.morph != nullptr) ? static_cast<double> (params.morph->load (std::memory_order_relaxed)) : 0.0;
        filter.setCustomMorph (morphVal);
        filter.setParams (ftype, fc, reso);

        if (publishDisplays && dispFilter != nullptr)
        {
            dispFilter->cutoff.store (static_cast<float> (fc), std::memory_order_relaxed);
            dispFilter->reso.store (static_cast<float> (reso), std::memory_order_relaxed);
            dispFilter->morph.store (static_cast<float> (morphVal), std::memory_order_relaxed);
            dispFilter->writes.fetch_add (1, std::memory_order_relaxed);
        }
    }

    static bool stepSamplePos (double& curPos, double step, bool& fwd, int dir, bool loopOn, bool oneShot,
                               double sIdx, double lStart, double lEnd, double maxIdx) noexcept
    {
        if (dir == 1)
        {
            curPos -= step;
            if (loopOn && ! oneShot)
            {
                if (curPos < lStart)
                    curPos = lEnd - std::fmod (lStart - curPos, std::max (1.0, lEnd - lStart));
            }
            else if (curPos <= sIdx)
            {
                return true;
            }
        }
        else if (dir == 2)
        {
            const double boundMin = (loopOn && ! oneShot) ? lStart : sIdx;
            const double boundMax = (loopOn && ! oneShot) ? lEnd   : maxIdx;

            if (fwd)
            {
                curPos += step;
                if (curPos >= boundMax)
                {
                    curPos = boundMax - (curPos - boundMax);
                    fwd = false;
                }
            }
            else
            {
                curPos -= step;
                if (curPos <= boundMin)
                {
                    if (loopOn && ! oneShot)
                    {
                        curPos = boundMin + (boundMin - curPos);
                        fwd = true;
                    }
                    else
                    {
                        return true;
                    }
                }
            }
        }
        else
        {
            curPos += step;
            if (loopOn && ! oneShot)
            {
                if (curPos >= lEnd)
                    curPos = lStart + std::fmod (curPos - lStart, std::max (1.0, lEnd - lStart));
            }
            else if (curPos >= maxIdx)
            {
                return true;
            }
        }
        return false;
    }

    inline void readInterpolated (double idx, const float* src0, const float* src1, float& outL, float& outR) const noexcept
    {
        const int i0 = std::clamp (static_cast<int> (idx), 0, data->numSamples - 1);
        const int i1 = std::min (i0 + 1, data->numSamples - 1);
        const float fr = static_cast<float> (std::clamp (idx - static_cast<double> (i0), 0.0, 1.0));
        outL = src0[i0] + (src0[i1] - src0[i0]) * fr;
        outR = src1[i0] + (src1[i1] - src1[i0]) * fr;
    }

    void resetWsolaState() noexcept
    {
        grainPhase = 0.0;
        grainReadA = pos;
        grainReadB = pos;
    }

    double wrapGrainCursor (double idx, double sIdx, double lStart, double lEnd, double maxIdx,
                            int dir, bool loopOn, bool oneShot) const noexcept
    {
        if (loopOn && ! oneShot)
        {
            const double span = std::max (1.0, lEnd - lStart);
            while (idx >= lEnd)   idx -= span;
            while (idx < lStart)  idx += span;
            return idx;
        }
        const double minB = (dir == 1 || dir == 2) ? sIdx : 0.0;
        return std::clamp (idx, minB, maxIdx);
    }

    double findBestWsolaOffset (double anchorPos, double otherPos,
                                const float* src0, const float* src1,
                                double sIdx, double lStart, double lEnd, double maxIdx,
                                int dir, bool loopOn, bool oneShot) const noexcept
    {
        if (data->numSamples < 256)
            return anchorPos;

        const double minB = (loopOn && ! oneShot) ? lStart : ((dir == 1 || dir == 2) ? sIdx : 0.0);
        const double maxB = (loopOn && ! oneShot) ? lEnd   : maxIdx;
        if (maxB - minB < 128.0)
            return anchorPos;

        const int anchorI = std::clamp (static_cast<int> (anchorPos), 0, data->numSamples - 1);
        const int otherI  = std::clamp (static_cast<int> (otherPos), 0, data->numSamples - 1);
        const bool stereo = (data->numChannels > 1);

        int bestDelta = 0;
        float bestCorr = -1.0e30f;

        for (int delta = -48; delta <= 48; delta += 4)
        {
            const int baseA = anchorI + delta;
            if (baseA < static_cast<int> (minB) || baseA + 20 >= static_cast<int> (maxB) || otherI + 20 >= data->numSamples)
                continue;

            float corr = 0.0f;
            for (int k = 0; k <= 20; k += 4)
            {
                float a = src0[baseA + k];
                float b = src0[otherI + k];
                if (stereo)
                {
                    a = 0.5f * (a + src1[baseA + k]);
                    b = 0.5f * (b + src1[otherI + k]);
                }
                corr += a * b;
            }
            if (corr > bestCorr)
            {
                bestCorr = corr;
                bestDelta = delta;
            }
        }

        return std::clamp (anchorPos + static_cast<double> (bestDelta), minB, maxB);
    }

    int renderWsolaSubChunk (int sub, int warpMode, double speedRate, double pitchRatio,
                             int dir, bool loopOn, bool oneShot,
                             double sIdx, double lStart, double lEnd, double maxIdx,
                             const float* src0, const float* src1, bool& finishedAfterChunk) noexcept
    {
        const double grainMs = (warpMode == 0) ? 24.0 : 56.0;
        const double grainLen = std::max (64.0, hostSr * (grainMs / 1000.0));
        const double phaseInc = 1.0 / grainLen;
        const double pitchStep = speedRate * pitchRatio;
        const bool useCorrelation = (warpMode == 1);

        finishedAfterChunk = false;

        for (int i = 0; i < sub; ++i)
        {
            const float pA = static_cast<float> (grainPhase);
            const float pB = (pA >= 0.5f) ? (pA - 0.5f) : (pA + 0.5f);
            const float wA = 0.5f * (1.0f - std::cos (static_cast<float> (2.0 * ns_dsp::kPi) * pA));
            const float wB = 0.5f * (1.0f - std::cos (static_cast<float> (2.0 * ns_dsp::kPi) * pB));

            float aL = 0.0f, aR = 0.0f, bL = 0.0f, bR = 0.0f;
            readInterpolated (grainReadA, src0, src1, aL, aR);
            readInterpolated (grainReadB, src0, src1, bL, bR);

            outBufL[static_cast<size_t> (i)] = aL * wA + bL * wB;
            outBufR[static_cast<size_t> (i)] = aR * wA + bR * wB;

            const double dirSign = (dir == 1 || (dir == 2 && ! movingForward)) ? -1.0 : 1.0;
            grainReadA = wrapGrainCursor (grainReadA + dirSign * pitchStep, sIdx, lStart, lEnd, maxIdx, dir, loopOn, oneShot);
            grainReadB = wrapGrainCursor (grainReadB + dirSign * pitchStep, sIdx, lStart, lEnd, maxIdx, dir, loopOn, oneShot);

            if (stepSamplePos (pos, speedRate, movingForward, dir, loopOn, oneShot, sIdx, lStart, lEnd, maxIdx))
            {
                finishedAfterChunk = true;
                return i + 1;
            }

            const double prevPh = grainPhase;
            grainPhase += phaseInc;

            if (prevPh < 0.5 && grainPhase >= 0.5)
            {
                grainReadB = useCorrelation
                                 ? findBestWsolaOffset (pos, grainReadA, src0, src1, sIdx, lStart, lEnd, maxIdx, dir, loopOn, oneShot)
                                 : pos;
            }

            if (grainPhase >= 1.0)
            {
                grainPhase -= 1.0;
                grainReadA = useCorrelation
                                 ? findBestWsolaOffset (pos, grainReadB, src0, src1, sIdx, lStart, lEnd, maxIdx, dir, loopOn, oneShot)
                                 : pos;
            }
        }
        return sub;
    }

    void primeProStretch (double speedRate, int dir, double sIdx, double lStart, double lEnd,
                          double maxIdx, bool loopOn, bool oneShot) noexcept
    {
        stretch.reset();
        stretchInAccum = 0.0;
        stretchInputEnded = false;
        stretchTailRemaining = 0;

        if (data == nullptr || data->numSamples < 8 || seekBufL.empty())
            return;

        int seekLen = stretch.outputSeekLength (static_cast<float> (speedRate));
        seekLen = std::clamp (seekLen, 0, static_cast<int> (seekBufL.size()));
        if (seekLen <= 0)
            return;

        const float* src0 = data->ch0.data();
        const float* src1 = (data->numChannels > 1) ? data->ch1.data() : src0;
        const int preRoll = std::min (stretchInLatency, seekLen);
        const double dirSign = (dir == 1) ? -1.0 : 1.0;

        for (int k = 0; k < preRoll; ++k)
        {
            const double idx = pos - dirSign * static_cast<double> (preRoll - k);
            if (idx >= 0.0 && idx <= maxIdx)
                readInterpolated (idx, src0, src1, seekBufL[static_cast<size_t> (k)], seekBufR[static_cast<size_t> (k)]);
            else
                seekBufL[static_cast<size_t> (k)] = seekBufR[static_cast<size_t> (k)] = 0.0f;
        }

        for (int k = preRoll; k < seekLen; ++k)
        {
            if (! stretchInputEnded)
            {
                readInterpolated (pos, src0, src1, seekBufL[static_cast<size_t> (k)], seekBufR[static_cast<size_t> (k)]);
                if (stepSamplePos (pos, 1.0, movingForward, dir, loopOn, oneShot, sIdx, lStart, lEnd, maxIdx))
                {
                    stretchInputEnded = true;
                    stretchTailRemaining = stretch.outputLatency() + 64;
                }
            }
            else
            {
                seekBufL[static_cast<size_t> (k)] = seekBufR[static_cast<size_t> (k)] = 0.0f;
            }
        }

        float* seekPtrs[2] = { seekBufL.data(), seekBufR.data() };
        stretch.outputSeek (seekPtrs, seekLen);
    }

    int renderProSubChunk (int sub, double speedRate, double semis, double formAmt,
                           int dir, bool loopOn, bool oneShot,
                           double sIdx, double lStart, double lEnd, double maxIdx,
                           const float* src0, const float* src1, bool& finishedAfterChunk) noexcept
    {
        finishedAfterChunk = false;

        stretch.setTransposeSemitones (static_cast<float> (semis));
        stretch.setFormantBase (0.0f);
        stretch.setFormantSemitones (static_cast<float> (semis * (1.0 - formAmt)), true);

        stretchInAccum += static_cast<double> (sub) * speedRate;
        const int inCount = std::clamp (static_cast<int> (std::floor (stretchInAccum)), 0, kMaxWarpIn);
        stretchInAccum -= static_cast<double> (inCount);

        for (int k = 0; k < inCount; ++k)
        {
            if (! stretchInputEnded)
            {
                readInterpolated (pos, src0, src1, inBufL[static_cast<size_t> (k)], inBufR[static_cast<size_t> (k)]);
                if (stepSamplePos (pos, 1.0, movingForward, dir, loopOn, oneShot, sIdx, lStart, lEnd, maxIdx))
                {
                    stretchInputEnded = true;
                    stretchTailRemaining = stretch.outputLatency() + 64;
                }
            }
            else
            {
                inBufL[static_cast<size_t> (k)] = 0.0f;
                inBufR[static_cast<size_t> (k)] = 0.0f;
            }
        }

        float* inPtrs[2]  = { inBufL.data(), inBufR.data() };
        float* outPtrs[2] = { outBufL.data(), outBufR.data() };
        stretch.process (inPtrs, inCount, outPtrs, sub);

        if (stretchInputEnded)
        {
            stretchTailRemaining -= sub;
            if (stretchTailRemaining <= 0)
                finishedAfterChunk = true;
        }

        return sub;
    }

    std::shared_ptr<const SamplerData> data;
    double hostSr = 44100.0;
    double preparedSr = 0.0;
    double pos = 0.0;
    int baseNote = 60;
    float velGain = 0.0f;
    ns_dsp::Env ampEnv, filtEnv;
    CreativeFilter filter;
    bool active = false;
    bool movingForward = true;

    // Estado del modo SLICER
    bool sliceModeActive = false;
    int slicePlayMode = 0;
    int activeSliceIdx = -1;
    int prevReportedSlice = -1;
    double sliceStartSample = 0.0;
    double sliceEndSample = 0.0;
    double sliceElapsedSec = 0.0;
    bool sliceChoking = false;
    double sliceFadeGain = 1.0;
    double sliceFadeInGain = 0.0;
    uint32_t mySliceGen = 0u;
    uint32_t myNoteSeq = 0u;

    // Streaming continuo Slicer (STRETCH / LOCK)
    bool slicerStretchActive = false;
    int slicerStretchMode = 0;
    int slicerLoopDir = 0;
    bool slicerLoopForward = true;
    double slicerStretchPos = 0.0;
    double slicerNoteOnGain = 0.0;
    double slicerLastPitchSemis = 0.0;
    double slicerLastFormAmt = 0.0;

    // Crossfade dual Slicer REPITCH
    RepitchSlot repitchFadeSlot;
    double repitchXfade = 1.0;

    bool wasWarpActive = false;
    int lastWarpMode = -1;

    // Estado ligero para modos Beats / Tones (WSOLA sin FFT)
    double grainPhase = 0.0;
    double grainReadA = 0.0;
    double grainReadB = 0.0;

    // Estado SignalsmithStretch para modo Pro y Slicer STRETCH/LOCK
    signalsmith::stretch::SignalsmithStretch<float> stretch;
    int stretchInLatency = 0;
    double stretchInAccum = 0.0;
    bool stretchInputEnded = false;
    int stretchTailRemaining = 0;
    std::vector<float> inBufL, inBufR, outBufL, outBufR, seekBufL, seekBufR;

    float panSmooth = 0.0f;
    float panGLL = 1.0f, panGLR = 0.0f, panGRL = 0.0f, panGRR = 1.0f;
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
            filter.prepare (sr);
            prepareWarpBuffers (sr);
        }
    }

    void setData (std::shared_ptr<const SamplerData> newData) { data = std::move (newData); }

    void startAuditionSlice (int sliceIdx, float velocity, const SamplerParams& p)
    {
        SamplerParams ap = p;
        ap.isAudition = true;
        startNote (sliceIdx, velocity, ap);
    }

    void stopAuditionSoftly() noexcept
    {
        if (active)
            sliceChoking = true;
    }

    void startNote (int midiNote, float velocity, const SamplerParams& p)
    {
        if (data == nullptr || data->numSamples < 8)
        {
            reset();
            return;
        }

        const bool wantSlicer = p.isAudition
                                || ((p.slicerOn != nullptr) && (p.slicerOn->load (std::memory_order_relaxed) > 0.5f));
        const SliceTable* sliceTable = (wantSlicer && p.sliceSlot != nullptr) ? p.sliceSlot->load() : nullptr;

        if (wantSlicer && sliceTable != nullptr && sliceTable->count >= SliceTable::kMinSlices)
        {
            const int sMode = p.isAudition
                                  ? 1
                                  : ((p.slicerMode != nullptr) ? std::clamp (static_cast<int> (p.slicerMode->load (std::memory_order_relaxed)), 0, 1) : 0);
            const int baseMap = (p.slicerBase != nullptr)
                                    ? std::clamp (static_cast<int> (std::round (p.slicerBase->load (std::memory_order_relaxed))), 0, 127)
                                    : 60;
            const int dir = (p.dirMode != nullptr)
                                ? std::clamp (static_cast<int> (p.dirMode->load (std::memory_order_relaxed)), 0, 2)
                                : 0;
            const bool choke = (! p.isAudition)
                               && ((p.slicerChoke == nullptr) || (p.slicerChoke->load (std::memory_order_relaxed) > 0.5f));

            int initSlice = 0;
            if (p.isAudition)
            {
                initSlice = std::clamp (midiNote, 0, sliceTable->count - 1);
            }
            else if (sMode == 1)
            {
                initSlice = midiNote - baseMap;
                if (initSlice < 0 || initSlice >= sliceTable->count)
                {
                    reset();
                    return;
                }
            }
            else
            {
                initSlice = (dir == 1) ? (sliceTable->count - 1) : 0;
            }

            if (choke && p.slicerVoiceGen != nullptr)
                mySliceGen = p.slicerVoiceGen->fetch_add (1, std::memory_order_relaxed) + 1u;
            else
                mySliceGen = 0u;

            if (! p.isAudition && p.sliceSlot != nullptr)
                myNoteSeq = p.sliceSlot->lastNoteSeq.fetch_add (1, std::memory_order_relaxed) + 1u;
            else
                myNoteSeq = 0u;

            baseNote = p.isAudition ? 60 : midiNote;
            velGain = velocity * 0.45f;
            active = true;
            sliceModeActive = true;
            slicePlayMode = sMode;
            activeSliceIdx = initSlice;
            prevReportedSlice = initSlice;
            sliceElapsedSec = 0.0;
            sliceChoking = false;
            sliceFadeGain = 1.0;
            sliceFadeInGain = 0.0;
            repitchFadeSlot.active = false;
            repitchXfade = 1.0;

            const double maxIdx = static_cast<double> (data->numSamples - 1);
            const double st01 = std::clamp (static_cast<double> (sliceTable->markers[static_cast<size_t> (initSlice)]), 0.0, 1.0);
            const double en01 = std::clamp (static_cast<double> (sliceTable->markers[static_cast<size_t> (initSlice + 1)]), st01 + 1.0e-5, 1.0);
            sliceStartSample = st01 * maxIdx;
            sliceEndSample = std::max (sliceStartSample + 1.0, en01 * maxIdx);

            movingForward = (dir != 1);
            pos = (dir == 1) ? sliceEndSample : sliceStartSample;

            slicerStretchActive = false;
            slicerStretchMode = (p.sliceSlot != nullptr)
                                    ? std::clamp (p.sliceSlot->pitchMode.load (std::memory_order_relaxed), 0, 2)
                                    : 0;
            slicerLoopForward = (dir != 1);
            slicerLoopDir = dir;
            slicerStretchPos = (dir == 1) ? maxIdx : 0.0;
            slicerNoteOnGain = 0.0;
            slicerLastPitchSemis = 0.0;
            slicerLastFormAmt = 0.0;

            const float basePan = (p.pan != nullptr) ? p.pan->load (std::memory_order_relaxed) : 0.0f;
            const float slicePan = sliceTable->meta[static_cast<size_t> (initSlice)].pan;
            panSmooth = std::clamp (basePan + slicePan, -1.0f, 1.0f);
            ns_dsp::computeStereoPanMatrix (panSmooth, panGLL, panGLR, panGRL, panGRR);

            filter.reset();
            ampEnv.setParameters (p.attack->load(), p.decay->load(), p.sustain->load(), p.release->load());
            filtEnv.setParameters (p.fattack->load(), p.fdecay->load(), p.fsustain->load(), p.frelease->load());
            ampEnv.noteOn();
            filtEnv.noteOn();

            wasWarpActive = false;
            stretchInputEnded = false;
            stretchTailRemaining = 0;

            if (sMode == 0 && slicerStretchMode != 2)
            {
                if (preparedSr != hostSr)
                    prepareWarpBuffers (hostSr);

                const double oct  = (p.oct  != nullptr) ? static_cast<double> (p.oct->load (std::memory_order_relaxed))  : 0.0;
                const double semi = (p.semi != nullptr) ? static_cast<double> (p.semi->load (std::memory_order_relaxed)) : 0.0;
                const double fine = (p.fine != nullptr) ? static_cast<double> (p.fine->load (std::memory_order_relaxed)) : 0.0;
                const double sliceTune = static_cast<double> (sliceTable->meta[static_cast<size_t> (initSlice)].tuneSemis);
                const double initSemis = std::clamp ((static_cast<double> (baseNote) - 60.0) + oct * 12.0 + semi + fine / 100.0 + sliceTune, -48.0, 48.0);
                const double formParam = (p.formants != nullptr)
                                             ? std::clamp (static_cast<double> (p.formants->load (std::memory_order_relaxed)), 0.0, 1.0)
                                             : 1.0;
                const double initFormAmt = (slicerStretchMode == 1) ? formParam : 0.0;
                const double inRate = computeSlicerSyncInRate (p, maxIdx);

                slicerStretchPos = (dir == 1) ? maxIdx : 0.0;
                slicerLoopForward = (dir != 1);
                primeSlicerLoopStretch (slicerStretchPos, dir == 1, inRate, maxIdx, initSemis, initFormAmt);
                slicerStretchActive = true;
            }

            if (p.isAudition)
            {
                if (p.sliceSlot != nullptr)
                {
                    p.sliceSlot->auditionActiveSlice.store (activeSliceIdx, std::memory_order_relaxed);
                    p.sliceSlot->auditionPlayhead01.store (static_cast<float> (std::clamp (pos / std::max (1.0, maxIdx), 0.0, 1.0)),
                                                           std::memory_order_relaxed);
                }
            }
            else
            {
                if (p.dispActiveSlice != nullptr)
                    p.dispActiveSlice->store (activeSliceIdx, std::memory_order_relaxed);
                if (p.dispPlayhead01 != nullptr)
                {
                    const double visPos = slicerStretchActive ? slicerStretchPos : pos;
                    p.dispPlayhead01->store (static_cast<float> (std::clamp (visPos / std::max (1.0, maxIdx), 0.0, 1.0)),
                                             std::memory_order_relaxed);
                }
            }
            return;
        }

        // Modo Sampler clasico
        sliceModeActive = false;
        sliceChoking = false;
        slicerStretchActive = false;
        repitchFadeSlot.active = false;
        activeSliceIdx = -1;

        if (p.sliceSlot != nullptr)
            myNoteSeq = p.sliceSlot->lastNoteSeq.fetch_add (1, std::memory_order_relaxed) + 1u;
        else
            myNoteSeq = 0u;

        baseNote = midiNote;
        velGain = velocity * 0.45f;
        active = true;
        filter.reset();

        panSmooth = (p.pan != nullptr) ? p.pan->load (std::memory_order_relaxed) : 0.0f;
        ns_dsp::computeStereoPanMatrix (panSmooth, panGLL, panGLR, panGRL, panGRR);

        ampEnv.setParameters (p.attack->load(), p.decay->load(), p.sustain->load(), p.release->load());
        filtEnv.setParameters (p.fattack->load(), p.fdecay->load(), p.fsustain->load(), p.frelease->load());
        ampEnv.noteOn();
        filtEnv.noteOn();

        const double start01  = (p.start != nullptr)     ? static_cast<double> (p.start->load()) : 0.0;
        const double lStart01 = (p.loopStart != nullptr) ? static_cast<double> (p.loopStart->load()) : 0.0;
        const double lEnd01   = (p.loopEnd != nullptr)   ? static_cast<double> (p.loopEnd->load()) : 1.0;
        const int dir         = (p.dirMode != nullptr)   ? static_cast<int> (p.dirMode->load()) : 0;
        const bool isLoop     = (p.loopOn != nullptr)    && (p.loopOn->load() > 0.5f);
        const bool oneShot    = (p.oneShot != nullptr)   && (p.oneShot->load() > 0.5f);

        const double maxIdx = static_cast<double> (data->numSamples - 1);
        const double sIdx   = std::clamp (start01, 0.0, 0.98) * maxIdx;
        double lStart       = std::clamp (lStart01, 0.0, 0.98) * maxIdx;
        double lEnd         = std::clamp (lEnd01, 0.02, 1.0) * maxIdx;
        if (lEnd < lStart + 64.0)
            lEnd = std::min (maxIdx, lStart + 64.0);

        if (dir == 1)
        {
            pos = (isLoop && ! oneShot) ? lEnd : maxIdx;
            movingForward = false;
        }
        else
        {
            pos = sIdx;
            movingForward = true;
        }

        const bool warpActive = (p.warpOn != nullptr) && (p.warpOn->load (std::memory_order_relaxed) > 0.5f);
        const int warpMode    = (p.warpMode != nullptr) ? static_cast<int> (p.warpMode->load (std::memory_order_relaxed)) : 2;
        wasWarpActive = warpActive;
        lastWarpMode = warpMode;
        stretchInputEnded = false;
        stretchTailRemaining = 0;

        if (warpActive)
        {
            if (warpMode == 2)
            {
                const double speedRate = computeWarpSpeedRate (p);
                primeProStretch (speedRate, dir, sIdx, lStart, lEnd, maxIdx, isLoop, oneShot);
            }
            else
            {
                resetWsolaState();
            }
        }
    }

    void noteOff (bool allowTailOff, const SamplerParams& p)
    {
        if (! active)
            return;

        if (sliceModeActive)
        {
            if (! allowTailOff)
            {
                reset();
                return;
            }

            // Audicion UI: corte suave de 3 ms si se suelta el clic
            if (p.isAudition)
            {
                sliceChoking = true;
                return;
            }

            // Notas MIDI normales en Slicer: respetar 1-SHOT en Keys; en el resto usar ampEnv/filtEnv RELEASE
            const bool oneShot = (p.oneShot != nullptr) && (p.oneShot->load (std::memory_order_relaxed) > 0.5f);
            if (slicePlayMode == 1 && oneShot)
                return;

            ampEnv.noteOff();
            filtEnv.noteOff();
            return;
        }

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
        sliceModeActive = false;
        sliceChoking = false;
        slicerStretchActive = false;
        repitchFadeSlot.active = false;
        repitchXfade = 1.0;
        activeSliceIdx = -1;
        prevReportedSlice = -1;
        sliceFadeGain = 1.0;
        sliceFadeInGain = 0.0;
        slicerNoteOnGain = 0.0;
        slicerLastPitchSemis = 0.0;
        slicerLastFormAmt = 0.0;
        mySliceGen = 0u;
        myNoteSeq = 0u;
        wasWarpActive = false;
        stretchInputEnded = false;
        stretchTailRemaining = 0;
        ampEnv.reset();
        filtEnv.reset();
        filter.reset();
        panSmooth = 0.0f;
        panGLL = 1.0f; panGLR = 0.0f; panGRL = 0.0f; panGRR = 1.0f;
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

        const bool isOn = p.isAudition
                          || ((p.on != nullptr) && (p.on->load (std::memory_order_relaxed) > 0.5f));
        if (! isOn)
        {
            reset();
            return;
        }

        ampEnv.setParameters (p.attack->load(), p.decay->load(), p.sustain->load(), p.release->load());
        filtEnv.setParameters (p.fattack->load(), p.fdecay->load(), p.fsustain->load(), p.frelease->load());

        const float vol     = p.isAudition ? 0.90f : p.vol->load (std::memory_order_relaxed);
        const float gainDb  = (p.sliceSlot != nullptr) ? p.sliceSlot->sampleGainDb.load (std::memory_order_relaxed) : 0.0f;
        const float gainLin = ns_dsp::dbToGainClamped (gainDb);

        const double oct     = static_cast<double> (p.oct->load());
        const double semi    = static_cast<double> (p.semi->load());
        const double fine    = static_cast<double> (p.fine->load());
        const int dir        = std::clamp (static_cast<int> (p.dirMode->load()), 0, 2);
        const bool loopOn    = p.loopOn->load() > 0.5f;
        const bool oneShot   = p.oneShot->load() > 0.5f;

        const int ftype       = static_cast<int> (p.ftype->load());
        const double cutBase  = static_cast<double> (p.cutoff->load());
        const double reso     = static_cast<double> (p.resonance->load());
        const double envAmt   = static_cast<double> (p.envamt->load());
        const double keyTrack = (p.keytrack != nullptr) ? static_cast<double> (p.keytrack->load (std::memory_order_relaxed)) : 0.0;
        const double driveDb  = (p.drive != nullptr)    ? static_cast<double> (p.drive->load (std::memory_order_relaxed))    : 0.0;
        filter.setDrive (driveDb);

        const float basePan = (p.pan != nullptr) ? p.pan->load (std::memory_order_relaxed) : 0.0f;
        float slicePanOffset = 0.0f;
        if (sliceModeActive && p.sliceSlot != nullptr)
        {
            if (const SliceTable* tbl = p.sliceSlot->load())
            {
                if (activeSliceIdx >= 0 && activeSliceIdx < tbl->count)
                    slicePanOffset = tbl->meta[static_cast<size_t> (activeSliceIdx)].pan;
            }
        }
        const float targetPan = std::clamp (basePan + slicePanOffset, -1.0f, 1.0f);
        const float panAlpha = 1.0f - std::exp (-static_cast<float> (chunk) / (0.012f * static_cast<float> (hostSr)));
        panSmooth += (targetPan - panSmooth) * panAlpha;
        if (std::abs (targetPan - panSmooth) < 1.0e-4f)
            panSmooth = targetPan;

        float tGLL = 1.0f, tGLR = 0.0f, tGRL = 0.0f, tGRR = 1.0f;
        ns_dsp::computeStereoPanMatrix (panSmooth, tGLL, tGLR, tGRL, tGRR);
        const float invChunk = 1.0f / static_cast<float> (std::max (1, chunk));
        const float dGLL = (tGLL - panGLL) * invChunk;
        const float dGLR = (tGLR - panGLR) * invChunk;
        const float dGRL = (tGRL - panGRL) * invChunk;
        const float dGRR = (tGRR - panGRR) * invChunk;
        float curGLL = panGLL, curGLR = panGLR, curGRL = panGRL, curGRR = panGRR;

        const double maxIdx = static_cast<double> (data->numSamples - 1);
        const float* src0 = data->ch0.data();
        const float* src1 = (data->numChannels > 1) ? data->ch1.data() : src0;
        float* outL = out.getWritePointer (0);
        float* outR = (out.getNumChannels() > 1) ? out.getWritePointer (1) : nullptr;

        if (sliceModeActive)
        {
            renderSlicerChunk (p, vol, gainLin, oct, semi, fine, dir, ftype, cutBase, reso, envAmt, keyTrack,
                               maxIdx, src0, src1, outL, outR, startPos, chunk,
                               dGLL, dGLR, dGRL, dGRR, curGLL, curGLR, curGRL, curGRR,
                               publishDisplays);

            if (isActive())
            {
                panGLL = tGLL;
                panGLR = tGLR;
                panGRL = tGRL;
                panGRR = tGRR;
            }

            const double visPos = slicerStretchActive ? slicerStretchPos : pos;
            const float normPos = active ? static_cast<float> (std::clamp (visPos / std::max (1.0, maxIdx), 0.0, 1.0)) : -1.0f;

            if (p.isAudition)
            {
                if (p.sliceSlot != nullptr)
                {
                    p.sliceSlot->auditionPlayhead01.store (normPos, std::memory_order_relaxed);
                    p.sliceSlot->auditionActiveSlice.store (active ? activeSliceIdx : -1, std::memory_order_relaxed);
                }
            }
            else if (publishDisplays && ownsMainPlayhead (p))
            {
                if (p.dispPlayhead01 != nullptr)
                    p.dispPlayhead01->store (normPos, std::memory_order_relaxed);
                if (p.dispActiveSlice != nullptr)
                    p.dispActiveSlice->store (active ? activeSliceIdx : -1, std::memory_order_relaxed);
            }
            return;
        }

        const double sIdx   = std::clamp (static_cast<double> (p.start->load()), 0.0, 0.98) * maxIdx;
        double lStart       = std::clamp (static_cast<double> (p.loopStart->load()), 0.0, 0.98) * maxIdx;
        double lEnd         = std::clamp (static_cast<double> (p.loopEnd->load()), 0.02, 1.0) * maxIdx;
        if (lEnd < lStart + 64.0)
            lEnd = std::min (maxIdx, lStart + 64.0);

        const double semis = std::clamp ((static_cast<double> (baseNote) - 60.0) + oct * 12.0 + semi + fine / 100.0, -48.0, 48.0);
        const bool warpActive = (p.warpOn != nullptr) && (p.warpOn->load (std::memory_order_relaxed) > 0.5f);
        const int warpMode    = (p.warpMode != nullptr) ? std::clamp (static_cast<int> (p.warpMode->load (std::memory_order_relaxed)), 0, 2) : 2;

        if (! warpActive)
        {
            wasWarpActive = false;
            const double inc = std::exp2 (semis / 12.0) * (data->sampleRate / hostSr);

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
                    updateFilterAndDisplay (p, ftype, cutBase, reso, envAmt, keyTrack, fenv, publishDisplays, p.dispFilter);

                float sL = 0.0f, sR = 0.0f;
                ns_dsp::readSampleHQ (pos, inc, src0, src1, data->numSamples, sL, sR);

                float fL = 0.0f, fR = 0.0f;
                filter.processStereo (static_cast<double> (sL), static_cast<double> (sR), fL, fR);

                curGLL += dGLL; curGLR += dGLR; curGRL += dGRL; curGRR += dGRR;
                const float panL = curGLL * fL + curGLR * fR;
                const float panR = curGRL * fL + curGRR * fR;

                const float g = env * velGain * vol * gainLin;
                outL[startPos + i] += panL * g;
                if (outR != nullptr)
                    outR[startPos + i] += panR * g;

                if (stepSamplePos (pos, inc, movingForward, dir, loopOn, oneShot, sIdx, lStart, lEnd, maxIdx))
                {
                    reset();
                    break;
                }
            }
        }
        else
        {
            if (preparedSr != hostSr)
                prepareWarpBuffers (hostSr);

            const double speedRate = computeWarpSpeedRate (p);

            if (! wasWarpActive || lastWarpMode != warpMode)
            {
                wasWarpActive = true;
                lastWarpMode = warpMode;
                stretchInputEnded = false;
                stretchTailRemaining = 0;

                if (warpMode == 2)
                    primeProStretch (speedRate, dir, sIdx, lStart, lEnd, maxIdx, loopOn, oneShot);
                else
                    resetWsolaState();
            }

            const double formAmt = (p.formants != nullptr)
                                       ? std::clamp (static_cast<double> (p.formants->load (std::memory_order_relaxed)), 0.0, 1.0)
                                       : 1.0;

            int offset = 0;
            while (offset < chunk && isActive())
            {
                const int sub = std::min (chunk - offset, kMaxWarpOut);
                bool finishedAfterChunk = false;
                int produced = sub;

                if (warpMode == 2)
                {
                    produced = renderProSubChunk (sub, speedRate, semis, formAmt,
                                                  dir, loopOn, oneShot, sIdx, lStart, lEnd, maxIdx,
                                                  src0, src1, finishedAfterChunk);
                }
                else
                {
                    const double pitchRatio = std::exp2 (semis / 12.0);
                    produced = renderWsolaSubChunk (sub, warpMode, speedRate, pitchRatio,
                                                    dir, loopOn, oneShot, sIdx, lStart, lEnd, maxIdx,
                                                    src0, src1, finishedAfterChunk);
                }

                for (int i = 0; i < produced; ++i)
                {
                    const float env  = ampEnv.getNextSample();
                    const float fenv = filtEnv.getNextSample();
                    if (! ampEnv.isActive())
                    {
                        reset();
                        break;
                    }

                    if (offset == 0 && i == 0)
                        updateFilterAndDisplay (p, ftype, cutBase, reso, envAmt, keyTrack, fenv, publishDisplays, p.dispFilter);

                    float fL = 0.0f, fR = 0.0f;
                    filter.processStereo (static_cast<double> (outBufL[static_cast<size_t> (i)]),
                                          static_cast<double> (outBufR[static_cast<size_t> (i)]), fL, fR);

                    curGLL += dGLL; curGLR += dGLR; curGRL += dGRL; curGRR += dGRR;
                    const float panL = curGLL * fL + curGLR * fR;
                    const float panR = curGRL * fL + curGRR * fR;

                    const float g = env * velGain * vol * gainLin;
                    outL[startPos + offset + i] += panL * g;
                    if (outR != nullptr)
                        outR[startPos + offset + i] += panR * g;
                }

                if (finishedAfterChunk)
                {
                    reset();
                    break;
                }

                offset += sub;
            }
        }

        if (isActive())
        {
            panGLL = tGLL;
            panGLR = tGLR;
            panGRL = tGRL;
            panGRR = tGRR;
        }

        if (publishDisplays && ownsMainPlayhead (p) && p.dispPlayhead01 != nullptr)
            p.dispPlayhead01->store (active ? static_cast<float> (std::clamp (pos / std::max (1.0, maxIdx), 0.0, 1.0)) : -1.0f,
                                     std::memory_order_relaxed);
    }

private:
    static constexpr int kMaxWarpOut = 256;
    static constexpr int kMaxWarpIn  = 2048;

    struct RepitchSlot
    {
        bool active = false;
        double pos = 0.0;
        double start = 0.0;
        double end = 0.0;
        double inc = 1.0;
        bool forward = true;
        double elapsedSec = 0.0;
    };

    bool ownsMainPlayhead (const SamplerParams& p) const noexcept
    {
        if (p.sliceSlot == nullptr || myNoteSeq == 0u)
            return true;
        return p.sliceSlot->lastNoteSeq.load (std::memory_order_relaxed) == myNoteSeq;
    }

    static int findSliceForPos01 (const SliceTable* table, float pos01) noexcept
    {
        if (table == nullptr || table->count < SliceTable::kMinSlices)
            return 0;
        const float p01 = std::clamp (pos01, 0.0f, 1.0f);
        for (int i = 0; i < table->count; ++i)
        {
            if (p01 < table->markers[static_cast<size_t> (i + 1)])
                return i;
        }
        return table->count - 1;
    }

    double computeLoopBeats() const noexcept
    {
        if (data == nullptr)
            return 4.0;
        if (data->detectedBeats >= 1)
            return static_cast<double> (data->detectedBeats);

        const double lenSec = (data->lengthSec > 0.0)
                                  ? data->lengthSec
                                  : (static_cast<double> (data->numSamples) / std::max (1.0, data->sampleRate));
        const double rawBeats = std::max (0.5, lenSec * 2.0);
        static constexpr double kMusicalBeats[] = { 1.0, 2.0, 4.0, 8.0, 16.0, 32.0 };
        double best = 4.0;
        double bestDist = 1.0e9;
        for (double cand : kMusicalBeats)
        {
            const double d = std::abs (rawBeats - cand);
            if (d < bestDist)
            {
                bestDist = d;
                best = cand;
            }
        }
        return best;
    }

    double computeSlicerSyncInRate (const SamplerParams& p, double maxIdx) const noexcept
    {
        if (data == nullptr || maxIdx < 1.0 || hostSr <= 0.0)
            return 1.0;

        const double bpm = (p.hostBpm != nullptr)
                               ? std::clamp (static_cast<double> (p.hostBpm->load (std::memory_order_relaxed)), 20.0, 300.0)
                               : 120.0;
        const double totalBeats = computeLoopBeats();
        const double loopSamplesHost = std::max (64.0, totalBeats * (60.0 / bpm) * hostSr);
        return std::clamp (maxIdx / loopSamplesHost, 0.20, 4.0);
    }

    void primeSlicerLoopStretch (double startSamplePos, bool reverse, double inRate, double maxIdx,
                                 double initSemis, double initFormAmt) noexcept
    {
        stretch.reset();
        stretchInAccum = 0.0;
        stretchInputEnded = false;
        stretchTailRemaining = 0;
        slicerNoteOnGain = 0.0;
        slicerLastPitchSemis = initSemis;
        slicerLastFormAmt = initFormAmt;

        if (data == nullptr || data->numSamples < 8 || seekBufL.empty())
            return;

        // Establecer pitch y formantes ANTES de outputSeek para evitar el subidon inicial
        stretch.setTransposeSemitones (static_cast<float> (initSemis));
        stretch.setFormantBase (0.0f);
        stretch.setFormantSemitones (static_cast<float> (initSemis * (1.0 - initFormAmt)), true);

        int seekLen = stretch.outputSeekLength (static_cast<float> (inRate));
        seekLen = std::clamp (seekLen, 0, static_cast<int> (seekBufL.size()));
        if (seekLen <= 0)
            return;

        const float* src0 = data->ch0.data();
        const float* src1 = (data->numChannels > 1) ? data->ch1.data() : src0;
        const int preRoll = std::min (stretchInLatency, seekLen);
        const double dirSign = reverse ? -1.0 : 1.0;

        // Zero-pad fuera de [0, maxIdx] (no envolver el final ruidoso del loop hacia el ataque)
        for (int k = 0; k < preRoll; ++k)
        {
            const double idx = startSamplePos - dirSign * static_cast<double> (preRoll - k);
            if (idx >= 0.0 && idx <= maxIdx)
                readInterpolated (idx, src0, src1, seekBufL[static_cast<size_t> (k)], seekBufR[static_cast<size_t> (k)]);
            else
                seekBufL[static_cast<size_t> (k)] = seekBufR[static_cast<size_t> (k)] = 0.0f;
        }

        double pCur = startSamplePos;
        bool fwdCur = ! reverse;
        for (int k = preRoll; k < seekLen; ++k)
        {
            readInterpolated (pCur, src0, src1, seekBufL[static_cast<size_t> (k)], seekBufR[static_cast<size_t> (k)]);
            pCur = advanceLoopStretchPos (pCur, fwdCur, slicerLoopDir, maxIdx);
        }

        slicerStretchPos = pCur;
        slicerLoopForward = fwdCur;

        float* seekPtrs[2] = { seekBufL.data(), seekBufR.data() };
        stretch.outputSeek (seekPtrs, seekLen);
    }

    static double advanceLoopStretchPos (double pCur, bool& fwdCur, int dir, double maxIdx) noexcept
    {
        if (dir == 1)
        {
            pCur -= 1.0;
            if (pCur < 0.0)
                pCur = maxIdx + std::fmod (pCur, std::max (1.0, maxIdx));
            return std::clamp (pCur, 0.0, maxIdx);
        }
        if (dir == 2)
        {
            if (fwdCur)
            {
                pCur += 1.0;
                if (pCur >= maxIdx)
                {
                    pCur = maxIdx - (pCur - maxIdx);
                    fwdCur = false;
                }
            }
            else
            {
                pCur -= 1.0;
                if (pCur <= 0.0)
                {
                    pCur = -pCur;
                    fwdCur = true;
                }
            }
            return std::clamp (pCur, 0.0, maxIdx);
        }
        pCur += 1.0;
        if (pCur >= maxIdx)
            pCur = std::fmod (pCur, std::max (1.0, maxIdx));
        return std::clamp (pCur, 0.0, maxIdx);
    }

    void renderSlicerStretchSync (const SamplerParams& p, const SliceTable* table, int curPitchMode,
                                  float vol, float gainLin, double oct, double semi, double fine, int dir,
                                  int ftype, double cutBase, double reso, double envAmt, double keyTrack,
                                  double maxIdx, const float* src0, const float* src1,
                                  float* outL, float* outR, int startPos, int chunk,
                                  float dGLL, float dGLR, float dGRL, float dGRR,
                                  float& curGLL, float& curGLR, float& curGRL, float& curGRR,
                                  bool publishDisplays) noexcept
    {
        if (preparedSr != hostSr)
            prepareWarpBuffers (hostSr);

        const double inRate = computeSlicerSyncInRate (p, maxIdx);
        const double sliceTune = (table != nullptr && activeSliceIdx >= 0 && activeSliceIdx < table->count)
                                     ? static_cast<double> (table->meta[static_cast<size_t> (activeSliceIdx)].tuneSemis)
                                     : 0.0;
        const double semis = std::clamp ((static_cast<double> (baseNote) - 60.0) + oct * 12.0 + semi + fine / 100.0 + sliceTune, -48.0, 48.0);
        const double formParam = (p.formants != nullptr)
                                     ? std::clamp (static_cast<double> (p.formants->load (std::memory_order_relaxed)), 0.0, 1.0)
                                     : 1.0;
        const double formAmt = (curPitchMode == 1) ? formParam : 0.0;

        if (! slicerStretchActive || slicerStretchMode != curPitchMode || slicerLoopDir != dir)
        {
            slicerStretchMode = curPitchMode;
            slicerLoopDir = dir;
            if (dir == 1)
                slicerLoopForward = false;
            else if (dir == 0)
                slicerLoopForward = true;
            primeSlicerLoopStretch (slicerStretchPos, ! slicerLoopForward, inRate, maxIdx, semis, formAmt);
            slicerStretchActive = true;
        }

        const double decay01 = (p.slicerDecay != nullptr)
                                   ? std::clamp (static_cast<double> (p.slicerDecay->load (std::memory_order_relaxed)), 0.0, 1.0)
                                   : 1.0;
        const bool fullDecay = (decay01 >= 0.995);
        const double decayTauSec = fullDecay ? 1.0e6 : (0.008 * std::pow (2.5 / 0.008, decay01));
        const double invSr = 1.0 / std::max (1.0, hostSr);
        const double noteOnRampStep = 1.0 / std::max (16.0, hostSr * 0.003); // 3 ms raised-cosine anti-burst
        const double microFadeOutStep = 1.0 / std::max (16.0, hostSr * 0.003);

        int offset = 0;
        while (offset < chunk && isActive())
        {
            const int sub = std::min (chunk - offset, kMaxWarpOut);

            stretch.setTransposeSemitones (static_cast<float> (semis));
            stretch.setFormantBase (0.0f);
            stretch.setFormantSemitones (static_cast<float> (semis * (1.0 - formAmt)), true);

            stretchInAccum += static_cast<double> (sub) * inRate;
            const int inCount = std::clamp (static_cast<int> (std::floor (stretchInAccum)), 0, kMaxWarpIn);
            stretchInAccum -= static_cast<double> (inCount);

            for (int k = 0; k < inCount; ++k)
            {
                readInterpolated (slicerStretchPos, src0, src1, inBufL[static_cast<size_t> (k)], inBufR[static_cast<size_t> (k)]);
                slicerStretchPos = advanceLoopStretchPos (slicerStretchPos, slicerLoopForward, dir, maxIdx);
            }

            float* inPtrs[2]  = { inBufL.data(), inBufR.data() };
            float* outPtrs[2] = { outBufL.data(), outBufR.data() };
            stretch.process (inPtrs, inCount, outPtrs, sub);

            if (table != nullptr && table->count >= SliceTable::kMinSlices)
            {
                const float normP = static_cast<float> (std::clamp (slicerStretchPos / std::max (1.0, maxIdx), 0.0, 1.0));
                const int newSlice = findSliceForPos01 (table, normP);
                if (newSlice != prevReportedSlice)
                {
                    prevReportedSlice = newSlice;
                    activeSliceIdx = newSlice;
                    sliceElapsedSec = 0.0;
                }
            }

            for (int i = 0; i < sub; ++i)
            {
                const float env  = ampEnv.getNextSample();
                const float fenv = filtEnv.getNextSample();
                if (! ampEnv.isActive())
                {
                    reset();
                    break;
                }

                if (offset == 0 && i == 0)
                    updateFilterAndDisplay (p, ftype, cutBase, reso, envAmt, keyTrack, fenv, publishDisplays, p.dispFilter);

                if (sliceChoking)
                {
                    sliceFadeGain -= microFadeOutStep;
                    if (sliceFadeGain <= 0.0)
                    {
                        reset();
                        break;
                    }
                }

                if (slicerNoteOnGain < 1.0)
                    slicerNoteOnGain = std::min (1.0, slicerNoteOnGain + noteOnRampStep);

                const float noteOnEnv = ns_dsp::raisedCosine01 (static_cast<float> (slicerNoteOnGain));
                const double decayGain = fullDecay ? 1.0 : std::exp (-sliceElapsedSec / decayTauSec);
                sliceElapsedSec += invSr;

                const float rawL = ns_dsp::softLimitPeak (outBufL[static_cast<size_t> (i)], 1.15f);
                const float rawR = ns_dsp::softLimitPeak (outBufR[static_cast<size_t> (i)], 1.15f);
                const float sliceEnv = static_cast<float> (decayGain * sliceFadeGain) * noteOnEnv;

                float fL = 0.0f, fR = 0.0f;
                filter.processStereo (static_cast<double> (rawL * sliceEnv),
                                      static_cast<double> (rawR * sliceEnv), fL, fR);

                curGLL += dGLL; curGLR += dGLR; curGRL += dGRL; curGRR += dGRR;
                const float panL = curGLL * fL + curGLR * fR;
                const float panR = curGRL * fL + curGRR * fR;

                const float g = env * velGain * vol * gainLin;
                outL[startPos + offset + i] += panL * g;
                if (outR != nullptr)
                    outR[startPos + offset + i] += panR * g;
            }

            offset += sub;
        }
    }

    void renderSlicerChunk (const SamplerParams& p, float vol, float gainLin, double oct, double semi, double fine,
                            int dir, int ftype, double cutBase, double reso, double envAmt, double keyTrack,
                            double maxIdx, const float* src0, const float* src1, float* outL, float* outR,
                            int startPos, int chunk,
                            float dGLL, float dGLR, float dGRL, float dGRR,
                            float& curGLL, float& curGLR, float& curGRL, float& curGRR,
                            bool publishDisplays) noexcept
    {
        if (! p.isAudition)
        {
            const bool slicerStillOn = (p.slicerOn != nullptr) && (p.slicerOn->load (std::memory_order_relaxed) > 0.5f);
            if (! slicerStillOn)
                sliceChoking = true;

            const bool chokeOn = (p.slicerChoke == nullptr) || (p.slicerChoke->load (std::memory_order_relaxed) > 0.5f);
            if (chokeOn && mySliceGen != 0u && p.slicerVoiceGen != nullptr
                && p.slicerVoiceGen->load (std::memory_order_relaxed) != mySliceGen)
            {
                sliceChoking = true;
            }
        }

        const SliceTable* table = (p.sliceSlot != nullptr) ? p.sliceSlot->load() : nullptr;
        int sliceCount = 0;
        if (table != nullptr && table->count >= SliceTable::kMinSlices)
        {
            sliceCount = table->count;
            if (activeSliceIdx >= sliceCount)
                activeSliceIdx = (slicePlayMode == 0) ? (activeSliceIdx % sliceCount) : (sliceCount - 1);
            if (activeSliceIdx < 0)
                activeSliceIdx = 0;

            const double st01 = std::clamp (static_cast<double> (table->markers[static_cast<size_t> (activeSliceIdx)]), 0.0, 1.0);
            const double en01 = std::clamp (static_cast<double> (table->markers[static_cast<size_t> (activeSliceIdx + 1)]), st01 + 1.0e-5, 1.0);
            sliceStartSample = st01 * maxIdx;
            sliceEndSample = std::max (sliceStartSample + 1.0, en01 * maxIdx);
        }
        else if (slicePlayMode == 0)
        {
            sliceChoking = true;
        }

        const int curPitchMode = (p.sliceSlot != nullptr)
                                     ? std::clamp (p.sliceSlot->pitchMode.load (std::memory_order_relaxed), 0, 2)
                                     : 0;

        // Sync + STRETCH (0) / LOCK (1): streaming continuo con SignalsmithStretch
        if (slicePlayMode == 0 && curPitchMode != 2 && table != nullptr && sliceCount >= SliceTable::kMinSlices)
        {
            renderSlicerStretchSync (p, table, curPitchMode, vol, gainLin, oct, semi, fine, dir,
                                     ftype, cutBase, reso, envAmt, keyTrack, maxIdx, src0, src1,
                                     outL, outR, startPos, chunk,
                                     dGLL, dGLR, dGRL, dGRR, curGLL, curGLR, curGRL, curGRR,
                                     publishDisplays);
            return;
        }

        slicerStretchActive = false;

        const double decay01 = (p.slicerDecay != nullptr)
                                   ? std::clamp (static_cast<double> (p.slicerDecay->load (std::memory_order_relaxed)), 0.0, 1.0)
                                   : 1.0;
        const bool fullDecay = (decay01 >= 0.995);
        const double decayTauSec = fullDecay ? 1.0e6 : (0.008 * std::pow (2.5 / 0.008, decay01));
        const double invSr = 1.0 / std::max (1.0, hostSr);

        const double microFadeSamples = std::max (16.0, hostSr * 0.0025);
        const double microFadeOutStep = 1.0 / std::max (16.0, hostSr * 0.003);
        const double microFadeInStep  = 1.0 / std::max (8.0, hostSr * 0.0015);
        const double xfadeStep = 1.0 / microFadeSamples;

        const double baseSemis = (slicePlayMode == 0)
                                     ? ((static_cast<double> (baseNote) - 60.0) + oct * 12.0 + semi + fine / 100.0)
                                     : (oct * 12.0 + semi + fine / 100.0);

        auto computeSliceInc = [&] (int sIdx) noexcept -> double
        {
            const double sTune = (table != nullptr && sIdx >= 0 && sIdx < sliceCount)
                                     ? static_cast<double> (table->meta[static_cast<size_t> (sIdx)].tuneSemis)
                                     : 0.0;
            const double totalSemis = std::clamp (baseSemis + sTune, -48.0, 48.0);
            return std::exp2 (totalSemis / 12.0) * (data->sampleRate / hostSr);
        };

        double curInc = computeSliceInc (activeSliceIdx);
        if (dir == 0)
            movingForward = true;
        else if (dir == 1)
            movingForward = false;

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
                updateFilterAndDisplay (p, ftype, cutBase, reso, envAmt, keyTrack, fenv, publishDisplays, p.dispFilter);

            if (sliceChoking)
            {
                sliceFadeGain -= microFadeOutStep;
                if (sliceFadeGain <= 0.0)
                {
                    reset();
                    break;
                }
            }

            float sL = 0.0f, sR = 0.0f;
            ns_dsp::readSampleHQ (pos, curInc, src0, src1, data->numSamples, sL, sR);

            // Fade en el borde de salida real (en PING-PONG Keys no apagar en la ida porque rebota)
            double edgeFade = 1.0;
            if (slicePlayMode == 1)
            {
                const bool isFinalLeg = (dir != 2) || (! movingForward);
                if (isFinalLeg)
                {
                    const double distToEndSamples = movingForward
                                                        ? ((sliceEndSample - pos) / std::max (1.0e-6, curInc))
                                                        : ((pos - sliceStartSample) / std::max (1.0e-6, curInc));
                    if (distToEndSamples < microFadeSamples)
                        edgeFade = static_cast<double> (ns_dsp::raisedCosine01 (static_cast<float> (distToEndSamples / microFadeSamples)));
                }
            }

            if (sliceFadeInGain < 1.0)
                sliceFadeInGain = std::min (1.0, sliceFadeInGain + microFadeInStep);

            const double decayGain = fullDecay ? 1.0 : std::exp (-sliceElapsedSec / decayTauSec);
            sliceElapsedSec += invSr;

            const float fadeInRC = ns_dsp::raisedCosine01 (static_cast<float> (sliceFadeInGain));
            float mixL = sL * fadeInRC * static_cast<float> (edgeFade * decayGain);
            float mixR = sR * fadeInRC * static_cast<float> (edgeFade * decayGain);

            // Crossfade dual de 2.5 ms en transiciones REPITCH
            if (repitchFadeSlot.active && repitchXfade < 1.0)
            {
                float oldL = 0.0f, oldR = 0.0f;
                ns_dsp::readSampleHQ (repitchFadeSlot.pos, repitchFadeSlot.inc, src0, src1, data->numSamples, oldL, oldR);
                const double oldDecay = fullDecay ? 1.0 : std::exp (-repitchFadeSlot.elapsedSec / decayTauSec);
                repitchFadeSlot.elapsedSec += invSr;
                repitchFadeSlot.pos = std::clamp (repitchFadeSlot.pos + (repitchFadeSlot.forward ? repitchFadeSlot.inc : -repitchFadeSlot.inc),
                                                  repitchFadeSlot.start, repitchFadeSlot.end);

                const float wNew = ns_dsp::raisedCosine01 (static_cast<float> (repitchXfade));
                const float wOld = 1.0f - wNew;
                mixL = sL * static_cast<float> (decayGain) * wNew + oldL * static_cast<float> (oldDecay) * wOld;
                mixR = sR * static_cast<float> (decayGain) * wNew + oldR * static_cast<float> (oldDecay) * wOld;

                repitchXfade += xfadeStep;
                if (repitchXfade >= 1.0)
                {
                    repitchXfade = 1.0;
                    repitchFadeSlot.active = false;
                }
            }

            // Avanzar posicion
            pos += movingForward ? curInc : -curInc;
            const bool reachedEnd = movingForward ? (pos >= sliceEndSample) : (pos <= sliceStartSample);

            if (reachedEnd)
            {
                if (slicePlayMode == 0 && table != nullptr && sliceCount >= SliceTable::kMinSlices)
                {
                    repitchFadeSlot.active = true;
                    repitchFadeSlot.pos = std::clamp (pos, sliceStartSample, sliceEndSample);
                    repitchFadeSlot.start = sliceStartSample;
                    repitchFadeSlot.end = sliceEndSample;
                    repitchFadeSlot.inc = curInc;
                    repitchFadeSlot.forward = movingForward;
                    repitchFadeSlot.elapsedSec = sliceElapsedSec;
                    repitchXfade = 0.0;

                    if (dir == 1)
                    {
                        activeSliceIdx = (activeSliceIdx - 1 + sliceCount) % sliceCount;
                        movingForward = false;
                    }
                    else if (dir == 2)
                    {
                        if (movingForward)
                        {
                            if (activeSliceIdx + 1 < sliceCount)
                            {
                                ++activeSliceIdx;
                            }
                            else
                            {
                                // Llego al final del ultimo slice: rebota hacia atras
                                movingForward = false;
                            }
                        }
                        else
                        {
                            if (activeSliceIdx > 0)
                            {
                                --activeSliceIdx;
                            }
                            else
                            {
                                // Llego al principio del primer slice: rebota hacia delante
                                movingForward = true;
                            }
                        }
                    }
                    else
                    {
                        activeSliceIdx = (activeSliceIdx + 1) % sliceCount;
                        movingForward = true;
                    }

                    const double st01 = std::clamp (static_cast<double> (table->markers[static_cast<size_t> (activeSliceIdx)]), 0.0, 1.0);
                    const double en01 = std::clamp (static_cast<double> (table->markers[static_cast<size_t> (activeSliceIdx + 1)]), st01 + 1.0e-5, 1.0);
                    sliceStartSample = st01 * maxIdx;
                    sliceEndSample = std::max (sliceStartSample + 1.0, en01 * maxIdx);
                    pos = movingForward ? sliceStartSample : sliceEndSample;
                    sliceElapsedSec = 0.0;
                    curInc = computeSliceInc (activeSliceIdx);
                }
                else
                {
                    // Modo Keys / Audicion
                    if (dir == 2 && movingForward)
                    {
                        pos = std::clamp (sliceEndSample - (pos - sliceEndSample), sliceStartSample, sliceEndSample);
                        movingForward = false;
                    }
                    else
                    {
                        reset();
                        break;
                    }
                }
            }

            float fL = 0.0f, fR = 0.0f;
            filter.processStereo (static_cast<double> (mixL * static_cast<float> (sliceFadeGain)),
                                  static_cast<double> (mixR * static_cast<float> (sliceFadeGain)), fL, fR);

            curGLL += dGLL; curGLR += dGLR; curGRL += dGRL; curGRR += dGRR;
            const float panL = curGLL * fL + curGLR * fR;
            const float panR = curGRL * fL + curGRR * fR;

            const float g = env * velGain * vol * gainLin;
            outL[startPos + i] += panL * g;
            if (outR != nullptr)
                outR[startPos + i] += panR * g;
        }
    }

    void prepareWarpBuffers (double sr)
    {
        preparedSr = sr;
        stretch.presetCheaper (2, static_cast<float> (sr));
        stretchInLatency = stretch.inputLatency();

        inBufL.assign (kMaxWarpIn, 0.0f);
        inBufR.assign (kMaxWarpIn, 0.0f);
        outBufL.assign (kMaxWarpOut, 0.0f);
        outBufR.assign (kMaxWarpOut, 0.0f);

        const int maxSeek = std::max (8192, stretch.outputSeekLength (4.0f) + 256);
        seekBufL.assign (static_cast<size_t> (maxSeek), 0.0f);
        seekBufR.assign (static_cast<size_t> (maxSeek), 0.0f);
    }

    double computeWarpSpeedRate (const SamplerParams& p) const noexcept
    {
        double tempoRatio = 1.0;
        const bool syncOn = (p.bpmSync != nullptr) && (p.bpmSync->load (std::memory_order_relaxed) > 0.5f);
        if (syncOn && data != nullptr && data->detectedBpm > 1.0f && p.hostBpm != nullptr)
        {
            const double dawBpm = std::clamp (static_cast<double> (p.hostBpm->load (std::memory_order_relaxed)), 20.0, 300.0);
            tempoRatio = dawBpm / static_cast<double> (data->detectedBpm);
        }
        return std::clamp (tempoRatio * (data->sampleRate / hostSr), 0.05, 4.0);
    }

    void updateFilterAndDisplay (const SamplerParams& params, int ftype, double cutBase, double reso, double envAmt, double keyTrack,
                                 float fenv, bool publishDisplays, FilterDisplayState* dispFilter) noexcept
    {
        const double mod = std::pow (2.0, envAmt * 7.0 * static_cast<double> (fenv));
        const double keyOctaves = ((static_cast<double> (baseNote) - 60.0) / 12.0) * keyTrack;
        const double fc = std::clamp (cutBase * mod * std::exp2 (keyOctaves), 20.0, 0.45 * hostSr);
        filter.setCustomStore (params.customStore);
        const double morphVal = (params.morph != nullptr) ? static_cast<double> (params.morph->load (std::memory_order_relaxed)) : 0.0;
        filter.setCustomMorph (morphVal);
        filter.setParams (ftype, fc, reso);

        if (publishDisplays && dispFilter != nullptr)
        {
            dispFilter->cutoff.store (static_cast<float> (fc), std::memory_order_relaxed);
            dispFilter->reso.store (static_cast<float> (reso), std::memory_order_relaxed);
            dispFilter->morph.store (static_cast<float> (morphVal), std::memory_order_relaxed);
            dispFilter->writes.fetch_add (1, std::memory_order_relaxed);
        }
    }

    static bool stepSamplePos (double& curPos, double step, bool& fwd, int dir, bool loopOn, bool oneShot,
                               double sIdx, double lStart, double lEnd, double maxIdx) noexcept
    {
        if (dir == 1)
        {
            curPos -= step;
            if (loopOn && ! oneShot)
            {
                if (curPos < lStart)
                    curPos = lEnd - std::fmod (lStart - curPos, std::max (1.0, lEnd - lStart));
            }
            else if (curPos <= sIdx)
            {
                return true;
            }
        }
        else if (dir == 2)
        {
            const double boundMin = (loopOn && ! oneShot) ? lStart : sIdx;
            const double boundMax = (loopOn && ! oneShot) ? lEnd   : maxIdx;

            if (fwd)
            {
                curPos += step;
                if (curPos >= boundMax)
                {
                    curPos = boundMax - (curPos - boundMax);
                    fwd = false;
                }
            }
            else
            {
                curPos -= step;
                if (curPos <= boundMin)
                {
                    if (loopOn && ! oneShot)
                    {
                        curPos = boundMin + (boundMin - curPos);
                        fwd = true;
                    }
                    else
                    {
                        return true;
                    }
                }
            }
        }
        else
        {
            curPos += step;
            if (loopOn && ! oneShot)
            {
                if (curPos >= lEnd)
                    curPos = lStart + std::fmod (curPos - lStart, std::max (1.0, lEnd - lStart));
            }
            else if (curPos >= maxIdx)
            {
                return true;
            }
        }
        return false;
    }

    inline void readInterpolated (double idx, const float* src0, const float* src1, float& outL, float& outR) const noexcept
    {
        const int i0 = std::clamp (static_cast<int> (idx), 0, data->numSamples - 1);
        const int i1 = std::min (i0 + 1, data->numSamples - 1);
        const float fr = static_cast<float> (std::clamp (idx - static_cast<double> (i0), 0.0, 1.0));
        outL = src0[i0] + (src0[i1] - src0[i0]) * fr;
        outR = src1[i0] + (src1[i1] - src1[i0]) * fr;
    }

    void resetWsolaState() noexcept
    {
        grainPhase = 0.0;
        grainReadA = pos;
        grainReadB = pos;
    }

    double wrapGrainCursor (double idx, double sIdx, double lStart, double lEnd, double maxIdx,
                            int dir, bool loopOn, bool oneShot) const noexcept
    {
        if (loopOn && ! oneShot)
        {
            const double span = std::max (1.0, lEnd - lStart);
            while (idx >= lEnd)   idx -= span;
            while (idx < lStart)  idx += span;
            return idx;
        }
        const double minB = (dir == 1 || dir == 2) ? sIdx : 0.0;
        return std::clamp (idx, minB, maxIdx);
    }

    double findBestWsolaOffset (double anchorPos, double otherPos,
                                const float* src0, const float* src1,
                                double sIdx, double lStart, double lEnd, double maxIdx,
                                int dir, bool loopOn, bool oneShot) const noexcept
    {
        if (data->numSamples < 256)
            return anchorPos;

        const double minB = (loopOn && ! oneShot) ? lStart : ((dir == 1 || dir == 2) ? sIdx : 0.0);
        const double maxB = (loopOn && ! oneShot) ? lEnd   : maxIdx;
        if (maxB - minB < 128.0)
            return anchorPos;

        const int anchorI = std::clamp (static_cast<int> (anchorPos), 0, data->numSamples - 1);
        const int otherI  = std::clamp (static_cast<int> (otherPos), 0, data->numSamples - 1);
        const bool stereo = (data->numChannels > 1);

        int bestDelta = 0;
        float bestCorr = -1.0e30f;

        for (int delta = -48; delta <= 48; delta += 4)
        {
            const int baseA = anchorI + delta;
            if (baseA < static_cast<int> (minB) || baseA + 20 >= static_cast<int> (maxB) || otherI + 20 >= data->numSamples)
                continue;

            float corr = 0.0f;
            for (int k = 0; k <= 20; k += 4)
            {
                float a = src0[baseA + k];
                float b = src0[otherI + k];
                if (stereo)
                {
                    a = 0.5f * (a + src1[baseA + k]);
                    b = 0.5f * (b + src1[otherI + k]);
                }
                corr += a * b;
            }
            if (corr > bestCorr)
            {
                bestCorr = corr;
                bestDelta = delta;
            }
        }

        return std::clamp (anchorPos + static_cast<double> (bestDelta), minB, maxB);
    }

    int renderWsolaSubChunk (int sub, int warpMode, double speedRate, double pitchRatio,
                             int dir, bool loopOn, bool oneShot,
                             double sIdx, double lStart, double lEnd, double maxIdx,
                             const float* src0, const float* src1, bool& finishedAfterChunk) noexcept
    {
        const double grainMs = (warpMode == 0) ? 24.0 : 56.0;
        const double grainLen = std::max (64.0, hostSr * (grainMs / 1000.0));
        const double phaseInc = 1.0 / grainLen;
        const double pitchStep = speedRate * pitchRatio;
        const bool useCorrelation = (warpMode == 1);

        finishedAfterChunk = false;

        for (int i = 0; i < sub; ++i)
        {
            const float pA = static_cast<float> (grainPhase);
            const float pB = (pA >= 0.5f) ? (pA - 0.5f) : (pA + 0.5f);
            const float wA = 0.5f * (1.0f - std::cos (static_cast<float> (2.0 * ns_dsp::kPi) * pA));
            const float wB = 0.5f * (1.0f - std::cos (static_cast<float> (2.0 * ns_dsp::kPi) * pB));

            float aL = 0.0f, aR = 0.0f, bL = 0.0f, bR = 0.0f;
            readInterpolated (grainReadA, src0, src1, aL, aR);
            readInterpolated (grainReadB, src0, src1, bL, bR);

            outBufL[static_cast<size_t> (i)] = aL * wA + bL * wB;
            outBufR[static_cast<size_t> (i)] = aR * wA + bR * wB;

            const double dirSign = (dir == 1 || (dir == 2 && ! movingForward)) ? -1.0 : 1.0;
            grainReadA = wrapGrainCursor (grainReadA + dirSign * pitchStep, sIdx, lStart, lEnd, maxIdx, dir, loopOn, oneShot);
            grainReadB = wrapGrainCursor (grainReadB + dirSign * pitchStep, sIdx, lStart, lEnd, maxIdx, dir, loopOn, oneShot);

            if (stepSamplePos (pos, speedRate, movingForward, dir, loopOn, oneShot, sIdx, lStart, lEnd, maxIdx))
            {
                finishedAfterChunk = true;
                return i + 1;
            }

            const double prevPh = grainPhase;
            grainPhase += phaseInc;

            if (prevPh < 0.5 && grainPhase >= 0.5)
            {
                grainReadB = useCorrelation
                                 ? findBestWsolaOffset (pos, grainReadA, src0, src1, sIdx, lStart, lEnd, maxIdx, dir, loopOn, oneShot)
                                 : pos;
            }

            if (grainPhase >= 1.0)
            {
                grainPhase -= 1.0;
                grainReadA = useCorrelation
                                 ? findBestWsolaOffset (pos, grainReadB, src0, src1, sIdx, lStart, lEnd, maxIdx, dir, loopOn, oneShot)
                                 : pos;
            }
        }
        return sub;
    }

    void primeProStretch (double speedRate, int dir, double sIdx, double lStart, double lEnd,
                          double maxIdx, bool loopOn, bool one
