#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <vector>
#include "StutterParameters.h"

namespace FxSeqParams
{
    inline constexpr const char* kOn    = "fxseq_on";
    inline constexpr const char* kSync  = "fxseq_sync";
    inline constexpr const char* kStep  = "fxseq_step";
    inline constexpr const char* kLen   = "fxseq_len";
    inline constexpr const char* kTails = "fxseq_tails";
    inline constexpr int kTracks = 10;    // una pista por efecto (indice = EffectId)
    inline constexpr int kMaxSteps = 64;
    inline constexpr int kLanes = 2;       // curvas A y B por pista

    inline juce::String trackLenId (int t) { return "fxseq_len" + juce::String (t); }   // 0 = general

    inline void addParameters (juce::AudioProcessorValueTreeState::ParameterLayout& layout)
    {
        using juce::ParameterID;
        layout.add (std::make_unique<juce::AudioParameterBool>   (ParameterID { kOn, 1 },    "FX Seq On", false));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kSync, 1 },  "FX Seq Sync", StutterParams::getSyncNames(), 0));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kStep, 1 },  "FX Seq Step", StutterParams::getRateNames(), 3));
        layout.add (std::make_unique<juce::AudioParameterInt>    (ParameterID { kLen, 1 },   "FX Seq Steps", 1, kMaxSteps, 16));
        layout.add (std::make_unique<juce::AudioParameterBool>   (ParameterID { kTails, 1 }, "FX Seq Tails", true));
        for (int t = 0; t < kTracks; ++t)
            layout.add (std::make_unique<juce::AudioParameterInt> (ParameterID { trackLenId (t), 1 },
                        "FX Seq Track " + juce::String (t + 1) + " Steps", 0, kMaxSteps, 0));
    }
}

// Decide CUANDO actua cada efecto. Una pista sin pasos dibujados no se toca.
class FxSequencer
{
public:
    explicit FxSequencer (juce::AudioProcessorValueTreeState& state) : apvts (state)
    {
        using namespace FxSeqParams;
        onRaw    = apvts.getRawParameterValue (kOn);
        syncRaw  = apvts.getRawParameterValue (kSync);
        stepRaw  = apvts.getRawParameterValue (kStep);
        lenRaw   = apvts.getRawParameterValue (kLen);
        tailsRaw = apvts.getRawParameterValue (kTails);
        for (int t = 0; t < kTracks; ++t)
            trackLenRaw[(size_t) t] = apvts.getRawParameterValue (trackLenId (t));
        load();
    }

    // ---- Curvas (hilo de interfaz) -------------------------------------------------------------
    // Valor por paso 0..1 del parametro elegido; -1 = sin dibujar (manda el knob)
    float getCurve (int t, int lane, int step) const noexcept { return curves[curveIndex (t, lane, step)].load(); }
    void setCurve (int t, int lane, int step, float v) noexcept { curves[curveIndex (t, lane, step)].store (v); }

    void storeCurve (int t, int lane)
    {
        juce::StringArray values;
        for (int i = 0; i < FxSeqParams::kMaxSteps; ++i)
            values.add (juce::String (getCurve (t, lane, i), 3));
        apvts.state.setProperty (curveProperty (t, lane), values.joinIntoString (","), nullptr);
    }

    void clearCurve (int t, int lane)
    {
        for (int i = 0; i < FxSeqParams::kMaxSteps; ++i)
            setCurve (t, lane, i, -1.0f);
        storeCurve (t, lane);
    }

    juce::String getTarget (int t, int lane) const { return apvts.state.getProperty (targetProperty (t, lane)).toString(); }

    void setTarget (int t, int lane, const juce::String& id)
    {
        apvts.state.setProperty (targetProperty (t, lane), id, nullptr);
        bindTarget (t, lane, id);
    }

    bool getSmooth() const noexcept { return smooth.load(); }

    void setSmooth (bool shouldSmooth)
    {
        smooth.store (shouldSmooth);
        apvts.state.setProperty ("fxseqSmooth", shouldSmooth, nullptr);
    }

    // ---- Patron (hilo de interfaz) -------------------------------------------------------------
    void load()
    {
        smooth.store ((bool) apvts.state.getProperty ("fxseqSmooth", false));

        for (int t = 0; t < FxSeqParams::kTracks; ++t)
            for (int lane = 0; lane < FxSeqParams::kLanes; ++lane)
            {
                const auto values = juce::StringArray::fromTokens (apvts.state.getProperty (curveProperty (t, lane)).toString(), ",", "");
                for (int i = 0; i < FxSeqParams::kMaxSteps; ++i)
                    setCurve (t, lane, i, i < values.size() ? values[i].getFloatValue() : -1.0f);
                bindTarget (t, lane, getTarget (t, lane));
            }

        for (int t = 0; t < FxSeqParams::kTracks; ++t)
            cells[(size_t) t].store ((std::uint64_t) apvts.state.getProperty (property (t)).toString().getHexValue64());
    }

    std::uint64_t getCells (int track) const noexcept { return cells[(size_t) track].load(); }

    void setCells (int track, std::uint64_t mask)
    {
        cells[(size_t) track].store (mask);
        apvts.state.setProperty (property (track), juce::String::toHexString ((juce::int64) mask), nullptr);
    }

    int getLength (int track) const noexcept
    {
        const int own = (int) trackLenRaw[(size_t) track]->load();
        return juce::jlimit (1, FxSeqParams::kMaxSteps, own > 0 ? own : (int) lenRaw->load());
    }

    // Paso que esta sonando en una pista (-1 = parado)
    int getPlayStep (int track) const noexcept
    {
        const double beat = uiBeat.load();
        if (beat < 0.0)
            return -1;
        return (int) ((long long) (beat / stepBeats()) % getLength (track));
    }

    // ---- Audio ---------------------------------------------------------------------------------
    void prepare (double newSampleRate)
    {
        sampleRate = newSampleRate;
        dry.setSize (2, kMaxBlock);
        gain.assign (kMaxBlock, 1.0f);
        env.fill (1.0f);
        started = false;
        keyBeat = 0.0;
    }

    void setKeyTrigger (int sample) noexcept { trigger = sample; hostPlaying = false; }
    void setTransport (double ppq, bool playing) noexcept { hostBeat = ppq; hostPlaying = playing; }

    // Una vez por bloque, antes de procesar los efectos
    void beginBlock (int numSamples, double bpm, bool keysHeld) noexcept
    {
        beatInc = ((bpm >= 1.0 && bpm <= 999.0) ? bpm : 120.0) / (60.0 * sampleRate);
        keyMode = syncRaw->load() < 0.5f;
        blockTrigger = keyMode ? juce::jlimit (-1, numSamples - 1, trigger) : -1;
        trigger = -1;

        if (keyMode)
        {
            blockBeat = keyBeat;
            wasStarted = started;
            advancing = keysHeld;            // al soltar, se queda en el paso actual

            if (blockTrigger >= 0)
            {
                started = true;
                keyBeat = (double) (numSamples - blockTrigger) * beatInc;
            }
            else if (started && keysHeld)
            {
                keyBeat += (double) numSamples * beatInc;
            }
        }
        else
        {
            started = false;
            wasStarted = hostPlaying;
            advancing = true;
            blockBeat = juce::jmax (0.0, hostBeat);
        }

        const bool running = keyMode ? started : hostPlaying;
        uiBeat.store (running && onRaw->load() > 0.5f ? (keyMode ? keyBeat : blockBeat) : -1.0);
    }

    template <typename Process>
    void processEffect (int track, juce::AudioBuffer<float>& buffer, Process&& process)
    {
        const int n = juce::jmin (buffer.getNumSamples(), (int) kMaxBlock);
        const auto mask = cells[(size_t) track].load();
        const int length = getLength (track);
        const auto active = length >= 64 ? mask : mask & ((std::uint64_t (1) << length) - 1);
        const bool controlled = onRaw->load() > 0.5f && active != 0;

        const float slew = 1.0f / (float) (sampleRate * 0.003);
        const double step = stepBeats();
        float g = env[(size_t) track];
        bool open = true;

        for (int i = 0; i < n; ++i)
        {
            float target = 1.0f;
            if (controlled)
            {
                const bool afterTrigger = blockTrigger >= 0 && i >= blockTrigger;
                if (afterTrigger || wasStarted)
                {
                    const double beat = afterTrigger ? (double) (i - blockTrigger) * beatInc
                                                     : blockBeat + (advancing ? (double) i * beatInc : 0.0);
                    const int index = (int) ((long long) (beat / step) % length);
                    target = (active >> index) & 1u ? 1.0f : 0.0f;
                }
            }
            g += juce::jlimit (-slew, slew, target - g);
            gain[(size_t) i] = g;
            open = open && g >= 1.0f;
        }
        env[(size_t) track] = g;

        // Las curvas cambian el valor solo mientras se procesa; el knob no se mueve
        std::array<std::atomic<float>*, FxSeqParams::kLanes> modified {};
        std::array<float, FxSeqParams::kLanes> original {}, written {};

        auto run = [&]
        {
            if (onRaw->load() > 0.5f && (blockTrigger >= 0 || wasStarted))
                for (int lane = 0; lane < FxSeqParams::kLanes; ++lane)
                {
                    const auto k = (size_t) (track * FxSeqParams::kLanes + lane);
                    auto* raw = targetRaw[k].load();
                    auto* param = targetParam[k].load();
                    float value = 0.0f;
                    if (raw == nullptr || param == nullptr || ! curveValue (track, lane, length, step, value))
                        continue;

                    original[(size_t) lane] = raw->load();
                    written[(size_t) lane] = param->convertFrom0to1 (value);
                    raw->store (written[(size_t) lane]);
                    modified[(size_t) lane] = raw;
                }

            process();

            // si el usuario movio el knob entretanto, se respeta su valor
            for (int lane = FxSeqParams::kLanes; --lane >= 0;)
                if (auto* raw = modified[(size_t) lane])
                {
                    auto expected = written[(size_t) lane];
                    raw->compare_exchange_strong (expected, original[(size_t) lane]);
                }
        };

        if (open)
        {
            run();
            return;
        }

        // Delay (6) y Reverb (7) con TAILS: se corta la entrada y las colas siguen sonando
        const bool keepTail = (track == 6 || track == 7) && tailsRaw->load() > 0.5f;

        for (int ch = 0; ch < 2; ++ch)
            dry.copyFrom (ch, 0, buffer, ch, 0, n);

        if (keepTail)
            for (int ch = 0; ch < 2; ++ch)
                juce::FloatVectorOperations::multiply (buffer.getWritePointer (ch), gain.data(), n);

        run();

        for (int ch = 0; ch < 2; ++ch)
        {
            auto* out = buffer.getWritePointer (ch);
            const auto* in = dry.getReadPointer (ch);
            for (int i = 0; i < n; ++i)
                out[i] = keepTail ? out[i] + in[i] * (1.0f - gain[(size_t) i])
                                  : in[i] + gain[(size_t) i] * (out[i] - in[i]);
        }
    }

private:
    static constexpr int kMaxBlock = 8192;

    static size_t curveIndex (int t, int lane, int step) noexcept
    {
        return (size_t) ((t * FxSeqParams::kLanes + lane) * FxSeqParams::kMaxSteps + step);
    }

    static juce::Identifier curveProperty (int t, int lane)  { return juce::Identifier ("fxseqCurve" + juce::String (t) + "_" + juce::String (lane)); }
    static juce::Identifier targetProperty (int t, int lane) { return juce::Identifier ("fxseqTarget" + juce::String (t) + "_" + juce::String (lane)); }

    void bindTarget (int t, int lane, const juce::String& id)
    {
        const auto k = (size_t) (t * FxSeqParams::kLanes + lane);
        targetRaw[k].store (id.isEmpty() ? nullptr : apvts.getRawParameterValue (id));
        targetParam[k].store (id.isEmpty() ? nullptr : apvts.getParameter (id));
    }

    // Valor de la curva al inicio del bloque (con SMOOTH, interpolado hasta el paso siguiente)
    bool curveValue (int track, int lane, int length, double step, float& result) const noexcept
    {
        const double beat = (blockTrigger >= 0) ? 0.0 : blockBeat;
        const double position = beat / step;
        const int index = (int) ((long long) position % length);
        const float here = getCurve (track, lane, index);
        if (here < 0.0f)
            return false;

        result = here;
        const float next = getCurve (track, lane, (index + 1) % length);
        if (smooth.load() && next >= 0.0f)
            result += (next - here) * (float) (position - std::floor (position));
        return true;
    }

    static juce::Identifier property (int t) { return juce::Identifier ("fxseqTrack" + juce::String (t)); }
    double stepBeats() const noexcept { return (double) StutterParams::getRateBeats ((int) stepRaw->load()); }

    juce::AudioProcessorValueTreeState& apvts;
    std::atomic<float>* onRaw = nullptr;
    std::atomic<float>* syncRaw = nullptr;
    std::atomic<float>* stepRaw = nullptr;
    std::atomic<float>* lenRaw = nullptr;
    std::atomic<float>* tailsRaw = nullptr;
    std::array<std::atomic<float>*, FxSeqParams::kTracks> trackLenRaw {};
    std::array<std::atomic<std::uint64_t>, FxSeqParams::kTracks> cells {};
    std::atomic<double> uiBeat { -1.0 };
    static constexpr int kNumCurves = FxSeqParams::kTracks * FxSeqParams::kLanes;
    std::array<std::atomic<float>, (size_t) (kNumCurves * FxSeqParams::kMaxSteps)> curves {};
    std::array<std::atomic<std::atomic<float>*>, (size_t) kNumCurves> targetRaw {};
    std::array<std::atomic<juce::RangedAudioParameter*>, (size_t) kNumCurves> targetParam {};
    std::atomic<bool> smooth { false };

    juce::AudioBuffer<float> dry;
    std::vector<float> gain;
    std::array<float, FxSeqParams::kTracks> env {};
    double sampleRate = 44100.0, beatInc = 0.0, blockBeat = 0.0, keyBeat = 0.0, hostBeat = 0.0;
    int trigger = -1, blockTrigger = -1;
    bool keyMode = true, started = false, wasStarted = false, advancing = false, hostPlaying = false;
};
