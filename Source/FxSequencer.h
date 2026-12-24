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
    inline constexpr int kLanes = 3;       // curvas A y B, y probabilidad, por pista
    inline constexpr int kProbLane = 2;
    inline constexpr int kPatterns = 8;
    inline constexpr int kRes = 8;                          // puntos de curva por paso
    inline constexpr int kPoints = kMaxSteps * kRes;
    inline constexpr const char* kPattern = "fxseq_pattern";
    inline constexpr const char* kSwing   = "fxseq_swing";

    inline juce::String trackLenId (int t) { return "fxseq_len" + juce::String (t); }   // 0 = general

    inline void addParameters (juce::AudioProcessorValueTreeState::ParameterLayout& layout)
    {
        using juce::ParameterID;
        layout.add (std::make_unique<juce::AudioParameterBool>   (ParameterID { kOn, 1 },    "FX Seq On", false));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kSync, 1 },  "FX Seq Sync", StutterParams::getSyncNames(), 0));
        layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kStep, 1 },  "FX Seq Step", StutterParams::getRateNames(), 3));
        layout.add (std::make_unique<juce::AudioParameterInt>    (ParameterID { kLen, 1 },   "FX Seq Steps", 1, kMaxSteps, 16));
        layout.add (std::make_unique<juce::AudioParameterBool>   (ParameterID { kTails, 1 }, "FX Seq Tails", true));
        layout.add (std::make_unique<juce::AudioParameterInt>    (ParameterID { kPattern, 1 }, "FX Seq Pattern", 1, kPatterns, 1));
        layout.add (std::make_unique<juce::AudioParameterFloat>  (ParameterID { kSwing, 1 },   "FX Seq Swing", juce::NormalisableRange<float> (0.0f, 1.0f), 0.0f));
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
        patternRaw = apvts.getRawParameterValue (kPattern);
        swingRaw = apvts.getRawParameterValue (kSwing);
        for (int t = 0; t < kTracks; ++t)
            trackLenRaw[(size_t) t] = apvts.getRawParameterValue (trackLenId (t));
        load();
    }

    // Patron activo, 0..7 (parametro automatizable y mapeable por MIDI)
    int getPattern() const noexcept
    {
        return juce::jlimit (0, FxSeqParams::kPatterns - 1, (int) patternRaw->load() - 1);
    }

    // ---- Curvas (hilo de interfaz) -------------------------------------------------------------
    // Valor por paso 0..1 del parametro elegido; -1 = sin dibujar (manda el knob)
    float getPoint (int t, int lane, int point) const noexcept { return curves[curveIndex (getPattern(), t, lane, point)].load(); }
    void setPoint (int t, int lane, int point, float v) noexcept { curves[curveIndex (getPattern(), t, lane, point)].store (v); }

    void setStepValue (int t, int lane, int step, float v) noexcept
    {
        for (int i = 0; i < FxSeqParams::kRes; ++i)
            setPoint (t, lane, step * FxSeqParams::kRes + i, v);
    }

    void storeCurve (int t, int lane)
    {
        const auto name = curveProperty (getPattern(), t, lane);
        juce::StringArray values;
        bool used = false;

        for (int i = 0; i < FxSeqParams::kPoints; ++i)
        {
            const float v = getPoint (t, lane, i);
            used = used || v >= 0.0f;
            values.add (juce::String (v, 3));
        }

        if (used)
            apvts.state.setProperty (name, values.joinIntoString (","), nullptr);
        else
            apvts.state.removeProperty (name, nullptr);
    }

    void clearCurve (int t, int lane)
    {
        for (int i = 0; i < FxSeqParams::kPoints; ++i)
            setPoint (t, lane, i, -1.0f);
        storeCurve (t, lane);
    }

    // ---- Archivos de secuencia (para usarlas en cualquier preset) ------------------------------
    bool saveToFile (const juce::File& file) const
    {
        juce::XmlElement xml ("FXSEQ");

        for (int i = 0; i < apvts.state.getNumProperties(); ++i)
        {
            const auto name = apvts.state.getPropertyName (i);
            if (name.toString().startsWith ("fxseq"))
                xml.setAttribute (name, apvts.state.getProperty (name).toString());
        }

        for (const auto& id : settingIds())
            if (auto* p = apvts.getParameter (id))
            {
                auto* child = xml.createNewChildElement ("PARAM");
                child->setAttribute ("id", id);
                child->setAttribute ("value", (double) p->getValue());
            }

        return xml.writeTo (file);
    }

    bool loadFromFile (const juce::File& file)
    {
        const auto xml = juce::parseXML (file);
        if (xml == nullptr || ! xml->hasTagName ("FXSEQ"))
            return false;

        for (int i = apvts.state.getNumProperties(); --i >= 0;)
        {
            const auto name = apvts.state.getPropertyName (i);
            if (name.toString().startsWith ("fxseq"))
                apvts.state.removeProperty (name, nullptr);
        }

        for (int i = 0; i < xml->getNumAttributes(); ++i)
            if (xml->getAttributeName (i).startsWith ("fxseq"))
                apvts.state.setProperty (juce::Identifier (xml->getAttributeName (i)), xml->getAttributeValue (i), nullptr);

        const auto allowed = settingIds();
        for (auto* child : xml->getChildIterator())
        {
            const auto id = child->getStringAttribute ("id");
            if (allowed.contains (id))
                if (auto* p = apvts.getParameter (id))
                {
                    p->beginChangeGesture();
                    p->setValueNotifyingHost ((float) child->getDoubleAttribute ("value"));
                    p->endChangeGesture();
                }
        }

        load();
        return true;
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
        {
            for (int lane = 0; lane < FxSeqParams::kLanes; ++lane)
                bindTarget (t, lane, getTarget (t, lane));

            for (int p = 0; p < FxSeqParams::kPatterns; ++p)
            {
                cells[cellIndex (p, t)].store ((std::uint64_t) apvts.state.getProperty (property (p, t)).toString().getHexValue64());

                for (int lane = 0; lane < FxSeqParams::kLanes; ++lane)
                {
                    const auto values = juce::StringArray::fromTokens (apvts.state.getProperty (curveProperty (p, t, lane)).toString(), ",", "");
                    // las curvas antiguas (un valor por paso) se amplian a 8 puntos
                    const int scale = values.size() == FxSeqParams::kMaxSteps ? FxSeqParams::kRes : 1;
                    for (int i = 0; i < FxSeqParams::kPoints; ++i)
                        curves[curveIndex (p, t, lane, i)].store (i / scale < values.size() ? values[i / scale].getFloatValue() : -1.0f);
                }
            }
        }
    }

    std::uint64_t getCells (int track) const noexcept { return cells[cellIndex (getPattern(), track)].load(); }

    void setCells (int track, std::uint64_t mask)
    {
        const int p = getPattern();
        cells[cellIndex (p, track)].store (mask);
        apvts.state.setProperty (property (p, track), juce::String::toHexString ((juce::int64) mask), nullptr);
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
        return (int) ((long long) swung (beat / stepBeats()) % getLength (track));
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
                ++seed;              // la probabilidad cambia en cada pulsacion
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
        const auto mask = getCells (track);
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
                    const auto absolute = (long long) swung (beat / step);
                    const int index = (int) (absolute % length);
                    target = (active >> index) & 1u ? 1.0f : 0.0f;

                    const float probability = getPoint (track, FxSeqParams::kProbLane, index * FxSeqParams::kRes);
                    if (target > 0.0f && probability >= 0.0f && dice (absolute, track) >= probability)
                        target = 0.0f;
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

        const bool curvesRunning = onRaw->load() > 0.5f && (blockTrigger >= 0 || wasStarted)
                                   && (hasCurve (track, 0, length) || hasCurve (track, 1, length));

        auto run = [&]
        {
            if (! curvesRunning)
            {
                process (buffer);
                return;
            }

            // STUTTER (9) lleva su propio reloj por bloque: no se trocea
            const int total = buffer.getNumSamples();
            const int chunk = track == 9 ? total : 64;

            for (int start = 0; start < total; start += chunk)
            {
                const int size = juce::jmin (chunk, total - start);
                const bool afterTrigger = blockTrigger >= 0 && start >= blockTrigger;
                const double beat = afterTrigger ? (double) (start - blockTrigger) * beatInc
                                                 : blockBeat + (advancing ? (double) start * beatInc : 0.0);

                for (int lane = 0; lane < FxSeqParams::kLanes; ++lane)
                {
                    modified[(size_t) lane] = nullptr;
                    const auto k = (size_t) (track * FxSeqParams::kLanes + lane);
                    auto* raw = targetRaw[k].load();
                    auto* param = targetParam[k].load();
                    float value = 0.0f;
                    if (raw == nullptr || param == nullptr || ! (afterTrigger || wasStarted)
                        || ! curveValue (track, lane, length, swung (beat / step), value))
                        continue;

                    original[(size_t) lane] = raw->load();
                    written[(size_t) lane] = param->convertFrom0to1 (value);
                    raw->store (written[(size_t) lane]);
                    modified[(size_t) lane] = raw;
                }

                juce::AudioBuffer<float> part (buffer.getArrayOfWritePointers(), buffer.getNumChannels(), start, size);
                process (part);

                // si el usuario movio el knob entretanto, se respeta su valor
                for (int lane = FxSeqParams::kLanes; --lane >= 0;)
                    if (auto* raw = modified[(size_t) lane])
                    {
                        auto expected = written[(size_t) lane];
                        raw->compare_exchange_strong (expected, original[(size_t) lane]);
                    }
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

    static size_t cellIndex (int p, int t) noexcept { return (size_t) (p * FxSeqParams::kTracks + t); }

    static size_t curveIndex (int p, int t, int lane, int step) noexcept
    {
        return (size_t) (((p * FxSeqParams::kTracks + t) * FxSeqParams::kLanes + lane) * FxSeqParams::kPoints + step);
    }

    // El patron 1 no lleva sufijo, asi se conserva lo ya dibujado
    static juce::String suffix (int p) { return p == 0 ? juce::String() : "_p" + juce::String (p); }
    static juce::Identifier curveProperty (int p, int t, int lane) { return juce::Identifier ("fxseqCurve" + juce::String (t) + "_" + juce::String (lane) + suffix (p)); }
    static juce::Identifier targetProperty (int t, int lane) { return juce::Identifier ("fxseqTarget" + juce::String (t) + "_" + juce::String (lane)); }

    // Swing: retrasa los pasos pares (2, 4, 6...) hasta un tercio de paso
    double swung (double position) const noexcept
    {
        const double pair = std::floor (position * 0.5);
        const double f = position - pair * 2.0;
        const double split = 1.0 + (double) swingRaw->load() / 3.0;
        return pair * 2.0 + (f < split ? f / split : 1.0 + (f - split) / (2.0 - split));
    }

    // Numero pseudoaleatorio 0..1 estable para cada paso y pista
    float dice (long long step, int track) const noexcept
    {
        std::uint32_t h = (std::uint32_t) step * 2654435761u ^ (std::uint32_t) (track + 1) * 40503u ^ seed * 97531u;
        h ^= h >> 13;
        h *= 1274126177u;
        h ^= h >> 16;
        return (float) (h & 0xffffffu) / 16777216.0f;
    }

    void bindTarget (int t, int lane, const juce::String& id)
    {
        const auto k = (size_t) (t * FxSeqParams::kLanes + lane);
        targetRaw[k].store (id.isEmpty() ? nullptr : apvts.getRawParameterValue (id));
        targetParam[k].store (id.isEmpty() ? nullptr : apvts.getParameter (id));
    }

    bool hasCurve (int track, int lane, int length) const noexcept
    {
        if (targetRaw[(size_t) (track * FxSeqParams::kLanes + lane)].load() == nullptr)
            return false;

        for (int i = 0; i < length * FxSeqParams::kRes; ++i)
            if (getPoint (track, lane, i) >= 0.0f)
                return true;
        return false;
    }

    // position = posicion en pasos (con swing ya aplicado)
    bool curveValue (int track, int lane, int length, double position, float& result) const noexcept
    {
        constexpr int res = FxSeqParams::kRes;
        const int total = length * res;
        const double point = std::fmod (position * res, (double) total);
        const int i = juce::jlimit (0, total - 1, (int) point);
        const float here = getPoint (track, lane, i);
        if (here < 0.0f)
            return false;

        result = here;
        const bool glide = smooth.load();
        const int first = i - i % res;

        bool flat = true;
        for (int k = 1; k < res; ++k)
            flat = flat && juce::approximatelyEqual (getPoint (track, lane, first + k), getPoint (track, lane, first));

        if (flat)
        {
            // paso plano: con SMOOTH se desliza hacia el siguiente
            const float next = getPoint (track, lane, (first + res) % total);
            if (glide && next >= 0.0f)
                result += (next - here) * (float) ((point - first) / res);
        }
        else
        {
            const float next = getPoint (track, lane, (i + 1) % total);
            if (next >= 0.0f && (glide || (i + 1) % res != 0))
                result += (next - here) * (float) (point - std::floor (point));
        }
        return true;
    }

    static juce::StringArray settingIds()
    {
        using namespace FxSeqParams;
        juce::StringArray ids { kSync, kStep, kLen, kTails, kPattern, kSwing };
        for (int t = 0; t < kTracks; ++t)
            ids.add (trackLenId (t));
        return ids;
    }

    static juce::Identifier property (int p, int t) { return juce::Identifier ("fxseqTrack" + juce::String (t) + suffix (p)); }
    double stepBeats() const noexcept { return (double) StutterParams::getRateBeats ((int) stepRaw->load()); }

    juce::AudioProcessorValueTreeState& apvts;
    std::atomic<float>* onRaw = nullptr;
    std::atomic<float>* syncRaw = nullptr;
    std::atomic<float>* stepRaw = nullptr;
    std::atomic<float>* lenRaw = nullptr;
    std::atomic<float>* tailsRaw = nullptr;
    std::atomic<float>* patternRaw = nullptr;
    std::atomic<float>* swingRaw = nullptr;
    std::uint32_t seed = 0;
    std::array<std::atomic<float>*, FxSeqParams::kTracks> trackLenRaw {};
    std::array<std::atomic<std::uint64_t>, (size_t) (FxSeqParams::kTracks * FxSeqParams::kPatterns)> cells {};
    std::atomic<double> uiBeat { -1.0 };
    static constexpr int kNumCurves = FxSeqParams::kTracks * FxSeqParams::kLanes;
    std::array<std::atomic<float>, (size_t) (kNumCurves * FxSeqParams::kPoints * FxSeqParams::kPatterns)> curves {};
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
