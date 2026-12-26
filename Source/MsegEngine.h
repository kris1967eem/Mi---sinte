#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <bitset>
#include <vector>

#include "DiffraktParams.h"
#include "MsegCore.h"

namespace MsegParams
{
    inline juce::String id (int m, const char* suffix) { return "mseg" + juce::String (m + 1) + suffix; }

    inline juce::StringArray getModeNames()   { return { "KEY ON", "NOTE OFF", "LOOP", "SUSTAIN LOOP", "SUSTAIN LOOP RELEASE" }; }
    inline juce::StringArray getTimingNames() { return { "NORMAL", "DOTTED", "TRIPLET" }; }
    inline juce::StringArray getRateNames()   { return { "16/1", "8/1", "4/1", "2/1", "1/1", "1/2", "1/4", "1/8", "1/16", "1/32", "1/64" }; }

    inline void addParameters (juce::AudioProcessorValueTreeState::ParameterLayout& layout, const juce::StringArray& destinations)
    {
        using juce::ParameterID;
        const juce::NormalisableRange<float> unit (0.0f, 1.0f), bipolar (-1.0f, 1.0f);

        for (int m = 0; m < mseg::kNumMsegs; ++m)
        {
            const juce::String n = "MSEG" + juce::String (m + 1) + " ";
            layout.add (std::make_unique<juce::AudioParameterBool>   (ParameterID { id (m, "_poly"), 1 },    n + "Poly", true));
            layout.add (std::make_unique<juce::AudioParameterBool>   (ParameterID { id (m, "_bipolar"), 1 }, n + "Bipolar", false));
            layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { id (m, "_mode"), 1 },    n + "Mode", getModeNames(), 0));
            layout.add (std::make_unique<juce::AudioParameterInt>    (ParameterID { id (m, "_length"), 1 },  n + "Length", 1, mseg::kMaxLength, 1));
            layout.add (std::make_unique<juce::AudioParameterFloat>  (ParameterID { id (m, "_rate"), 1 },    n + "Rate", bipolar, 0.0f));
            layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { id (m, "_timing"), 1 },  n + "Timing", getTimingNames(), 0));
            layout.add (std::make_unique<juce::AudioParameterBool>   (ParameterID { id (m, "_sync"), 1 },    n + "Sync", true));
            layout.add (std::make_unique<juce::AudioParameterFloat>  (ParameterID { id (m, "_vel"), 1 },     n + "Velocity", unit, 0.0f));
            layout.add (std::make_unique<juce::AudioParameterFloat>  (ParameterID { id (m, "_ktrk"), 1 },    n + "Key Track", unit, 0.0f));
            layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { id (m, "_dest"), 1 },    n + "Dest", destinations, 0));
            layout.add (std::make_unique<juce::AudioParameterFloat>  (ParameterID { id (m, "_amt"), 1 },     n + "Amt", bipolar, 0.0f));
        }
    }
}

// Formas, ajustes por bloque y reproductores globales (MONO)
class MsegEngine
{
public:
    static constexpr int kControlRate = 16;
    static constexpr int kExtra = 3;   // destinos extra por MSEG (cualquier parametro continuo)

    struct Config
    {
        mseg::Mode mode = mseg::Mode::KeyOn;
        bool poly = true, bipolar = false;
        float length = 16.0f, vel = 0.0f, ktrk = 0.0f, amt = 0.0f;
        double stepsPerSecond = 8.0;
        int dest = 0;
    };

    explicit MsegEngine (juce::AudioProcessorValueTreeState& state) : apvts (state)
    {
        static const char* const suffixes[kNumRaw] = { "_poly", "_bipolar", "_mode", "_length", "_rate",
                                                       "_timing", "_sync", "_vel", "_ktrk", "_dest", "_amt" };
        for (int m = 0; m < mseg::kNumMsegs; ++m)
        {
            for (int i = 0; i < kNumRaw; ++i)
                raw[(size_t) m][(size_t) i] = apvts.getRawParameterValue (MsegParams::id (m, suffixes[i]));
            ui[(size_t) m] = shapes[(size_t) m] = mseg::Shape::makeDefault();
            position[(size_t) m].store (-1.0f);
        }
        load();
    }

    // ---- Interfaz (hilo de mensajes) -----------------------------------------------------------
    mseg::Shape getShape (int m) const { return mseg::scaled (ui[(size_t) m], currentLength (m)); }

    void setShape (int m, const mseg::Shape& s)
    {
        {
            const juce::SpinLock::ScopedLockType lock (shapeLock);
            ui[(size_t) m] = mseg::scaled (s, currentLength (m));
        }
        dirty.store (true);
        apvts.state.setProperty (property (m), toString (ui[(size_t) m]), nullptr);
    }

    void load()
    {
        for (int m = 0; m < mseg::kNumMsegs; ++m)
        {
            auto s = mseg::Shape::makeDefault();
            fromString (apvts.state.getProperty (property (m)).toString(), s);
            for (int k = 0; k < kExtra; ++k)
            {
                amounts[slot (m, k)].store ((float) apvts.state.getProperty (amountProperty (m, k), 0.0f));
                bind (m, k, getTarget (m, k));
            }
            const juce::SpinLock::ScopedLockType lock (shapeLock);
            ui[(size_t) m] = s;
        }
        dirty.store (true);
    }

    static juce::String toString (const mseg::Shape& s)
    {
        juce::String text = juce::String (s.loopStart, 4) + "," + juce::String (s.loopEnd, 4) + "," + (s.pingPong ? "1" : "0") + "," + juce::String (s.span, 4);
        for (int i = 0; i < s.count; ++i)
        {
            const auto& n = s.nodes[(size_t) i];
            text << ";" << juce::String (n.x, 4) << "," << juce::String (n.y, 4) << "," << juce::String (n.curve, 4);
        }
        return text;
    }

    static bool fromString (const juce::String& text, mseg::Shape& s)
    {
        const auto parts = juce::StringArray::fromTokens (text, ";", "");
        if (parts.size() < 3)
            return false;

        const auto loop = juce::StringArray::fromTokens (parts[0], ",", "");
        s.loopStart = loop[0].getFloatValue();
        s.loopEnd = loop[1].getFloatValue();
        s.pingPong = loop[2].getIntValue() != 0;
        s.count = juce::jmin (parts.size() - 1, mseg::kMaxNodes);
        for (int i = 0; i < s.count; ++i)
        {
            const auto v = juce::StringArray::fromTokens (parts[i + 1], ",", "");
            s.nodes[(size_t) i] = { v[0].getFloatValue(), v[1].getFloatValue(), v[2].getFloatValue() };
        }
        // formas antiguas sin "span": ocupan hasta su ultimo nodo
        s.span = loop.size() > 3 ? loop[3].getFloatValue() : juce::jmax (1.0f, s.nodes[(size_t) s.count - 1].x);
        return true;
    }

    // ---- Destinos extra (globales): se guardan con el estado del plugin --------------------------
    juce::String getTarget (int m, int k) const { return apvts.state.getProperty (targetProperty (m, k)).toString(); }
    float getTargetAmount (int m, int k) const noexcept { return amounts[slot (m, k)].load(); }

    void setTarget (int m, int k, const juce::String& id)
    {
        apvts.state.setProperty (targetProperty (m, k), id, nullptr);
        bind (m, k, id);
    }

    void setTargetAmount (int m, int k, float amount)
    {
        amounts[slot (m, k)].store (amount);
        apvts.state.setProperty (amountProperty (m, k), amount, nullptr);
    }

    // Aplica los destinos extra mientras dura el bloque y devuelve cada knob a su valor al salir
    struct ScopedModulation
    {
        explicit ScopedModulation (MsegEngine& e) noexcept : engine (e) { engine.applyGlobal(); }
        ~ScopedModulation() { engine.restoreGlobal(); }
        MsegEngine& engine;
    };

    // Destinos extra que lee la voz: se aplican nota a nota (polifonicos)
    struct VoiceModulation
    {
        VoiceModulation (const MsegEngine* e, const float* values) noexcept
        {
            if (e == nullptr)
                return;

            for (size_t i = 0; i < kSlots; ++i)
            {
                auto* target = e->targetRaw[i].load();
                auto* param = e->targetParam[i].load();
                const float amount = e->amounts[i].load();
                const float value = values[i / (size_t) kExtra];
                if (e->global[i].load() || target == nullptr || param == nullptr || amount == 0.0f || value == 0.0f)
                    continue;

                original[i] = target->load();
                written[i] = param->convertFrom0to1 (juce::jlimit (0.0f, 1.0f, param->convertTo0to1 (original[i]) + value * amount));
                target->store (written[i]);
                modified[i] = target;
            }
        }

        ~VoiceModulation()
        {
            for (size_t i = kSlots; i-- > 0;)
                if (auto* target = modified[i])
                {
                    auto expected = written[i];
                    target->compare_exchange_strong (expected, original[i]);
                }
        }

        std::array<std::atomic<float>*, (size_t) (mseg::kNumMsegs * kExtra)> modified {};
        std::array<float, (size_t) (mseg::kNumMsegs * kExtra)> original {}, written {};
    };

    float getPlayPosition (int m) const noexcept { return position[(size_t) m].load(); }
    float getBpm() const noexcept { return uiBpm.load(); }

    // ---- Audio ---------------------------------------------------------------------------------
    void prepare (double newSampleRate, int maxBlock)
    {
        sampleRate = newSampleRate;
        const size_t size = (size_t) (juce::jmax (maxBlock, 8192) / kControlRate + 2);
        for (auto& v : monoValues)
            v.assign (size, 0.0f);
        for (auto& p : mono)
            p.reset();
        held.reset();
    }

    // Una vez por bloque y antes de las voces
    void processBlock (const juce::MidiBuffer& midi, int numSamples, float bpm) noexcept
    {
        uiBpm.store (bpm);

        bool stale = dirty.load();
        for (int m = 0; m < mseg::kNumMsegs; ++m)
            stale = stale || std::fabs (shapes[(size_t) m].span - currentLength (m)) > 0.001f;

        if (stale)
        {
            const juce::SpinLock::ScopedTryLockType lock (shapeLock);
            if (lock.isLocked())
            {
                for (int m = 0; m < mseg::kNumMsegs; ++m)
                    shapes[(size_t) m] = mseg::scaled (ui[(size_t) m], currentLength (m));
                dirty.store (false);
            }
        }

        for (int m = 0; m < mseg::kNumMsegs; ++m)
        {
            auto value = [this, m] (int i) { return raw[(size_t) m][(size_t) i]->load (std::memory_order_relaxed); };
            auto& c = config[(size_t) m];
            c.poly    = value (0) > 0.5f;
            c.bipolar = value (1) > 0.5f;
            c.mode    = (mseg::Mode) juce::jlimit (0, 4, (int) value (2));
            c.length  = value (3);
            const bool sync = value (6) > 0.5f;
            const double beats = mseg::cycleBeats (value (4), (int) value (5), sync);
            const double tempo = sync ? juce::jlimit (20.0, 999.0, (double) bpm) : 120.0;   // libre: referencia fija
            c.stepsPerSecond = (tempo / 60.0) / beats;   // 1/1: una unidad de LENGTH = 1 compas
            c.vel     = value (7);
            c.ktrk    = sync ? 0.0f : value (8);                                              // como en Dune: solo sin SYNC
            c.dest    = (int) value (9);
            c.amt     = value (10);
        }

        auto it = midi.cbegin();
        const auto end = midi.cend();
        const int steps = juce::jmin ((int) monoValues[0].size(), (numSamples + kControlRate - 1) / kControlRate);

        for (int step = 0; step < steps; ++step)
        {
            const int limit = (step == steps - 1) ? numSamples : (step + 1) * kControlRate;
            while (it != end && (*it).samplePosition < limit)
            {
                const int at = (*it).samplePosition;
                auto last = it;
                for (; last != end && (*last).samplePosition == at; ++last)
                    if (! (*last).getMessage().isNoteOn())
                        handle ((*last).getMessage());
                for (; it != last; ++it)
                    if ((*it).getMessage().isNoteOn())
                        handle ((*it).getMessage());
            }

            const double seconds = (double) juce::jmin (kControlRate, numSamples - step * kControlRate) / sampleRate;

            for (int m = 0; m < mseg::kNumMsegs; ++m)
            {
                const auto& c = config[(size_t) m];
                auto& p = mono[(size_t) m];
                const bool silent = ! p.active && ! (c.mode == mseg::Mode::NoteOff && held.any());
                monoValues[(size_t) m][(size_t) step] = silent ? 0.0f : output (m, (float) p.pos, monoVelocity);
                p.advance (seconds * c.stepsPerSecond * keyFactor (m, monoNote), c.mode, c.length, shapes[(size_t) m]);
            }
        }
        for (; it != end; ++it)
            handle ((*it).getMessage());

        for (int m = 0; m < mseg::kNumMsegs; ++m)
            if (! config[(size_t) m].poly)
                position[(size_t) m].store (mono[(size_t) m].active ? (float) mono[(size_t) m].pos : -1.0f);
    }

    const Config& getConfig (int m) const noexcept { return config[(size_t) m]; }
    const mseg::Shape& getAudioShape (int m) const noexcept { return shapes[(size_t) m]; }

    float getMonoValue (int m, int samplePos) const noexcept
    {
        const auto& v = monoValues[(size_t) m];
        return v.empty() ? 0.0f : v[(size_t) juce::jlimit (0, (int) v.size() - 1, samplePos / kControlRate)];
    }

    // Valor de modulacion: unipolar 0..1 o bipolar -1..1, escalado por la velocidad
    float output (int m, float pos, float velocity) const noexcept
    {
        const auto& c = config[(size_t) m];
        const float y = mseg::evaluate (shapes[(size_t) m], juce::jmin (pos, c.length));
        return (c.bipolar ? y * 2.0f - 1.0f : y) * (1.0f - c.vel * (1.0f - velocity));
    }

    double keyFactor (int m, int note) const noexcept
    {
        return std::pow (2.0, (double) config[(size_t) m].ktrk * (note - 60) / 12.0);
    }

    // La voz mas reciente mueve el cursor de las MSEG polifonicas
    void setPolyPosition (int m, float pos) const noexcept { position[(size_t) m].store (pos); }

private:
    static constexpr int kNumRaw = 11;
    float currentLength (int m) const noexcept { return juce::jmax (1.0f, raw[(size_t) m][3]->load()); }
    static juce::Identifier property (int m) { return juce::Identifier ("msegShape" + juce::String (m + 1)); }
    static juce::Identifier targetProperty (int m, int k) { return juce::Identifier ("msegTarget" + juce::String (m + 1) + "_" + juce::String (k + 1)); }
    static juce::Identifier amountProperty (int m, int k) { return juce::Identifier ("msegAmount" + juce::String (m + 1) + "_" + juce::String (k + 1)); }
    static size_t slot (int m, int k) noexcept { return (size_t) (m * kExtra + k); }
    static constexpr size_t kSlots = (size_t) (mseg::kNumMsegs * kExtra);

    void bind (int m, int k, const juce::String& id)
    {
        auto* param = id.isEmpty() ? nullptr : apvts.getParameter (id);
        targetRaw[slot (m, k)].store (param == nullptr ? nullptr : apvts.getRawParameterValue (id));
        targetParam[slot (m, k)].store (param);
        global[slot (m, k)].store (! isVoiceParameter (id));
    }

    // Parametros que cada voz lee por si misma (el resto es comun a todo el sinte)
    static bool isVoiceParameter (const juce::String& id)
    {
        if (id.endsWith ("pan") || id.contains ("fxmix"))
            return false;
        if (id.startsWith ("smp_"))
            return true;
        for (int l = 0; l < diffrakt::kNumLayers; ++l)
            for (int o = 0; o < diffrakt::kNumOscKinds; ++o)
                if (id.startsWith (diffrakt::unitPrefix (l, o)))
                    return true;
        return false;
    }

    void applyGlobal() noexcept
    {
        for (size_t i = 0; i < kSlots; ++i)
        {
            modified[i] = nullptr;
            const int m = (int) i / kExtra;
            auto* target = targetRaw[i].load();
            auto* param = targetParam[i].load();
            const float amount = amounts[i].load();
            if (! global[i].load() || target == nullptr || param == nullptr || amount == 0.0f)
                continue;

            const float value = getMonoValue (m, 0);
            if (value == 0.0f)
                continue;

            original[i] = target->load();
            const float moved = juce::jlimit (0.0f, 1.0f, param->convertTo0to1 (original[i]) + value * amount);
            written[i] = param->convertFrom0to1 (moved);
            target->store (written[i]);
            modified[i] = target;
        }
    }

    void restoreGlobal() noexcept
    {
        // en orden inverso, y sin pisar un knob que se haya movido entretanto
        for (size_t i = kSlots; i-- > 0;)
            if (auto* target = modified[i])
            {
                auto expected = written[i];
                target->compare_exchange_strong (expected, original[i]);
            }
    }

    std::array<std::atomic<std::atomic<float>*>, kSlots> targetRaw {};
    std::array<std::atomic<juce::RangedAudioParameter*>, kSlots> targetParam {};
    std::array<std::atomic<float>, kSlots> amounts {};
    std::array<std::atomic<bool>, kSlots> global {};
    std::array<std::atomic<float>*, kSlots> modified {};
    std::array<float, kSlots> original {}, written {};

    void handle (const juce::MidiMessage& msg) noexcept
    {
        if (msg.isNoteOn())
        {
            monoNote = msg.getNoteNumber();
            monoVelocity = msg.getFloatVelocity();
            const bool first = held.none();
            held.set ((size_t) monoNote);
            for (int m = 0; m < mseg::kNumMsegs; ++m)
            {
                const auto mode = config[(size_t) m].mode;
                // KEY ON reinicia en cada tecla; los loops solo en la primera (legato)
                if (first || mode == mseg::Mode::KeyOn || mode == mseg::Mode::NoteOff)
                    mono[(size_t) m].noteOn (mode);
            }
        }
        else if (msg.isNoteOff() || msg.isAllNotesOff() || msg.isAllSoundOff())
        {
            const bool had = held.any();
            if (msg.isNoteOff())
                held.reset ((size_t) msg.getNoteNumber());
            else
                held.reset();

            if (had && held.none())
                for (int m = 0; m < mseg::kNumMsegs; ++m)
                    mono[(size_t) m].noteOff (config[(size_t) m].mode);
        }
    }

    juce::AudioProcessorValueTreeState& apvts;
    std::array<std::array<std::atomic<float>*, kNumRaw>, mseg::kNumMsegs> raw {};
    std::array<mseg::Shape, mseg::kNumMsegs> ui {}, shapes {};
    juce::SpinLock shapeLock;
    std::atomic<bool> dirty { true };
    std::array<Config, mseg::kNumMsegs> config {};
    std::array<mseg::Player, mseg::kNumMsegs> mono {};
    std::array<std::vector<float>, mseg::kNumMsegs> monoValues;
    mutable std::array<std::atomic<float>, mseg::kNumMsegs> position {};
    std::atomic<float> uiBpm { 120.0f };
    std::bitset<128> held;
    double sampleRate = 44100.0;
    int monoNote = 60;
    float monoVelocity = 1.0f;
};
