#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

// ============================================================================
//  NoiseEngine: 6 tipos de ruido (White, Pink, Brown, Blue, Vinyl, Thor S&H)
//  con filtros LP / HP, Width estereo y Rate. 0% CPU cuando esta apagado.
// ============================================================================
class NoiseEngine
{
public:
    enum NoiseType
    {
        White = 0,
        Pink,
        Brown,
        Blue,
        Vinyl,
        SampleAndHold
    };

    void prepare (double sr)
    {
        if (sr > 0.0)
            sampleRate = sr;

        gateAttackInc  = (float) (1.0 / (0.004 * sampleRate));
        gateReleaseCoef = (float) std::exp (std::log (0.0001) / (0.060 * sampleRate));
        reset();
    }

    void reset()
    {
        gateLevel = 0.0f;
        gateOn = false;
        heldNotes = 0;

        for (auto& c : ch)
            c = ChannelState();
        shPhase = 0.0;
        shValL = shValR = 0.0f;
        vinylTimerL = vinylTimerR = 0;
    }

    void processMidi (const juce::MidiBuffer& midi) noexcept
    {
        for (const auto meta : midi)
        {
            const auto msg = meta.getMessage();
            if (msg.isNoteOn())
            {
                ++heldNotes;
                gateOn = true;
            }
            else if (msg.isNoteOff())
            {
                heldNotes = std::max (0, heldNotes - 1);
                if (heldNotes == 0)
                    gateOn = false;
            }
            else if (msg.isAllNotesOff() || msg.isAllSoundOff())
            {
                heldNotes = 0;
                gateOn = false;
            }
        }
    }

    void process (juce::AudioBuffer<float>& buffer, bool enabled, int type,
                  float lpHz, float hpHz, float width01, float rateHz, float vol) noexcept
    {
        if (! enabled || vol <= 0.0001f)
        {
            gateLevel = 0.0f;
            return;
        }

        if (! gateOn && gateLevel <= 0.0001f)
            return;

        const int n = buffer.getNumSamples();
        const int numCh = buffer.getNumChannels();
        if (n <= 0 || numCh < 1)
            return;

        updateFilterCoeffs (lpHz, hpHz);

        const float width = std::clamp (width01, 0.0f, 1.0f) * 1.4f;
        const double shInc = (double) std::clamp (rateHz, 20.0f, 20000.0f) / sampleRate;
        const float vinylProb = std::clamp ((rateHz - 20.0f) / 19980.0f, 0.01f, 1.0f) * 0.0035f;

        float* outL = buffer.getWritePointer (0);
        float* outR = (numCh > 1) ? buffer.getWritePointer (1) : nullptr;

        for (int i = 0; i < n; ++i)
        {
            if (gateOn)
                gateLevel = std::min (1.0f, gateLevel + gateAttackInc);
            else
            {
                gateLevel *= gateReleaseCoef;
                if (gateLevel <= 0.0001f)
                {
                    gateLevel = 0.0f;
                    break;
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
                    if ((nextWhite (rngL) * 0.5f + 0.5f) < vinylProb)
                        popL = nextWhite (rngL) * 0.85f;
                    if ((nextWhite (rngR) * 0.5f + 0.5f) < vinylProb)
                        popR = nextWhite (rngR) * 0.85f;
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

            // Anchura estereo M/S
            const float mid  = 0.5f * (l + r);
            const float side = 0.5f * (l - r) * width;
            l = mid + side;
            r = mid - side;

            // Filtros LP y HP por canal
            l = processFilters (ch[0], l);
            r = processFilters (ch[1], r);

            const float g = gateLevel * vol * 0.35f;
            outL[i] += l * g;
            if (outR != nullptr)
                outR[i] += r * g;
        }
    }

private:
    struct ChannelState
    {
        float b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;
        float brown = 0.0f, prevWhite = 0.0f, crackle = 0.0f;
        float lp1 = 0.0f, lp2 = 0.0f;
        float hp1 = 0.0f, hp2 = 0.0f;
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

    void updateFilterCoeffs (float lpHz, float hpHz) noexcept
    {
        const double fcLp = std::clamp ((double) lpHz, 60.0, 0.48 * sampleRate);
        const double gLp = std::tan (3.14159265358979 * fcLp / sampleRate);
        lpG = (float) (gLp / (1.0 + gLp));

        const double fcHp = std::clamp ((double) hpHz, 20.0, 0.45 * sampleRate);
        const double gHp = std::tan (3.14159265358979 * fcHp / sampleRate);
        hpG = (float) (gHp / (1.0 + gHp));
    }

    float processFilters (ChannelState& s, float x) const noexcept
    {
        // LP 12 dB
        float v = (x - s.lp1) * lpG;
        float y = v + s.lp1;
        s.lp1 = y + v;
        v = (y - s.lp2) * lpG;
        y = v + s.lp2;
        s.lp2 = y + v;

        // HP 12 dB
        float vh = (y - s.hp1) * hpG;
        float lp = vh + s.hp1;
        s.hp1 = lp + vh;
        float h1 = y - lp;

        vh = (h1 - s.hp2) * hpG;
        lp = vh + s.hp2;
        s.hp2 = lp + vh;
        return h1 - lp;
    }

    double sampleRate = 44100.0;
    ChannelState ch[2];
    std::uint32_t rngL = 0x12345678u;
    std::uint32_t rngR = 0x9abcdef1u;
    double shPhase = 0.0;
    float shValL = 0.0f, shValR = 0.0f;
    int vinylTimerL = 0, vinylTimerR = 0;

    float lpG = 0.9f, hpG = 0.01f;
    float gateLevel = 0.0f;
    float gateAttackInc = 0.01f, gateReleaseCoef = 0.999f;
    bool gateOn = false;
    int heldNotes = 0;
};

// ============================================================================
//  SamplerData + SamplerLoader + SamplerVoiceEngine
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

        // Limite seguro de hasta ~60 s a 48 kHz para cuidar la RAM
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

        // Precalcular picos para dibujar el WaveDisplay sin gasto de CPU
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
    std::atomic<float>* dirMode   = nullptr; // 0 = FWD, 1 = BWD, 2 = PING-PONG
    std::atomic<float>* loopOn    = nullptr;
    std::atomic<float>* oneShot   = nullptr;
    std::shared_ptr<const SamplerData> data = nullptr;
    std::atomic<float>* dispPlayhead01 = nullptr;
};

class SamplerVoiceEngine
{
public:
    void setSampleRate (double sr)
    {
        if (sr > 0.0)
        {
            hostSr = sr;
            attackInc   = (float) (1.0 / (0.003 * hostSr));
            releaseCoef = (float) std::exp (std::log (0.0001) / (0.025 * hostSr));
        }
    }

    void setData (std::shared_ptr<const SamplerData> newData) { data = std::move (newData); }

    void startNote (int midiNote, float velocity, const SamplerParams& p)
    {
        if (data == nullptr || data->numSamples < 8)
        {
            active = false;
            return;
        }

        baseNote = midiNote;
        velGain = velocity * 0.45f;
        active = true;
        releasing = false;
        envLevel = 0.0f;

        const double start01 = (p.start != nullptr) ? (double) p.start->load() : 0.0;
        const double lStart01 = (p.loopStart != nullptr) ? (double) p.loopStart->load() : 0.0;
        const double lEnd01   = (p.loopEnd != nullptr)   ? (double) p.loopEnd->load()   : 1.0;
        const int dir         = (p.dirMode != nullptr)   ? (int) p.dirMode->load()      : 0;
        const bool isLoop     = (p.loopOn != nullptr)    && (p.loopOn->load() > 0.5f);

        const double maxIdx = (double) (data->numSamples - 1);
        const double sIdx = std::clamp (start01, 0.0, 0.98) * maxIdx;
        const double eIdx = isLoop ? (std::clamp (std::max (lEnd01, lStart01 + 0.01), 0.01, 1.0) * maxIdx) : maxIdx;

        if (dir == 1) // BWD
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
            return; // En modo 1-Shot continua hasta el final del sample

        if (allowTailOff)
            releasing = true;
        else
            reset();
    }

    void reset()
    {
        active = false;
        releasing = false;
        envLevel = 0.0f;
    }

    bool isActive() const noexcept { return active; }

    void renderChunk (const SamplerParams& p, juce::AudioBuffer<float>& out,
                      int startPos, int chunk, bool publishPlayhead) noexcept
    {
        if (! active || data == nullptr || data->numSamples < 8)
        {
            active = false;
            return;
        }

        const bool isOn = (p.on != nullptr) && (p.on->load (std::memory_order_relaxed) > 0.5f);
        if (! isOn)
        {
            reset();
            return;
        }

        const float vol      = (p.vol != nullptr) ? p.vol->load (std::memory_order_relaxed) : 0.8f;
        const double oct     = (p.oct != nullptr) ? (double) p.oct->load() : 0.0;
        const double semi    = (p.semi != nullptr) ? (double) p.semi->load() : 0.0;
        const double fine    = (p.fine != nullptr) ? (double) p.fine->load() : 0.0;
        const int dir        = (p.dirMode != nullptr) ? (int) p.dirMode->load() : 0;
        const bool loopOn    = (p.loopOn != nullptr) && (p.loopOn->load() > 0.5f);
        const bool oneShot   = (p.oneShot != nullptr) && (p.oneShot->load() > 0.5f);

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
            if (releasing)
            {
                envLevel *= releaseCoef;
                if (envLevel <= 0.0001f)
                {
                    reset();
                    break;
                }
            }
            else if (envLevel < 1.0f)
            {
                envLevel = std::min (1.0f, envLevel + attackInc);
            }

            const int i0 = std::clamp ((int) pos, 0, data->numSamples - 1);
            const int i1 = std::min (i0 + 1, data->numSamples - 1);
            const float fr = (float) (pos - (double) i0);

            const float sL = src0[i0] + (src0[i1] - src0[i0]) * fr;
            const float sR = src1[i0] + (src1[i1] - src1[i0]) * fr;

            const float g = envLevel * velGain * vol;
            outL[startPos + i] += sL * g;
            if (outR != nullptr)
                outR[startPos + i] += sR * g;

            // Avanzar cabezal segun modo (FWD, BWD, PING-PONG, LOOP, 1-SHOT)
            if (dir == 1) // BWD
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
            else if (dir == 2) // PING-PONG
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
            else // FWD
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

        if (publishPlayhead && p.dispPlayhead01 != nullptr)
            p.dispPlayhead01->store (active ? (float) (pos / maxIdx) : -1.0f, std::memory_order_relaxed);
    }

private:
    std::shared_ptr<const SamplerData> data;
    double hostSr = 44100.0;
    double pos = 0.0;
    int baseNote = 60;
    float velGain = 0.0f;
    float envLevel = 0.0f;
    float attackInc = 0.01f;
    float releaseCoef = 0.99f;
    bool active = false;
    bool releasing = false;
    bool movingForward = true;
};
