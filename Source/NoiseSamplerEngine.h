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
    static constexpr double kPi = 3.14159265358979323846;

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

    inline double raisedCosine01 (double t) noexcept
    {
        const double x = std::clamp (t, 0.0, 1.0);
        return 0.5 * (1.0 - std::cos (kPi * x));
    }

    // Interpolacion cubica Hermite (Catmull-Rom) de 4 puntos
    inline float hermite4 (float xm1, float x0, float x1, float x2, float t) noexcept
    {
        const float c0 = x0;
        const float c1 = 0.5f * (x1 - xm1);
        const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
        const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
        return ((c3 * t + c2) * t + c1) * t + c0;
    }

    // Lectura HQ: Hermite 4-pt si inc <= 1.05; Blackman windowed-sinc anti-aliasing si inc > 1.05
    inline void readSampleHQ (const float* src0, const float* src1, int numSamples,
                              double idx, double inc, float& outL, float& outR) noexcept
    {
        if (numSamples <= 1)
        {
            outL = (numSamples == 1) ? src0[0] : 0.0f;
            outR = (numSamples == 1) ? src1[0] : 0.0f;
            return;
        }

        const double clamped = std::clamp (idx, 0.0, (double) (numSamples - 1));
        const int i0 = (int) std::floor (clamped);
        const double fr = clamped - (double) i0;

        if (inc <= 1.05)
        {
            const int im1 = std::max (0, i0 - 1);
            const int ip1 = std::min (numSamples - 1, i0 + 1);
            const int ip2 = std::min (numSamples - 1, i0 + 2);
            const float t = (float) fr;
            outL = hermite4 (src0[im1], src0[i0], src0[ip1], src0[ip2], t);
            outR = hermite4 (src1[im1], src1[i0], src1[ip1], src1[ip2], t);
            return;
        }

        const double cutoff = std::clamp (0.45 / inc, 0.04, 0.48);
        const int halfWidth = std::clamp ((int) std::ceil (2.0 * inc * 1.5), 4, 12);
        const double invHalf = 1.0 / (double) halfWidth;

        double sumL = 0.0;
        double sumR = 0.0;
        double norm = 0.0;

        for (int k = -halfWidth + 1; k <= halfWidth; ++k)
        {
            const int si = std::clamp (i0 + k, 0, numSamples - 1);
            const double x = (double) k - fr;
            const double u = std::abs (x) * invHalf;
            if (u >= 1.0)
                continue;

            const double pix = 2.0 * kPi * cutoff * x;
            const double s = (std::abs (pix) < 1.0e-7) ? (2.0 * cutoff) : (std::sin (pix) / (kPi * x));
            const double a = kPi * (x * invHalf + 1.0);
            const double w = 0.42 - 0.5 * std::cos (a) + 0.08 * std::cos (2.0 * a);
            const double coef = s * w;

            sumL += (double) src0[si] * coef;
            sumR += (double) src1[si] * coef;
            norm += coef;
        }

        if (std::abs (norm) > 1.0e-7)
        {
            const double invN = 1.0 / norm;
            outL = (float) (sumL * invN);
            outR = (float) (sumR * invN);
        }
        else
        {
            const int safe = std::clamp (i0, 0, numSamples - 1);
            outL = src0[safe];
            outR = src1[safe];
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
        const float panStepAlpha = 1.0f - std::exp (-16.0f / (0.012f * (float) sampleRate));

        const int type        = (int) p.type->load();
        const float lpHz      = p.lp->load();
        const float hpHz      = p.hp->load();
        const float width     = std::clamp (p.width->load(), 0.0f, 1.0f) * 1.4f;
        const float rateHz    = p.rate->load();
        const int ftype       = (int) p.ftype->load();
        const double cutBase  = (double) p.cutoff->load();
        const double reso     = (double) p.resonance->load();
        const double envAmt   = (double) p.envamt->load();
        const double keyTrack = (p.keytrack != nullptr) ? (double) p.keytrack->load (std::memory_order_relaxed) : 0.0;
        const double driveDb  = (p.drive != nullptr)    ? (double) p.drive->load (std::memory_order_relaxed)    : 0.0;
        filter.setDrive (driveDb);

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
                const double keyOctaves = (((double) lastMidiNote - 60.0) / 12.0) * keyTrack;
                const double fc = std::clamp (cutBase * mod * std::exp2 (keyOctaves), 20.0, 0.45 * sampleRate);
                filter.setCustomStore (p.customStore);
                const double morphVal = (p.morph != nullptr) ? (double) p.morph->load (std::memory_order_relaxed) : 0.0;
                filter.setCustomMorph (morphVal);
                filter.setParams (ftype, fc, reso);

                if (i == 0 && p.dispFilter != nullptr)
                {
                    p.dispFilter->cutoff.store ((float) fc, std::memory_order_relaxed);
                    p.dispFilter->reso.store ((float) reso, std::memory_order_relaxed);
                    p.dispFilter->morph.store ((float) morphVal, std::memory_order_relaxed);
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
            filter.processStereo ((double) l, (double) r, outLVal, outRVal);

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
        const double gLp = std::tan (ns_dsp::kPi * fcLp / sampleRate);
        lpG = (float) (gLp / (1.0 + gLp));

        const double fcHp = std::clamp ((double) hpHz, 20.0, 0.45 * sampleRate);
        const double gHp = std::tan (ns_dsp::kPi * fcHp / sampleRate);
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
    float tuneSemis = 0.0f; // -24.0 .. +24.0 st
    float pan       = 0.0f; // -1.0 (L) .. +1.0 (R)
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
        for (int i = 0; i < count && i < kMaxSlices; ++i)
        {
            if (std::abs (meta[(size_t) i].tuneSemis) >= 0.005f
                || std::abs (meta[(size_t) i].pan) >= 0.005f)
                return true;
        }
        return false;
    }

    void resetAllMeta() noexcept
    {
        meta.fill ({});
    }
};

struct SliceAuditionQueue
{
    std::atomic<uint32_t> triggerSeq { 0 };
    std::atomic<int>      sliceIndex { 0 };
    std::atomic<float>    velocity   { 0.92f };
    std::atomic<uint32_t> stopSeq    { 0 };

    void trigger (int idx, float vel = 0.92f) noexcept
    {
        sliceIndex.store (std::max (0, idx), std::memory_order_relaxed);
        velocity.store (std::clamp (vel, 0.05f, 1.0f), std::memory_order_relaxed);
        triggerSeq.fetch_add (1, std::memory_order_release);
    }

    void stop() noexcept
    {
        stopSeq.fetch_add (1, std::memory_order_release);
    }
};

// Publicador lock-free para cortes del Slicer + canal compartido de audicion/UI
class SliceSlot
{
public:
    // Estado lock-free compartido entre hilo de audio, visor compacto y EXPAND
    mutable SliceAuditionQueue audition;
    mutable std::atomic<int>   selectedSlice       { 0 };
    mutable std::atomic<bool>  snapZeroCrossing    { true };
    mutable std::atomic<int>   pitchMode           { 0 }; // 0 = STRETCH (ReCycle), 1 = LOCK (Time-Lock), 2 = REPITCH
    mutable std::atomic<float> auditionPlayhead01  { -1.0f };
    mutable std::atomic<int>   auditionActiveSlice { -1 };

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
        if (std::abs (semis) < 0.05f)
            return {};
        const bool isInt = (std::abs (semis - std::round (semis)) < 0.05f);
        const juce::String sign = (semis > 0.0f) ? "+" : "";
        return isInt ? (sign + juce::String (juce::roundToInt (semis)))
                     : (sign + juce::String (semis, 1));
    }

    inline juce::String formatTuneLabel (float semis)
    {
        if (std::abs (semis) < 0.005f)
            return "0.0 st";
        const juce::String sign = (semis > 0.0f) ? "+" : "";
        const bool fine = (std::abs (semis * 10.0f - std::round (semis * 10.0f)) >= 0.05f);
        return sign + juce::String (semis, fine ? 2 : 1) + " st";
    }

    inline juce::String formatPanLabel (float pan)
    {
        const int pct = juce::roundToInt (std::clamp (pan, -1.0f, 1.0f) * 100.0f);
        if (pct == 0)
            return "C";
        return (pct < 0) ? ("L" + juce::String (-pct)) : ("R" + juce::String (pct));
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

    // Ajusta un indice de muestra al cruce por cero mas cercano (prioriza ascendente antes del ataque)
    inline int snapToZeroCrossing (const SamplerData* data, int sampleIdx,
                                   int searchBackSamples, int searchFwdSamples) noexcept
    {
        if (data == nullptr || data->numSamples < 4 || data->ch0.empty())
            return std::max (0, sampleIdx);

        const int n = data->numSamples;
        const int center = std::clamp (sampleIdx, 1, n - 2);
        const int lo = std::max (1, center - std::max (0, searchBackSamples));
        const int hi = std::min (n - 2, center + std::max (0, searchFwdSamples));

        const float* c0 = data->ch0.data();
        const float* c1 = (data->numChannels > 1 && (int) data->ch1.size() >= n) ? data->ch1.data() : nullptr;

        auto readMono = [c0, c1] (int idx) noexcept -> float
        {
            return (c1 != nullptr) ? (0.5f * (c0[idx] + c1[idx])) : c0[idx];
        };

        int bestAsc = -1, bestAscDist = 1 << 30;
        int bestAny = -1, bestAnyDist = 1 << 30;
        int bestMin = center;
        float bestMinAbs = std::abs (readMono (center));

        float prev = readMono (lo - 1);
        for (int i = lo; i <= hi; ++i)
        {
            const float cur = readMono (i);
            const float a = std::abs (cur);
            if (a < bestMinAbs)
            {
                bestMinAbs = a;
                bestMin = i;
            }

            // Doble penalizacion tras el centro para no comerse el pico inicial del ataque
            const int dist = (i <= center) ? (center - i) : ((i - center) * 2);
            if (prev <= 0.0f && cur > 0.0f)
            {
                if (dist < bestAscDist)
                {
                    bestAscDist = dist;
                    bestAsc = i;
                }
            }
            else if (prev >= 0.0f && cur < 0.0f)
            {
                if (dist < bestAnyDist)
                {
                    bestAnyDist = dist;
                    bestAny = i;
                }
            }
            prev = cur;
        }

        if (bestAsc >= 0) return bestAsc;
        if (bestAny >= 0) return bestAny;
        return bestMin;
    }

    inline float snapNormalizedToZeroCrossing (const SamplerData* data, float norm,
                                               float minAllowed, float maxAllowed,
                                               double backMs = 4.0, double fwdMs = 1.5) noexcept
    {
        if (data == nullptr || data->numSamples < 8 || data->sampleRate <= 0.0)
            return std::clamp (norm, minAllowed, maxAllowed);

        const int len = data->numSamples;
        const int idx = std::clamp (static_cast<int> (std::round (norm * (float) (len - 1))), 1, len - 2);
        const int back = std::max (8, static_cast<int> (std::round (data->sampleRate * (backMs * 0.001))));
        const int fwd  = std::max (4, static_cast<int> (std::round (data->sampleRate * (fwdMs * 0.001))));
        const int snapped = snapToZeroCrossing (data, idx, back, fwd);
        return std::clamp (static_cast<float> (snapped) / static_cast<float> (len - 1), minAllowed, maxAllowed);
    }

    inline bool insertDividerKeepMeta (const SliceTable& cur, float norm, float minGap, SliceTable& out) noexcept
    {
        if (cur.count < SliceTable::kMinSlices || cur.count >= SliceTable::kMaxSlices)
            return false;

        int seg = -1;
        for (int i = 0; i < cur.count; ++i)
        {
            if (norm > cur.markers[(size_t) i] && norm < cur.markers[(size_t) (i + 1)])
            {
                seg = i;
                break;
            }
        }
        if (seg < 0)
            return false;
        if (norm - cur.markers[(size_t) seg] < minGap || cur.markers[(size_t) (seg + 1)] - norm < minGap)
            return false;

        SliceTable next;
        next.count = cur.count + 1;
        next.isCustom = true;

        const int insertAt = seg + 1;
        for (int i = 0; i < insertAt; ++i)
            next.markers[(size_t) i] = cur.markers[(size_t) i];
        next.markers[(size_t) insertAt] = norm;
        for (int i = insertAt; i <= cur.count; ++i)
            next.markers[(size_t) (i + 1)] = cur.markers[(size_t) i];

        // Desplazar meta a la derecha; la nueva slice hereda tune/pan de la slice partida
        for (int i = 0; i <= seg; ++i)
            next.meta[(size_t) i] = cur.meta[(size_t) i];
        next.meta[(size_t) (seg + 1)] = cur.meta[(size_t) seg];
        for (int i = seg + 1; i < cur.count; ++i)
            next.meta[(size_t) (i + 1)] = cur.meta[(size_t) i];

        out = next;
        return true;
    }

    inline bool deleteDividerKeepMeta (const SliceTable& cur, int dividerIdx, SliceTable& out) noexcept
    {
        if (cur.count <= SliceTable::kMinSlices || dividerIdx < 1 || dividerIdx >= cur.count)
            return false;

        SliceTable next;
        next.count = cur.count - 1;
        next.isCustom = true;

        for (int i = 0; i < dividerIdx; ++i)
            next.markers[(size_t) i] = cur.markers[(size_t) i];
        for (int i = dividerIdx + 1; i <= cur.count; ++i)
            next.markers[(size_t) (i - 1)] = cur.markers[(size_t) i];

        // Conservar metadatos de la slice izquierda y desplazar el resto a la izquierda
        for (int i = 0; i < dividerIdx; ++i)
            next.meta[(size_t) i] = cur.meta[(size_t) i];
        for (int i = dividerIdx + 1; i < cur.count; ++i)
            next.meta[(size_t) (i - 1)] = cur.meta[(size_t) i];

        out = next;
        return true;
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
        const int zcBack = std::max (8, static_cast<int> (std::round (sr * 0.004))); // -4 ms
        const int zcFwd  = std::max (4, static_cast<int> (std::round (sr * 0.001))); // +1 ms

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

            const int rawIdx = std::clamp (refine * hop, 1, len - 2);
            const int sampleIdx = snapToZeroCrossing (&data, rawIdx, zcBack, zcFwd);
            const float pos01 = static_cast<float> (sampleIdx) / static_cast<float> (len);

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
        table->resetAllMeta();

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

        // Si faltan transitorios, dividir los huecos mas largos y ajustar a cruce por cero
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

            const float mid = 0.5f * (bestLeft + bestRight);
            const float pad = std::min (minGap * 0.25f, bestSpan * 0.2f);
            const float snapped = snapNormalizedToZeroCrossing (data, mid, bestLeft + pad, bestRight - pad, 3.0, 3.0);
            internal.push_back (snapped);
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
        candidate.resetAllMeta();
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
        for (int i = 0; i < table.count; ++i)
        {
            const auto& m = table.meta[(size_t) i];
            parts.add (juce::String (m.tuneSemis, 3) + ":" + juce::String (m.pan, 3));
        }
        return parts.joinIntoString (",");
    }

    inline void deserialiseSliceMeta (const juce::String& text, SliceTable& out)
    {
        out.resetAllMeta();
        if (text.isEmpty())
            return;

        juce::StringArray parts;
        parts.addTokens (text, ",", "");
        parts.removeEmptyStrings();
        const int lim = std::min (parts.size(), std::min (out.count, SliceTable::kMaxSlices));
        for (int i = 0; i < lim; ++i)
        {
            const int sep = parts[i].indexOfChar (':');
            if (sep <= 0)
                continue;
            const float t = parts[i].substring (0, sep).getFloatValue();
            const float p = parts[i].substring (sep + 1).getFloatValue();
            out.meta[(size_t) i].tuneSemis = std::isfinite (t) ? std::clamp (t, -24.0f, 24.0f) : 0.0f;
            out.meta[(size_t) i].pan       = std::isfinite (p) ? std::clamp (p, -1.0f, 1.0f)   : 0.0f;
        }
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
        data->lengthSec = (double) len / data->sampleRate;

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
    std::atomic<float>* slicerDecay = nullptr; // 0..1 (1 = slice completo)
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

    void startAuditionSlice (int sliceIdx, float velocity, const SamplerParams& p)
    {
        if (data == nullptr || data->numSamples < 8 || p.sliceSlot == nullptr)
        {
            reset();
            return;
        }

        const SliceTable* sliceTable = p.sliceSlot->load();
        if (sliceTable == nullptr || sliceTable->count < SliceTable::kMinSlices)
        {
            reset();
            return;
        }

        const int clampedIdx = std::clamp (sliceIdx, 0, sliceTable->count - 1);
        const int dir = (p.dirMode != nullptr) ? (int) p.dirMode->load (std::memory_order_relaxed) : 0;
        const bool reverse = (dir == 1);

        // Si ya sonaba una audicion, la pasamos al slot de salida para evitar clic
        if (active && sliceModeActive && mainCursor.active)
            promoteMainToFadeOut();

        const double maxIdx = (double) (data->numSamples - 1);
        const SliceMeta meta = sliceTable->meta[(size_t) clampedIdx];
        const double st01 = std::clamp ((double) sliceTable->markers[(size_t) clampedIdx], 0.0, 1.0);
        const double en01 = std::clamp ((double) sliceTable->markers[(size_t) (clampedIdx + 1)], st01 + 1.0e-5, 1.0);
        const double sStart = st01 * maxIdx;
        const double sEnd   = std::max (sStart + 1.0, en01 * maxIdx);
        const double inc    = std::exp2 ((double) std::clamp (meta.tuneSemis, -24.0f, 24.0f) / 12.0) * (data->sampleRate / hostSr);

        initSliceCursor (mainCursor, clampedIdx, sStart, sEnd, inc, meta.tuneSemis, meta.pan, reverse);

        baseNote = 60;
        velGain = std::clamp (velocity, 0.05f, 1.0f) * 0.48f;
        active = true;
        auditionMode = true;
        sliceModeActive = true;
        slicePlayMode = 1; // one-shot de una sola slice
        activeSliceIdx = clampedIdx;
        syncStepPhase = 0.0;
        sliceChoking = false;
        sliceFadeGain = 1.0;
        mySliceGen = 0u; // nunca interfiere con las voces MIDI
        lastSlicePitchMode = 0;

        filter.reset();
        panSmooth = 0.0f;
        ns_dsp::computeStereoPanMatrix (0.0f, panGLL, panGLR, panGRL, panGRR);

        // Envolvente agil para audicion instantanea (incluso si SMP Attack es largo o Sustain = 0)
        ampEnv.setParameters (0.0008f, 0.02f, 1.0f, 0.018f);
        filtEnv.setParameters (0.001f, 0.1f, 1.0f, 0.05f);
        ampEnv.noteOn();
        filtEnv.noteOn();

        wasWarpActive = false;
        stretchInputEnded = false;
        stretchTailRemaining = 0;
        lockTailEnv = 0.0;
        lockHeadFadePhase = 1.0;

        p.sliceSlot->auditionActiveSlice.store (clampedIdx, std::memory_order_relaxed);
        p.sliceSlot->auditionPlayhead01.store ((float) std::clamp (mainCursor.pos / std::max (1.0, maxIdx), 0.0, 1.0),
                                               std::memory_order_relaxed);
    }

    void startNote (int midiNote, float velocity, const SamplerParams& p)
    {
        if (data == nullptr || data->numSamples < 8)
        {
            reset();
            return;
        }

        auditionMode = false;
        fadeCursor.active = false;
        lockTailEnv = 0.0;
        lockHeadFadePhase = 1.0;

        const bool wantSlicer = (p.slicerOn != nullptr) && (p.slicerOn->load (std::memory_order_relaxed) > 0.5f);
        const SliceTable* sliceTable = (wantSlicer && p.sliceSlot != nullptr) ? p.sliceSlot->load() : nullptr;

        if (wantSlicer && sliceTable != nullptr && sliceTable->count >= SliceTable::kMinSlices)
        {
            const int sMode = (p.slicerMode != nullptr) ? std::clamp ((int) p.slicerMode->load (std::memory_order_relaxed), 0, 1) : 0;
            const int baseMap = (p.slicerBase != nullptr) ? std::clamp ((int) std::round (p.slicerBase->load (std::memory_order_relaxed)), 0, 127) : 60;
            const int dir = (p.dirMode != nullptr) ? (int) p.dirMode->load (std::memory_order_relaxed) : 0;
            const bool choke = (p.slicerChoke == nullptr) || (p.slicerChoke->load (std::memory_order_relaxed) > 0.5f);

            int initSlice = 0;
            if (sMode == 1)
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

            baseNote = midiNote;
            velGain = velocity * 0.45f;
            active = true;
            sliceModeActive = true;
            slicePlayMode = sMode;
            activeSliceIdx = initSlice;
            syncStepPhase = 0.0;
            sliceChoking = false;
            sliceFadeGain = 1.0;

            const double oct  = (p.oct != nullptr)  ? (double) p.oct->load (std::memory_order_relaxed)  : 0.0;
            const double semi = (p.semi != nullptr) ? (double) p.semi->load (std::memory_order_relaxed) : 0.0;
            const double fine = (p.fine != nullptr) ? (double) p.fine->load (std::memory_order_relaxed) : 0.0;
            const SliceMeta meta = sliceTable->meta[(size_t) initSlice];
            const double baseSemis = (sMode == 0) ? (((double) midiNote - 60.0) + oct * 12.0 + semi + fine / 100.0) : 0.0;
            const double totalSemis = std::clamp (baseSemis + (double) meta.tuneSemis, -48.0, 48.0);
            const double inc = std::exp2 (totalSemis / 12.0) * (data->sampleRate / hostSr);

            const double maxIdx = (double) (data->numSamples - 1);
            const double st01 = std::clamp ((double) sliceTable->markers[(size_t) initSlice], 0.0, 1.0);
            const double en01 = std::clamp ((double) sliceTable->markers[(size_t) (initSlice + 1)], st01 + 1.0e-5, 1.0);
            const double sStart = st01 * maxIdx;
            const double sEnd   = std::max (sStart + 1.0, en01 * maxIdx);

            initSliceCursor (mainCursor, initSlice, sStart, sEnd, inc, totalSemis, meta.pan, dir == 1);

            const int pMode = (p.sliceSlot != nullptr) ? std::clamp (p.sliceSlot->pitchMode.load (std::memory_order_relaxed), 0, 2) : 0;
            lastSlicePitchMode = pMode;
            if (sMode == 0 && pMode == 1)
            {
                if (preparedSr != hostSr)
                    prepareWarpBuffers (hostSr);
                const double bpm = (p.hostBpm != nullptr) ? std::clamp ((double) p.hostBpm->load (std::memory_order_relaxed), 20.0, 300.0) : 120.0;
                const double totalBeats = computeLoopBeats();
                const double samplesPerBeat = (60.0 / bpm) * hostSr;
                const double slotSamples = std::max (1.0, ((sEnd - sStart) / std::max (1.0, maxIdx)) * totalBeats * samplesPerBeat);
                primeSliceStretch (mainCursor, slotSamples);
            }

            filter.reset();
            panSmooth = (p.pan != nullptr) ? p.pan->load (std::memory_order_relaxed) : 0.0f;
            ns_dsp::computeStereoPanMatrix (panSmooth, panGLL, panGLR, panGRL, panGRR);

            ampEnv.setParameters (p.attack->load(), p.decay->load(), p.sustain->load(), p.release->load());
            filtEnv.setParameters (p.fattack->load(), p.fdecay->load(), p.fsustain->load(), p.frelease->load());
            ampEnv.noteOn();
            filtEnv.noteOn();

            wasWarpActive = false;
            stretchInputEnded = false;
            stretchTailRemaining = 0;

            if (p.dispActiveSlice != nullptr)
                p.dispActiveSlice->store (activeSliceIdx, std::memory_order_relaxed);
            return;
        }

        sliceModeActive = false;
        sliceChoking = false;
        activeSliceIdx = -1;
        mainCursor.active = false;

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

        const double start01  = (p.start != nullptr)     ? (double) p.start->load() : 0.0;
        const double lStart01 = (p.loopStart != nullptr) ? (double) p.loopStart->load() : 0.0;
        const double lEnd01   = (p.loopEnd != nullptr)   ? (double) p.loopEnd->load() : 1.0;
        const int dir         = (p.dirMode != nullptr)   ? (int) p.dirMode->load() : 0;
        const bool isLoop     = (p.loopOn != nullptr)    && (p.loopOn->load() > 0.5f);
        const bool oneShot    = (p.oneShot != nullptr)   && (p.oneShot->load() > 0.5f);

        const double maxIdx = (double) (data->numSamples - 1);
        const double sIdx   = std::clamp (start01, 0.0, 0.98) * maxIdx;
        double lStart       = std::clamp (lStart01, 0.0, 0.98) * maxIdx;
        double lEnd         = std::clamp (lEnd01, 0.02, 1.0) * maxIdx;
        if (lEnd < lStart + 64.0)
            lEnd = std::min (maxIdx, lStart + 64.0);

        if (dir == 1)
        {
            pos = isLoop ? lEnd : maxIdx;
            movingForward = false;
        }
        else
        {
            pos = sIdx;
            movingForward = true;
        }

        const bool warpActive = (p.warpOn != nullptr) && (p.warpOn->load (std::memory_order_relaxed) > 0.5f);
        const int warpMode    = (p.warpMode != nullptr) ? (int) p.warpMode->load (std::memory_order_relaxed) : 2;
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
            const bool oneShot = (p.oneShot != nullptr) && (p.oneShot->load (std::memory_order_relaxed) > 0.5f);
            if (allowTailOff)
            {
                if (slicePlayMode == 0 || ! oneShot)
                    sliceChoking = true;
            }
            else
            {
                reset();
            }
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

    void stopAuditionSoftly() noexcept
    {
        if (active && auditionMode)
            sliceChoking = true;
    }

    void reset()
    {
        active = false;
        auditionMode = false;
        sliceModeActive = false;
        sliceChoking = false;
        activeSliceIdx = -1;
        sliceFadeGain = 1.0;
        mySliceGen = 0u;
        mainCursor.active = false;
        fadeCursor.active = false;
        lastSlicePitchMode = -1;
        lockTailL = lockTailR = 0.0f;
        lockTailEnv = 0.0;
        lockHeadFadePhase = 1.0;
        lastLockOutL = lastLockOutR = 0.0f;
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
            if (auditionMode && p.sliceSlot != nullptr)
            {
                p.sliceSlot->auditionPlayhead01.store (-1.0f, std::memory_order_relaxed);
                p.sliceSlot->auditionActiveSlice.store (-1, std::memory_order_relaxed);
            }
            reset();
            return;
        }

        const bool isAud = auditionMode || p.isAudition;
        const bool isOn = isAud || ((p.on != nullptr) && (p.on->load (std::memory_order_relaxed) > 0.5f));
        if (! isOn)
        {
            reset();
            return;
        }

        if (! isAud)
        {
            ampEnv.setParameters (p.attack->load(), p.decay->load(), p.sustain->load(), p.release->load());
            filtEnv.setParameters (p.fattack->load(), p.fdecay->load(), p.fsustain->load(), p.frelease->load());
        }

        const float vol      = p.vol->load (std::memory_order_relaxed);
        const double oct     = (double) p.oct->load();
        const double semi    = (double) p.semi->load();
        const double fine    = (double) p.fine->load();
        const int dir        = (int) p.dirMode->load();
        const bool loopOn    = p.loopOn->load() > 0.5f;
        const bool oneShot   = p.oneShot->load() > 0.5f;

        const int ftype       = (int) p.ftype->load();
        const double cutBase  = (double) p.cutoff->load();
        const double reso     = (double) p.resonance->load();
        const double envAmt   = (double) p.envamt->load();
        const double keyTrack = (p.keytrack != nullptr) ? (double) p.keytrack->load (std::memory_order_relaxed) : 0.0;
        const double driveDb  = (p.drive != nullptr)    ? (double) p.drive->load (std::memory_order_relaxed)    : 0.0;
        filter.setDrive (driveDb);

        const float targetPan = (p.pan != nullptr) ? p.pan->load (std::memory_order_relaxed) : 0.0f;
        const float panAlpha = 1.0f - std::exp (-(float) chunk / (0.012f * (float) hostSr));
        panSmooth += (targetPan - panSmooth) * panAlpha;
        if (std::abs (targetPan - panSmooth) < 1.0e-4f)
            panSmooth = targetPan;

        float tGLL = 1.0f, tGLR = 0.0f, tGRL = 0.0f, tGRR = 1.0f;
        ns_dsp::computeStereoPanMatrix (panSmooth, tGLL, tGLR, tGRL, tGRR);
        const float invChunk = 1.0f / (float) std::max (1, chunk);
        const float dGLL = (tGLL - panGLL) * invChunk;
        const float dGLR = (tGLR - panGLR) * invChunk;
        const float dGRL = (tGRL - panGRL) * invChunk;
        const float dGRR = (tGRR - panGRR) * invChunk;
        float curGLL = panGLL, curGLR = panGLR, curGRL = panGRL, curGRR = panGRR;

        const double maxIdx = (double) (data->numSamples - 1);
        const float* src0 = data->ch0.data();
        const float* src1 = (data->numChannels > 1) ? data->ch1.data() : src0;
        float* outL = out.getWritePointer (0);
        float* outR = (out.getNumChannels() > 1) ? out.getWritePointer (1) : nullptr;

        if (sliceModeActive)
        {
            renderSlicerChunk (p, isAud, vol, oct, semi, fine, dir, ftype, cutBase, reso, envAmt, keyTrack,
                               maxIdx, src0, src1, outL, outR, startPos, chunk,
                               dGLL, dGLR, dGRL, dGRR, curGLL, curGLR, curGRL, curGRR,
                               publishDisplays);

            if (isActive())
            {
                panGLL = tGLL; panGLR = tGLR; panGRL = tGRL; panGRR = tGRR;
            }

            const float ph = active ? (float) std::clamp (mainCursor.pos / std::max (1.0, maxIdx), 0.0, 1.0) : -1.0f;
            if (isAud && p.sliceSlot != nullptr)
            {
                p.sliceSlot->auditionPlayhead01.store (ph, std::memory_order_relaxed);
                p.sliceSlot->auditionActiveSlice.store (active ? activeSliceIdx : -1, std::memory_order_relaxed);
            }
            else
            {
                if (publishDisplays && p.dispPlayhead01 != nullptr)
                    p.dispPlayhead01->store (ph, std::memory_order_relaxed);
                if (publishDisplays && p.dispActiveSlice != nullptr)
                    p.dispActiveSlice->store (active ? activeSliceIdx : -1, std::memory_order_relaxed);
            }
            return;
        }

        const double sIdx   = std::clamp ((double) p.start->load(), 0.0, 0.98) * maxIdx;
        double lStart       = std::clamp ((double) p.loopStart->load(), 0.0, 0.98) * maxIdx;
        double lEnd         = std::clamp ((double) p.loopEnd->load(), 0.02, 1.0) * maxIdx;
        if (lEnd < lStart + 64.0)
            lEnd = std::min (maxIdx, lStart + 64.0);

        const double semis = std::clamp (((double) baseNote - 60.0) + oct * 12.0 + semi + fine / 100.0, -48.0, 48.0);
        const bool warpActive = (p.warpOn != nullptr) && (p.warpOn->load (std::memory_order_relaxed) > 0.5f);
        const int warpMode    = (p.warpMode != nullptr) ? std::clamp ((int) p.warpMode->load (std::memory_order_relaxed), 0, 2) : 2;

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
                ns_dsp::readSampleHQ (src0, src1, data->numSamples, pos, inc, sL, sR);

                float fL = 0.0f, fR = 0.0f;
                filter.processStereo ((double) sL, (double) sR, fL, fR);

                curGLL += dGLL; curGLR += dGLR; curGRL += dGRL; curGRR += dGRR;
                const float panL = curGLL * fL + curGLR * fR;
                const float panR = curGRL * fL + curGRR * fR;

                const float g = env * velGain * vol;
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
                                       ? std::clamp ((double) p.formants->load (std::memory_order_relaxed), 0.0, 1.0)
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
                    filter.processStereo ((double) outBufL[(size_t) i], (double) outBufR[(size_t) i], fL, fR);

                    curGLL += dGLL; curGLR += dGLR; curGRL += dGRL; curGRR += dGRR;
                    const float panL = curGLL * fL + curGLR * fR;
                    const float panR = curGRL * fL + curGRR * fR;

                    const float g = env * velGain * vol;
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
            panGLL = tGLL; panGLR = tGLR; panGRL = tGRL; panGRR = tGRR;
        }

        if (publishDisplays && p.dispPlayhead01 != nullptr)
            p.dispPlayhead01->store (active ? (float) (pos / maxIdx) : -1.0f, std::memory_order_relaxed);
    }

private:
    static constexpr int kMaxWarpOut = 256;
    static constexpr int kMaxWarpIn  = 2048;

    struct SliceCursor
    {
        bool   active         = false;
        int    sliceIdx       = -1;
        double pos            = 0.0;
        double sliceStart     = 0.0;
        double sliceEnd       = 0.0;
        double inc            = 1.0;
        double totalSemis     = 0.0;
        float  pan            = 0.0f;
        float  gLL = 1.0f, gLR = 0.0f, gRL = 0.0f, gRR = 1.0f;
        bool   reverse        = false;
        bool   inTail         = false;
        int    tailDir        = -1;
        double tailMin        = 0.0;
        double tailMax        = 0.0;
        double tailXfadePos   = 0.0;
        int    tailXfadeDir   = 1;
        double tailXfadePhase = 1.0;
        double tailXfadeInc   = 0.01;
        double elapsedSec     = 0.0;
        double attackSamples  = 16.0;
        double releaseSamples = 64.0;
        double attackPhase    = 0.0;
        double lastEnvGain    = 0.0;
        double fadeOutPhase   = 0.0;
        double fadeOutStep    = 0.01;
    };

    void initSliceCursor (SliceCursor& c, int sliceIdx, double sStart, double sEnd,
                          double inc, double totalSemis, float slicePan, bool reverse) const noexcept
    {
        c.active = true;
        c.sliceIdx = sliceIdx;
        c.sliceStart = sStart;
        c.sliceEnd = std::max (sStart + 1.0, sEnd);
        c.inc = std::max (1.0e-4, inc);
        c.totalSemis = totalSemis;
        c.pan = std::clamp (slicePan, -1.0f, 1.0f);
        ns_dsp::computeStereoPanMatrix (c.pan, c.gLL, c.gLR, c.gRL, c.gRR);
        c.reverse = reverse;
        c.pos = reverse ? c.sliceEnd : c.sliceStart;

        const double srcLen = std::max (1.0, c.sliceEnd - c.sliceStart);
        const double outLen = srcLen / c.inc;

        // Micro-fades adaptativos coseno alzado (no estrangulan slices cortas en C4/C5/C6)
        c.attackSamples  = std::clamp (outLen * 0.06, std::max (8.0, hostSr * 0.0002), std::max (16.0, hostSr * 0.0010));
        c.releaseSamples = std::clamp (outLen * 0.16, std::max (16.0, hostSr * 0.0005), std::max (32.0, hostSr * 0.0035));
        c.attackPhase = 0.0;
        c.elapsedSec = 0.0;
        c.lastEnvGain = 0.0;
        c.fadeOutPhase = 0.0;
        c.fadeOutStep = 1.0 / std::clamp (hostSr * 0.003, 16.0, 256.0);

        // Region de cola espejo ReCycle: ultimo ~38% del slice evitando el transitorio inicial
        const double minTailSrc = std::min (srcLen * 0.55, std::max (16.0, data->sampleRate * 0.015));
        const double maxTailSrc = std::max (minTailSrc, data->sampleRate * 0.180);
        const double tailLenSrc = std::clamp (srcLen * 0.38, minTailSrc, maxTailSrc);

        c.inTail = false;
        c.tailXfadePhase = 1.0;
        c.tailXfadeInc = 1.0 / std::clamp ((tailLenSrc / c.inc) * 0.25, 8.0, hostSr * 0.006);

        if (reverse)
        {
            c.tailMin = c.sliceStart;
            c.tailMax = std::min (c.sliceEnd, c.sliceStart + tailLenSrc);
            c.tailDir = 1;
        }
        else
        {
            c.tailMax = c.sliceEnd;
            c.tailMin = std::max (c.sliceStart, c.sliceEnd - tailLenSrc);
            c.tailDir = -1;
        }
        if (c.tailMax <= c.tailMin + 4.0)
        {
            c.tailMin = c.sliceStart;
            c.tailMax = c.sliceEnd;
        }
    }

    void promoteMainToFadeOut() noexcept
    {
        fadeCursor = mainCursor;
        fadeCursor.active = true;
        fadeCursor.fadeOutPhase = 0.0;
        fadeCursor.fadeOutStep = 1.0 / std::clamp (hostSr * 0.003, 16.0, 256.0);
    }

    bool stepTailPingPong (SliceCursor& c, double& p, int& dir) const noexcept
    {
        const double span = std::max (1.0, c.tailMax - c.tailMin);
        p += (double) dir * c.inc;
        if (p >= c.tailMax)
        {
            p = c.tailMax - std::fmod (p - c.tailMax, span);
            dir = -1;
            return true;
        }
        if (p <= c.tailMin)
        {
            p = c.tailMin + std::fmod (c.tailMin - p, span);
            dir = 1;
            return true;
        }
        return false;
    }

    void readCursorAudio (SliceCursor& c, const float* src0, const float* src1,
                          bool allowStretchTail, bool fullDecay, double decayTauSec, double invSr,
                          float& outL, float& outR, bool& hitEndNoTail) noexcept
    {
        hitEndNoTail = false;
        outL = 0.0f;
        outR = 0.0f;
        if (! c.active)
            return;

        float sL = 0.0f, sR = 0.0f;
        ns_dsp::readSampleHQ (src0, src1, data->numSamples, c.pos, c.inc, sL, sR);

        // Si esta cruzando un giro del ping-pong, funde suavemente ambos caminos con coseno alzado
        if (c.inTail && c.tailXfadePhase < 1.0)
        {
            float xL = 0.0f, xR = 0.0f;
            ns_dsp::readSampleHQ (src0, src1, data->numSamples, c.tailXfadePos, c.inc, xL, xR);
            const float wNew = (float) ns_dsp::raisedCosine01 (c.tailXfadePhase);
            sL = xL * (1.0f - wNew) + sL * wNew;
            sR = xR * (1.0f - wNew) + sR * wNew;

            int dummyDir = c.tailXfadeDir;
            stepTailPingPong (c, c.tailXfadePos, dummyDir);
            c.tailXfadeDir = dummyDir;
            c.tailXfadePhase = std::min (1.0, c.tailXfadePhase + c.tailXfadeInc);
        }

        double edgeFade = 1.0;
        if (! allowStretchTail && ! c.inTail)
        {
            const double distOut = c.reverse
                                       ? ((c.pos - c.sliceStart) / std::max (1.0e-6, c.inc))
                                       : ((c.sliceEnd - c.pos) / std::max (1.0e-6, c.inc));
            if (distOut < c.releaseSamples)
                edgeFade = ns_dsp::raisedCosine01 (distOut / std::max (1.0, c.releaseSamples));
        }

        if (c.attackPhase < 1.0)
            c.attackPhase = std::min (1.0, c.attackPhase + 1.0 / std::max (1.0, c.attackSamples));
        const double attackGain = ns_dsp::raisedCosine01 (c.attackPhase);

        const double decayGain = fullDecay ? 1.0 : std::exp (-c.elapsedSec / decayTauSec);
        c.elapsedSec += invSr;

        const double totalGain = attackGain * edgeFade * decayGain;
        c.lastEnvGain = totalGain;

        const float g = (float) totalGain;
        const float rawL = sL * g;
        const float rawR = sR * g;
        // Paneo estereo propio de ESTA slice (no afecta a la otra capa durante el crossfade)
        outL = c.gLL * rawL + c.gLR * rawR;
        outR = c.gRL * rawL + c.gRR * rawR;

        if (! c.inTail)
        {
            c.pos += c.reverse ? -c.inc : c.inc;
            const bool reached = c.reverse ? (c.pos <= c.sliceStart) : (c.pos >= c.sliceEnd);
            if (reached)
            {
                if (allowStretchTail)
                {
                    c.inTail = true;
                    c.pos = std::clamp (c.reverse ? c.sliceStart : c.sliceEnd, c.tailMin, c.tailMax);
                    c.tailDir = c.reverse ? 1 : -1;
                    c.tailXfadePhase = 1.0;
                }
                else
                {
                    hitEndNoTail = true;
                }
            }
        }
        else
        {
            const double prevPos = c.pos;
            const int prevDir = c.tailDir;
            if (stepTailPingPong (c, c.pos, c.tailDir))
            {
                c.tailXfadePos = prevPos;
                c.tailXfadeDir = prevDir;
                c.tailXfadePhase = 0.0;
            }
        }
    }

    double computeLoopBeats() const noexcept
    {
        if (data == nullptr)
            return 4.0;
        if (data->detectedBeats >= 1)
            return (double) data->detectedBeats;

        const double lenSec = (data->lengthSec > 0.0)
                                  ? data->lengthSec
                                  : ((double) data->numSamples / std::max (1.0, data->sampleRate));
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

    void primeSliceStretch (const SliceCursor& c, double curSlotSamples) noexcept
    {
        if (data == nullptr || data->numSamples < 8 || seekBufL.empty())
            return;

        stretch.reset();
        stretchInAccum = 0.0;
        stretchInputEnded = false;
        stretchTailRemaining = 0;

        const double srcLen = std::max (1.0, c.sliceEnd - c.sliceStart);
        const double speedRate = std::clamp (srcLen / std::max (1.0, curSlotSamples), 0.05, 4.0);
        int seekLen = std::clamp (stretch.outputSeekLength ((float) speedRate), 0, (int) seekBufL.size());
        if (seekLen <= 0)
            return;

        const float* src0 = data->ch0.data();
        const float* src1 = (data->numChannels > 1) ? data->ch1.data() : src0;
        const int preRoll = std::min (stretchInLatency, seekLen);
        const double dirSign = c.reverse ? -1.0 : 1.0;

        for (int k = 0; k < preRoll; ++k)
        {
            const double idx = c.pos - dirSign * (double) (preRoll - k);
            if (idx >= 0.0 && idx <= (double) (data->numSamples - 1))
                ns_dsp::readSampleHQ (src0, src1, data->numSamples, idx, 1.0, seekBufL[(size_t) k], seekBufR[(size_t) k]);
            else
                seekBufL[(size_t) k] = seekBufR[(size_t) k] = 0.0f;
        }

        double readIdx = c.pos;
        for (int k = preRoll; k < seekLen; ++k)
        {
            if (readIdx >= c.sliceStart && readIdx <= c.sliceEnd)
            {
                ns_dsp::readSampleHQ (src0, src1, data->numSamples, readIdx, 1.0, seekBufL[(size_t) k], seekBufR[(size_t) k]);
                readIdx += dirSign;
            }
            else
            {
                seekBufL[(size_t) k] = seekBufR[(size_t) k] = 0.0f;
            }
        }

        float* seekPtrs[2] = { seekBufL.data(), seekBufR.data() };
        stretch.outputSeek (seekPtrs, seekLen);
    }

    void renderSlicerChunk (const SamplerParams& p, bool isAud, float vol, double oct, double semi, double fine,
                            int dir, int ftype, double cutBase, double reso, double envAmt, double keyTrack,
                            double maxIdx, const float* src0, const float* src1, float* outL, float* outR,
                            int startPos, int chunk,
                            float dGLL, float dGLR, float dGRL, float dGRR,
                            float& curGLL, float& curGLR, float& curGRL, float& curGRR,
                            bool publishDisplays) noexcept
    {
        if (! isAud)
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
        const bool reverseSlice = (dir == 1);
        const int pitchMode = (! isAud && slicePlayMode == 0 && p.sliceSlot != nullptr)
                                  ? std::clamp (p.sliceSlot->pitchMode.load (std::memory_order_relaxed), 0, 2)
                                  : 0; // 0 = STRETCH, 1 = LOCK, 2 = REPITCH

        const double baseSemis = (! isAud && slicePlayMode == 0)
                                     ? (((double) baseNote - 60.0) + oct * 12.0 + semi + fine / 100.0)
                                     : 0.0;
        const double basePitchRatio = std::exp2 (std::clamp (baseSemis, -48.0, 48.0) / 12.0);

        if (table != nullptr && table->count >= SliceTable::kMinSlices)
        {
            sliceCount = table->count;
            if (activeSliceIdx >= sliceCount)
                activeSliceIdx = (slicePlayMode == 0 && ! isAud) ? (activeSliceIdx % sliceCount) : (sliceCount - 1);
            if (activeSliceIdx < 0)
                activeSliceIdx = 0;

            const SliceMeta meta = table->meta[(size_t) activeSliceIdx];
            const double st01 = std::clamp ((double) table->markers[(size_t) activeSliceIdx], 0.0, 1.0);
            const double en01 = std::clamp ((double) table->markers[(size_t) (activeSliceIdx + 1)], st01 + 1.0e-5, 1.0);
            mainCursor.sliceStart = st01 * maxIdx;
            mainCursor.sliceEnd   = std::max (mainCursor.sliceStart + 1.0, en01 * maxIdx);
            mainCursor.totalSemis = std::clamp (baseSemis + (double) meta.tuneSemis, -48.0, 48.0);
            mainCursor.inc        = std::exp2 (mainCursor.totalSemis / 12.0) * (data->sampleRate / hostSr);
            mainCursor.pan        = std::clamp (meta.pan, -1.0f, 1.0f);
            ns_dsp::computeStereoPanMatrix (mainCursor.pan, mainCursor.gLL, mainCursor.gLR, mainCursor.gRL, mainCursor.gRR);
        }
        else if (slicePlayMode == 0 && ! isAud)
        {
            sliceChoking = true;
        }

        const double decay01 = (p.slicerDecay != nullptr)
                                   ? std::clamp ((double) p.slicerDecay->load (std::memory_order_relaxed), 0.0, 1.0)
                                   : 1.0;
        const bool fullDecay = (decay01 >= 0.995);
        const double decayTauSec = fullDecay ? 1.0e6 : (0.008 * std::pow (2.5 / 0.008, decay01));

        const double bpm = (p.hostBpm != nullptr)
                               ? std::clamp ((double) p.hostBpm->load (std::memory_order_relaxed), 20.0, 300.0)
                               : 120.0;
        const double totalBeats = computeLoopBeats();
        const double samplesPerBeat = (60.0 / bpm) * hostSr;
        const double invSr = 1.0 / std::max (1.0, hostSr);
        const double chokeStep = 1.0 / std::clamp (hostSr * 0.003, 16.0, 256.0);

        auto computeSlotSamples = [&] (double sStart, double sEnd) noexcept -> double
        {
            const double baseSlot = std::max (1.0, ((sEnd - sStart) / std::max (1.0, maxIdx)) * totalBeats * samplesPerBeat);
            if (pitchMode == 2) // REPITCH: en C4 dura la mitad y corre al doble
                return std::max (1.0, baseSlot / std::max (0.0625, basePitchRatio));
            return baseSlot;
        };

        double curSlotSamples = computeSlotSamples (mainCursor.sliceStart, mainCursor.sliceEnd);

        // Modo 1 (LOCK): Time-Lock con SignalsmithStretch en Sync
        if (pitchMode == 1 && ! isAud && slicePlayMode == 0 && sliceCount >= SliceTable::kMinSlices && table != nullptr)
        {
            if (preparedSr != hostSr)
                prepareWarpBuffers (hostSr);
            if (lastSlicePitchMode != 1)
            {
                lastSlicePitchMode = 1;
                primeSliceStretch (mainCursor, curSlotSamples);
                lockHeadFadePhase = 0.0;
            }

            const double formAmt = (p.formants != nullptr)
                                       ? std::clamp ((double) p.formants->load (std::memory_order_relaxed), 0.0, 1.0)
                                       : 1.0;
            const double lockTailCoef = std::exp (-1.0 / std::max (16.0, hostSr * 0.0015));
            const double headFadeInc  = 1.0 / std::max (8.0, hostSr * 0.0008);

            int offset = 0;
            while (offset < chunk && isActive())
            {
                int sub = std::min (chunk - offset, kMaxWarpOut);
                const double remainInSlot = std::max (1.0, curSlotSamples - syncStepPhase);
                if ((double) sub > remainInSlot)
                    sub = std::max (1, (int) std::ceil (remainInSlot));

                const double srcLen = std::max (1.0, mainCursor.sliceEnd - mainCursor.sliceStart);
                const double speedRate = std::clamp (srcLen / std::max (1.0, curSlotSamples), 0.05, 4.0);

                stretch.setTransposeSemitones ((float) mainCursor.totalSemis);
                stretch.setFormantBase (0.0f);
                stretch.setFormantSemitones ((float) (mainCursor.totalSemis * (1.0 - formAmt)), true);

                stretchInAccum += (double) sub * speedRate;
                const int inCount = std::clamp ((int) std::floor (stretchInAccum), 0, kMaxWarpIn);
                stretchInAccum -= (double) inCount;

                const double dirSign = reverseSlice ? -1.0 : 1.0;
                for (int k = 0; k < inCount; ++k)
                {
                    if (mainCursor.pos >= mainCursor.sliceStart && mainCursor.pos <= mainCursor.sliceEnd)
                    {
                        ns_dsp::readSampleHQ (src0, src1, data->numSamples, mainCursor.pos, 1.0, inBufL[(size_t) k], inBufR[(size_t) k]);
                        mainCursor.pos += dirSign;
                    }
                    else
                    {
                        inBufL[(size_t) k] = 0.0f;
                        inBufR[(size_t) k] = 0.0f;
                    }
                }

                float* inPtrs[2]  = { inBufL.data(), inBufR.data() };
                float* outPtrs[2] = { outBufL.data(), outBufR.data() };
                stretch.process (inPtrs, inCount, outPtrs, sub);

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
                        sliceFadeGain -= chokeStep;
                        if (sliceFadeGain <= 0.0)
                        {
                            reset();
                            break;
                        }
                    }

                    const double decayGain = fullDecay ? 1.0 : std::exp (-mainCursor.elapsedSec / decayTauSec);
                    mainCursor.elapsedSec += invSr;

                    if (lockHeadFadePhase < 1.0)
                        lockHeadFadePhase = std::min (1.0, lockHeadFadePhase + headFadeInc);
                    const float headGain = (float) ns_dsp::raisedCosine01 (lockHeadFadePhase);
                    const float chGain   = sliceChoking ? (float) ns_dsp::raisedCosine01 (sliceFadeGain) : 1.0f;
                    const float envG     = (float) decayGain * chGain;

                    float rawL = outBufL[(size_t) i] * headGain * envG;
                    float rawR = outBufR[(size_t) i] * headGain * envG;

                    if (lockTailEnv > 1.0e-4)
                    {
                        rawL += lockTailL * (float) lockTailEnv;
                        rawR += lockTailR * (float) lockTailEnv;
                        lockTailEnv *= lockTailCoef;
                    }

                    lastLockOutL = rawL;
                    lastLockOutR = rawR;

                    // Paneo individual por slice y luego filtro estereo
                    const float pL = mainCursor.gLL * rawL + mainCursor.gLR * rawR;
                    const float pR = mainCursor.gRL * rawL + mainCursor.gRR * rawR;

                    float fL = 0.0f, fR = 0.0f;
                    filter.processStereo ((double) pL, (double) pR, fL, fR);

                    curGLL += dGLL; curGLR += dGLR; curGRL += dGRL; curGRR += dGRR;
                    const float busL = curGLL * fL + curGLR * fR;
                    const float busR = curGRL * fL + curGRR * fR;

                    const float g = env * velGain * vol;
                    outL[startPos + offset + i] += busL * g;
                    if (outR != nullptr)
                        outR[startPos + offset + i] += busR * g;

                    syncStepPhase += 1.0;
                }

                if (! isActive())
                    break;

                if (syncStepPhase >= curSlotSamples)
                {
                    syncStepPhase -= curSlotSamples;
                    lockTailL = lastLockOutL;
                    lockTailR = lastLockOutR;
                    lockTailEnv = 1.0;

                    activeSliceIdx = reverseSlice
                                         ? ((activeSliceIdx - 1 + sliceCount) % sliceCount)
                                         : ((activeSliceIdx + 1) % sliceCount);
                    const SliceMeta nextMeta = table->meta[(size_t) activeSliceIdx];
                    const double st01 = std::clamp ((double) table->markers[(size_t) activeSliceIdx], 0.0, 1.0);
                    const double en01 = std::clamp ((double) table->markers[(size_t) (activeSliceIdx + 1)], st01 + 1.0e-5, 1.0);
                    const double sStart = st01 * maxIdx;
                    const double sEnd   = std::max (sStart + 1.0, en01 * maxIdx);
                    const double totalSemis = std::clamp (baseSemis + (double) nextMeta.tuneSemis, -48.0, 48.0);
                    const double inc = std::exp2 (totalSemis / 12.0) * (data->sampleRate / hostSr);

                    initSliceCursor (mainCursor, activeSliceIdx, sStart, sEnd, inc, totalSemis, nextMeta.pan, reverseSlice);
                    curSlotSamples = computeSlotSamples (sStart, sEnd);
                    primeSliceStretch (mainCursor, curSlotSamples);
                    lockHeadFadePhase = 0.0;
                }

                offset += sub;
            }
            return;
        }

        lastSlicePitchMode = pitchMode;
        const bool useStretchTail = (! isAud && slicePlayMode == 0 && pitchMode == 0);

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
                updateFilterAndDisplay (p, ftype, cutBase, reso, envAmt, keyTrack, fenv, publishDisplays && ! isAud, p.dispFilter);

            if (sliceChoking)
            {
                sliceFadeGain -= chokeStep;
                if (sliceFadeGain <= 0.0)
                {
                    reset();
                    break;
                }
            }

            // En Sync: pasar al siguiente slice usando crossfade dual-slot sin clic
            if (! isAud && slicePlayMode == 0 && sliceCount >= SliceTable::kMinSlices && table != nullptr)
            {
                if (syncStepPhase >= curSlotSamples)
                {
                    syncStepPhase -= curSlotSamples;
                    if (mainCursor.active)
                        promoteMainToFadeOut();

                    activeSliceIdx = reverseSlice
                                         ? ((activeSliceIdx - 1 + sliceCount) % sliceCount)
                                         : ((activeSliceIdx + 1) % sliceCount);

                    const SliceMeta nextMeta = table->meta[(size_t) activeSliceIdx];
                    const double st01 = std::clamp ((double) table->markers[(size_t) activeSliceIdx], 0.0, 1.0);
                    const double en01 = std::clamp ((double) table->markers[(size_t) (activeSliceIdx + 1)], st01 + 1.0e-5, 1.0);
                    const double sStart = st01 * maxIdx;
                    const double sEnd   = std::max (sStart + 1.0, en01 * maxIdx);
                    const double totalSemis = std::clamp (baseSemis + (double) nextMeta.tuneSemis, -48.0, 48.0);
                    const double inc = std::exp2 (totalSemis / 12.0) * (data->sampleRate / hostSr);

                    initSliceCursor (mainCursor, activeSliceIdx, sStart, sEnd, inc, totalSemis, nextMeta.pan, reverseSlice);
                    curSlotSamples = computeSlotSamples (sStart, sEnd);
                }
                syncStepPhase += 1.0;
            }

            float mL = 0.0f, mR = 0.0f;
            bool mainEnded = false;
            readCursorAudio (mainCursor, src0, src1, useStretchTail, fullDecay, decayTauSec, invSr, mL, mR, mainEnded);

            float fOutL = 0.0f, fOutR = 0.0f;
            if (fadeCursor.active)
            {
                bool fadeEnded = false;
                readCursorAudio (fadeCursor, src0, src1, useStretchTail, fullDecay, decayTauSec, invSr, fOutL, fOutR, fadeEnded);
                fadeCursor.fadeOutPhase += fadeCursor.fadeOutStep;
                const float wFade = (float) (1.0 - ns_dsp::raisedCosine01 (fadeCursor.fadeOutPhase));
                fOutL *= wFade;
                fOutR *= wFade;
                if (fadeCursor.fadeOutPhase >= 1.0 || fadeEnded)
                    fadeCursor.active = false;
            }

            if (mainEnded && ! fadeCursor.active)
            {
                reset();
                break;
            }

            const float chGain = sliceChoking ? (float) ns_dsp::raisedCosine01 (sliceFadeGain) : 1.0f;
            const float mixL = (mL + fOutL) * chGain;
            const float mixR = (mR + fOutR) * chGain;

            float fL = 0.0f, fR = 0.0f;
            filter.processStereo ((double) mixL, (double) mixR, fL, fR);

            curGLL += dGLL; curGLR += dGLR; curGRL += dGRL; curGRR += dGRR;
            const float busL = curGLL * fL + curGLR * fR;
            const float busR = curGRL * fL + curGRR * fR;

            const float g = env * velGain * vol;
            outL[startPos + i] += busL * g;
            if (outR != nullptr)
                outR[startPos + i] += busR * g;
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
        seekBufL.assign ((size_t) maxSeek, 0.0f);
        seekBufR.assign ((size_t) maxSeek, 0.0f);
    }

    double computeWarpSpeedRate (const SamplerParams& p) const noexcept
    {
        double tempoRatio = 1.0;
        const bool syncOn = (p.bpmSync != nullptr) && (p.bpmSync->load (std::memory_order_relaxed) > 0.5f);
        if (syncOn && data != nullptr && data->detectedBpm > 1.0f && p.hostBpm != nullptr)
        {
            const double dawBpm = std::clamp ((double) p.hostBpm->load (std::memory_order_relaxed), 20.0, 300.0);
            tempoRatio = dawBpm / (double) data->detectedBpm;
        }
        return std::clamp (tempoRatio * (data->sampleRate / hostSr), 0.05, 4.0);
    }

    void updateFilterAndDisplay (const SamplerParams& params, int ftype, double cutBase, double reso, double envAmt, double keyTrack,
                                 float fenv, bool publishDisplays, FilterDisplayState* dispFilter) noexcept
    {
        const double mod = std::pow (2.0, envAmt * 7.0 * (double) fenv);
        const double keyOctaves = (((double) baseNote - 60.0) / 12.0) * keyTrack;
        const double fc = std::clamp (cutBase * mod * std::exp2 (keyOctaves), 20.0, 0.45 * hostSr);
        filter.setCustomStore (params.customStore);
        const double morphVal = (params.morph != nullptr) ? (double) params.morph->load (std::memory_order_relaxed) : 0.0;
        filter.setCustomMorph (morphVal);
        filter.setParams (ftype, fc, reso);

        if (publishDisplays && dispFilter != nullptr)
        {
            dispFilter->cutoff.store ((float) fc, std::memory_order_relaxed);
            dispFilter->reso.store ((float) reso, std::memory_order_relaxed);
            dispFilter->morph.store ((float) morphVal, std::memory_order_relaxed);
            dispFilter->writes.fetch_add (1, std::memory_order_relaxed);
        }
    }

    static bool stepSamplePos (double& p, double step, bool& fwd, int dir, bool loopOn, bool oneShot,
                               double sIdx, double lStart, double lEnd, double maxIdx) noexcept
    {
        if (dir == 1)
        {
            p -= step;
            if (loopOn && ! oneShot)
            {
                if (p < lStart)
                    p = lEnd - std::fmod (lStart - p, std::max (1.0, lEnd - lStart));
            }
            else if (p <= sIdx)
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
                p += step;
                if (p >= boundMax)
                {
                    p = boundMax - (p - boundMax);
                    fwd = false;
                }
            }
            else
            {
                p -= step;
                if (p <= boundMin)
                {
                    if (loopOn && ! oneShot)
                    {
                        p = boundMin + (boundMin - p);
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
            p += step;
            if (loopOn && ! oneShot)
            {
                if (p >= lEnd)
                    p = lStart + std::fmod (p - lStart, std::max (1.0, lEnd - lStart));
            }
            else if (p >= maxIdx)
            {
                return true;
            }
        }
        return false;
    }

    inline void readInterpolated (double idx, const float* src0, const float* src1, float& outL, float& outR) const noexcept
    {
        ns_dsp::readSampleHQ (src0, src1, data->numSamples, idx, 1.0, outL, outR);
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

        const int anchorI = std::clamp ((int) anchorPos, 0, data->numSamples - 1);
        const int otherI  = std::clamp ((int) otherPos, 0, data->numSamples - 1);
        const bool stereo = (data->numChannels > 1);

        int bestDelta = 0;
        float bestCorr = -1.0e30f;

        for (int delta = -48; delta <= 48; delta += 4)
        {
            const int baseA = anchorI + delta;
            if (baseA < (int) minB || baseA + 20 >= (int) maxB || otherI + 20 >= data->numSamples)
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

        return std::clamp (anchorPos + (double) bestDelta, minB, maxB);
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
            const float pA = (float) grainPhase;
            const float pB = (pA >= 0.5f) ? (pA - 0.5f) : (pA + 0.5f);
            const float wA = 0.5f * (1.0f - std::cos (6.28318530718f * pA));
            const float wB = 0.5f * (1.0f - std::cos (6.28318530718f * pB));

            float aL = 0.0f, aR = 0.0f, bL = 0.0f, bR = 0.0f;
            readInterpolated (grainReadA, src0, src1, aL, aR);
            readInterpolated (grainReadB, src0, src1, bL, bR);

            outBufL[(size_t) i] = aL * wA + bL * wB;
            outBufR[(size_t) i] = aR * wA + bR * wB;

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
        seekLen = std::clamp (seekLen, 0, (int) seekBufL.size());
        if (seekLen <= 0)
            return;

        const float* src0 = data->ch0.data();
        const float* src1 = (data->numChannels > 1) ? data->ch1.data() : src0;
        const int preRoll = std::min (stretchInLatency, seekLen);
        const double dirSign = (dir == 1) ? -1.0 : 1.0;

        for (int k = 0; k < preRoll; ++k)
        {
            const double idx = pos - dirSign * (double) (preRoll - k);
            if (idx >= 0.0 && idx <= maxIdx)
                readInterpolated (idx, src0, src1, seekBufL[(size_t) k], seekBufR[(size_t) k]);
            else
                seekBufL[(size_t) k] = seekBufR[(size_t) k] = 0.0f;
        }

        for (int k = preRoll; k < seekLen; ++k)
        {
            if (! stretchInputEnded)
            {
                readInterpolated (pos, src0, src1, seekBufL[(size_t) k], seekBufR[(size_t) k]);
                if (stepSamplePos (pos, 1.0, movingForward, dir, loopOn, oneShot, sIdx, lStart, lEnd, maxIdx))
                {
                    stretchInputEnded = true;
                    stretchTailRemaining = stretch.outputLatency() + 64;
                }
            }
            else
            {
                seekBufL[(size_t) k] = seekBufR[(size_t) k] = 0.0f;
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

        stretchInAccum += (double) sub * speedRate;
        const int inCount = std::clamp ((int) std::floor (stretchInAccum), 0, kMaxWarpIn);
        stretchInAccum -= (double) inCount;

        for (int k = 0; k < inCount; ++k)
        {
            if (! stretchInputEnded)
            {
                readInterpolated (pos, src0, src1, inBufL[(size_t) k], inBufR[(size_t) k]);
                if (stepSamplePos (pos, 1.0, movingForward, dir, loopOn, oneShot, sIdx, lStart, lEnd, maxIdx))
                {
                    stretchInputEnded = true;
                    stretchTailRemaining = stretch.outputLatency() + 64;
                }
            }
            else
            {
                inBufL[(size_t) k] = 0.0f;
                inBufR[(size_t) k] = 0.0f;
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

    // Estado del modo SLICER (dual-slot sin clics + audicion)
    bool auditionMode = false;
    bool sliceModeActive = false;
    int slicePlayMode = 0;
    int activeSliceIdx = -1;
    double syncStepPhase = 0.0;
    bool sliceChoking = false;
    double sliceFadeGain = 1.0;
    uint32_t mySliceGen = 0u;
    int lastSlicePitchMode = -1;
    SliceCursor mainCursor;
    SliceCursor fadeCursor;

    float lockTailL = 0.0f;
    float lockTailR = 0.0f;
    double lockTailEnv = 0.0;
    double lockHeadFadePhase = 1.0;
    float lastLockOutL = 0.0f;
    float lastLockOutR = 0.0f;

    bool wasWarpActive = false;
    int lastWarpMode = -1;

    // Estado ligero para modos Beats / Tones (WSOLA sin FFT)
    double grainPhase = 0.0;
    double grainReadA = 0.0;
    double grainReadB = 0.0;

    // Estado SignalsmithStretch para modo Pro y Slicer Time-Lock
    signalsmith::stretch::SignalsmithStretch<float> stretch;
    int stretchInLatency = 0;
    double stretchInAccum = 0.0;
    bool stretchInputEnded = false;
    int stretchTailRemaining = 0;
    std::vector<float> inBufL, inBufR, outBufL, outBufR, seekBufL, seekBufR;

    float panSmooth = 0.0f;
    float panGLL = 1.0f, panGLR = 0.0f, panGRL = 0.0f, panGRR = 1.0f;
};
