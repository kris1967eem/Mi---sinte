#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <algorithm>
#include <array>
#include <atomic>
#include "ArpEngine.h"
#include "ArpTypes.h"
#include "../SynthVoice.h"

namespace arp_core
{
    class DiffraktSynth : public juce::Synthesiser
    {
    public:
        void setMaxPolyphony (int maxVoices) noexcept
        {
            maxPoly = std::clamp (maxVoices, 1, 32);
        }

        void noteOnStream (int stream, int midiChannel, int midiNote, float vel1, float vel2, float slideSec)
        {
            const juce::ScopedLock sl (lock);
            auto* sound = findSoundFor (midiChannel, midiNote);
            if (sound == nullptr)
                return;

            int activeCount = 0;
            for (auto* v : voices)
                if (v->isVoiceActive())
                    ++activeCount;

            juce::SynthesiserVoice* chosen = nullptr;
            if (activeCount < maxPoly)
            {
                for (auto* v : voices)
                {
                    if (! v->isVoiceActive() && v->canPlaySound (sound))
                    {
                        chosen = v;
                        break;
                    }
                }
            }

            if (chosen == nullptr)
                chosen = pickVoiceToSteal (stream, sound);

            if (chosen == nullptr)
                return;

            if (auto* sv = dynamic_cast<SynthVoice*> (chosen))
            {
                if (sv->isVoiceActive())
                    stopVoice (sv, 0.0f, false);
                sv->setOwnerStream (stream);
                sv->setNextArpMeta (vel2, slideSec);
            }
            startVoice (chosen, sound, midiChannel, midiNote, vel1);
        }

        void noteOffStream (int stream, int midiChannel, int midiNote, bool allowTailOff)
        {
            const juce::ScopedLock sl (lock);
            for (auto* v : voices)
            {
                auto* sv = dynamic_cast<SynthVoice*> (v);
                if (sv == nullptr || ! sv->isVoiceActive())
                    continue;
                if (sv->getOwnerStream() == stream
                    && sv->getCurrentlyPlayingNote() == midiNote
                    && (midiChannel == 0 || sv->getCurrentlyPlayingChannel() == midiChannel))
                {
                    stopVoice (sv, 0.0f, allowTailOff);
                }
            }
        }

        void legatoStream (int stream, int midiChannel, int newNote, float vel1, float vel2, float slideSec)
        {
            const juce::ScopedLock sl (lock);
            for (auto* v : voices)
            {
                auto* sv = dynamic_cast<SynthVoice*> (v);
                if (sv != nullptr && sv->isVoiceActive() && sv->getOwnerStream() == stream)
                {
                    sv->triggerLegato (newNote, vel1, vel2, slideSec);
                    return;
                }
            }
            noteOnStream (stream, midiChannel, newNote, vel1, vel2, slideSec);
        }

        void allNotesOffStream (int stream, bool allowTailOff)
        {
            const juce::ScopedLock sl (lock);
            for (auto* v : voices)
            {
                auto* sv = dynamic_cast<SynthVoice*> (v);
                if (sv != nullptr && sv->isVoiceActive() && sv->getOwnerStream() == stream)
                    stopVoice (sv, 0.0f, allowTailOff);
            }
        }

        void releaseUnitIfStream (int layer, int osc, int oldStream)
        {
            const juce::ScopedLock sl (lock);
            for (auto* v : voices)
                if (auto* sv = dynamic_cast<SynthVoice*> (v))
                    sv->releaseUnitIfStream (layer, osc, oldStream);
        }

        void releaseNoiseIfStream (int oldStream)
        {
            const juce::ScopedLock sl (lock);
            for (auto* v : voices)
                if (auto* sv = dynamic_cast<SynthVoice*> (v))
                    sv->releaseNoiseIfStream (oldStream);
        }

        void releaseSamplerIfStream (int oldStream)
        {
            const juce::ScopedLock sl (lock);
            for (auto* v : voices)
                if (auto* sv = dynamic_cast<SynthVoice*> (v))
                    sv->releaseSamplerIfStream (oldStream);
        }

        void renderSubBlock (juce::AudioBuffer<float>& out, int startSample, int numSamples)
        {
            if (numSamples <= 0)
                return;
            const juce::ScopedLock sl (lock);

            // Asigna la propiedad de dibujo a la voz realmente activa y mas reciente
            // para cada oscilador, para el sampler y para los MSEG en modo POLY.
            std::array<std::array<int, diffrakt::kNumOscKinds>, diffrakt::kNumLayers> bestUnitId {};
            std::array<std::array<SynthVoice*, diffrakt::kNumOscKinds>, diffrakt::kNumLayers> bestUnitVoice {};
            int bestNoiseId = 0;
            SynthVoice* bestNoiseVoice = nullptr;
            int bestSmpId = 0;
            SynthVoice* bestSmpVoice = nullptr;
            int bestMsegId = 0;
            SynthVoice* bestMsegVoice = nullptr;

            for (auto* v : voices)
            {
                auto* sv = dynamic_cast<SynthVoice*> (v);
                if (sv == nullptr || ! sv->isVoiceActive())
                    continue;

                sv->clearDisplayOwnership();
                const int id = sv->getNoteId();
                if (id <= 0)
                    continue;

                bool voiceHasActive = false;
                if (sv->isNoiseActiveForDisplay())
                {
                    voiceHasActive = true;
                    if (id >= bestNoiseId)
                    {
                        bestNoiseId = id;
                        bestNoiseVoice = sv;
                    }
                }
                if (sv->isSamplerActiveForDisplay())
                {
                    voiceHasActive = true;
                    if (id >= bestSmpId)
                    {
                        bestSmpId = id;
                        bestSmpVoice = sv;
                    }
                }

                for (int layer = 0; layer < diffrakt::kNumLayers; ++layer)
                {
                    for (int osc = 0; osc < diffrakt::kNumOscKinds; ++osc)
                    {
                        if (sv->isUnitActiveForDisplay (layer, osc))
                        {
                            voiceHasActive = true;
                            if (id >= bestUnitId[(size_t) layer][(size_t) osc])
                            {
                                bestUnitId[(size_t) layer][(size_t) osc] = id;
                                bestUnitVoice[(size_t) layer][(size_t) osc] = sv;
                            }
                        }
                    }
                }

                if (voiceHasActive && id >= bestMsegId)
                {
                    bestMsegId = id;
                    bestMsegVoice = sv;
                }
            }

            if (bestMsegVoice != nullptr)
                bestMsegVoice->setMsegDisplayOwner (true);
            if (bestNoiseVoice != nullptr)
                bestNoiseVoice->setNoiseDisplayOwner (true);
            if (bestSmpVoice != nullptr)
                bestSmpVoice->setSamplerDisplayOwner (true);
            for (int layer = 0; layer < diffrakt::kNumLayers; ++layer)
                for (int osc = 0; osc < diffrakt::kNumOscKinds; ++osc)
                    if (bestUnitVoice[(size_t) layer][(size_t) osc] != nullptr)
                        bestUnitVoice[(size_t) layer][(size_t) osc]->setUnitDisplayOwner (layer, osc, true);

            for (auto* v : voices)
                if (v->isVoiceActive())
                    v->renderNextBlock (out, startSample, numSamples);
        }

        void dispatchPitchWheel (int channel, int value)
        {
            handlePitchWheel (channel, value);
        }

        void dispatchController (int channel, int controller, int value)
        {
            handleController (channel, controller, value);
        }

    private:
        juce::SynthesiserSound* findSoundFor (int midiChannel, int midiNote) const
        {
            for (auto* s : sounds)
                if (s->appliesToNote (midiNote) && s->appliesToChannel (midiChannel))
                    return s;
            return nullptr;
        }

        juce::SynthesiserVoice* pickVoiceToSteal (int stream, juce::SynthesiserSound* sound) const
        {
            juce::SynthesiserVoice* oldestSame = nullptr;
            juce::SynthesiserVoice* oldestAny  = nullptr;

            for (auto* v : voices)
            {
                if (! v->canPlaySound (sound))
                    continue;
                if (oldestAny == nullptr || v->wasStartedBefore (*oldestAny))
                    oldestAny = v;
                if (auto* sv = dynamic_cast<SynthVoice*> (v))
                {
                    if (sv->getOwnerStream() == stream)
                    {
                        if (oldestSame == nullptr || v->wasStartedBefore (*oldestSame))
                            oldestSame = v;
                    }
                }
            }
            return (oldestSame != nullptr) ? oldestSame : oldestAny;
        }

        int maxPoly = 16;
    };

    class ArpSystem
    {
    public:
        ArpSystem()
        {
            for (auto& r : unitRouteAtomics)
                r.store (0, std::memory_order_relaxed);
            prevRoutes.fill (0);
            prevEnabled.fill (true);
        }

        void bindParameters (juce::AudioProcessorValueTreeState& apvts)
        {
            for (int a = 0; a < kNumArps; ++a)
                engines[static_cast<size_t> (a)].bindParameters (apvts);

            for (int layer = 0; layer < diffrakt::kNumLayers; ++layer)
            {
                for (int osc = 0; osc < diffrakt::kNumOscKinds; ++osc)
                {
                    const auto p = diffrakt::unitPrefix (layer, osc);
                    const int idx = layer * diffrakt::kNumOscKinds + osc;
                    for (int a = 0; a < kNumArps; ++a)
                        unitRouteRaws[static_cast<size_t> (idx)][static_cast<size_t> (a)] =
                            apvts.getRawParameterValue (p + "arp" + juce::String (a + 1));
                }
            }

            for (int a = 0; a < kNumArps; ++a)
            {
                unitRouteRaws[static_cast<size_t> (kNoiseRouteIndex)][static_cast<size_t> (a)] =
                    apvts.getRawParameterValue ("noise_arp" + juce::String (a + 1));
                unitRouteRaws[static_cast<size_t> (kSamplerRouteIndex)][static_cast<size_t> (a)] =
                    apvts.getRawParameterValue ("smp_arp" + juce::String (a + 1));
            }
        }

        void prepare (double sampleRate, int) noexcept
        {
            for (auto& e : engines)
                e.prepare (sampleRate);
            noiseMidiScratch.ensureSize (1024);
        }

        ArpEngine& getEngine (int arpIdx) noexcept
        {
            return engines[static_cast<size_t> (juce::jlimit (0, kNumArps - 1, arpIdx))];
        }

        const ArpEngine& getEngine (int arpIdx) const noexcept
        {
            return engines[static_cast<size_t> (juce::jlimit (0, kNumArps - 1, arpIdx))];
        }

        const std::atomic<int>* getUnitRoutePtr (int layer, int osc) const noexcept
        {
            const int idx = layer * diffrakt::kNumOscKinds + osc;
            return &unitRouteAtomics[static_cast<size_t> (idx)];
        }

        const std::atomic<int>* getNoiseRoutePtr() const noexcept
        {
            return &unitRouteAtomics[static_cast<size_t> (kNoiseRouteIndex)];
        }

        const std::atomic<int>* getSamplerRoutePtr() const noexcept
        {
            return &unitRouteAtomics[static_cast<size_t> (kSamplerRouteIndex)];
        }

        ArpModOutputs getModOutputs (int arpIdx) const noexcept
        {
            return engines[static_cast<size_t> (juce::jlimit (0, kNumArps - 1, arpIdx))].getModOutputs();
        }

        float getModSourceValue (ArpModSource src) const noexcept
        {
            const int idx = static_cast<int> (src);
            const int arp = idx / 2;
            const auto m = getModOutputs (arp);
            return ((idx & 1) == 0) ? m.velo1 : m.velo2;
        }

        void reclaimRetiredClips()
        {
            for (auto& e : engines)
                e.reclaimMidiClips();
        }

        void resetPatterns()
        {
            for (auto& e : engines)
            {
                e.clearAllBanks();
                e.clearMidiClip();
            }
        }

        void saveState (juce::ValueTree& state) const
        {
            for (int a = 0; a < kNumArps; ++a)
            {
                const auto& eng = engines[static_cast<size_t> (a)];
                state.setProperty ("arpBank" + juce::String (a + 1), eng.getEditableBank().serialise(), nullptr);
                state.setProperty ("seqBank" + juce::String (a + 1), eng.getEditableSeqBank().serialise(), nullptr);
                if (auto clip = eng.getMidiClipSlot().getMessageOwner())
                    state.setProperty ("arpClip" + juce::String (a + 1), clip->serialise(), nullptr);
                else
                    state.removeProperty ("arpClip" + juce::String (a + 1), nullptr);
            }
        }

        void loadState (const juce::ValueTree& state)
        {
            for (int a = 0; a < kNumArps; ++a)
            {
                auto& eng = engines[static_cast<size_t> (a)];
                const auto bankStr = state.getProperty ("arpBank" + juce::String (a + 1)).toString();
                if (bankStr.isNotEmpty() && eng.getEditableBank().deserialise (bankStr))
                    eng.commitBank();

                const auto seqStr = state.getProperty ("seqBank" + juce::String (a + 1)).toString();
                if (seqStr.isNotEmpty() && eng.getEditableSeqBank().deserialise (seqStr))
                    eng.commitSeqBank();

                const auto clipStr = state.getProperty ("arpClip" + juce::String (a + 1)).toString();
                if (clipStr.isNotEmpty())
                    eng.getMidiClipSlot().publish (MidiClipData::deserialise (clipStr));
                else
                    eng.clearMidiClip();
            }
        }

        void processBlock (DiffraktSynth& synth,
                           juce::AudioBuffer<float>& outBuffer,
                           const juce::MidiBuffer& midiIn,
                           const ArpTransportInfo& transport,
                           int maxPoly,
                           juce::MidiBuffer& outNoiseMidi,
                           const juce::MidiBuffer* arpMidiOverride = nullptr)
        {
            const int numSamples = outBuffer.getNumSamples();
            synth.setMaxPolyphony (maxPoly);

            std::array<bool, kNumArps> enabledNow {};
            for (int a = 0; a < kNumArps; ++a)
            {
                enabledNow[static_cast<size_t> (a)] = engines[static_cast<size_t> (a)].isEnabled();
                if (prevEnabled[static_cast<size_t> (a)] && ! enabledNow[static_cast<size_t> (a)])
                    synth.allNotesOffStream (a + 1, true);
                prevEnabled[static_cast<size_t> (a)] = enabledNow[static_cast<size_t> (a)];
            }

            std::array<bool, kNumArps + 1> streamUsed {};
            for (int u = 0; u < kNumRoutingUnits; ++u)
            {
                int route = 0;
                for (int a = 0; a < kNumArps; ++a)
                {
                    const auto* raw = unitRouteRaws[static_cast<size_t> (u)][static_cast<size_t> (a)];
                    if (raw != nullptr && raw->load (std::memory_order_relaxed) > 0.5f)
                    {
                        // Si el ARP asignado esta en OFF, la unidad vuelve al teclado directo (stream 0)
                        if (enabledNow[static_cast<size_t> (a)])
                        {
                            route = a + 1;
                            break;
                        }
                    }
                }
                const int prev = prevRoutes[static_cast<size_t> (u)];
                unitRouteAtomics[static_cast<size_t> (u)].store (route, std::memory_order_relaxed);
                if (route >= 0 && route <= kNumArps)
                    streamUsed[static_cast<size_t> (route)] = true;
                if (route != prev)
                {
                    if (u < kNoiseRouteIndex)
                    {
                        const int layer = u / diffrakt::kNumOscKinds;
                        const int osc   = u % diffrakt::kNumOscKinds;
                        synth.releaseUnitIfStream (layer, osc, prev);
                    }
                    else if (u == kNoiseRouteIndex)
                    {
                        synth.releaseNoiseIfStream (prev);
                    }
                    else if (u == kSamplerRouteIndex)
                    {
                        synth.releaseSamplerIfStream (prev);
                    }
                    prevRoutes[static_cast<size_t> (u)] = route;
                }
            }

            std::array<ArpEvent, kMaxArpEvents> rawEvents {};
            int rawCount = 0;

            for (const auto metadata : midiIn)
            {
                const auto msg = metadata.getMessage();
                const int pos = std::clamp (metadata.samplePosition, 0, std::max (0, numSamples - 1));

                if (msg.isNoteOn() && msg.getVelocity() > 0 && rawCount < kMaxArpEvents)
                {
                    ArpEvent ev;
                    ev.type         = ArpEventType::NoteOn;
                    ev.sampleOffset = pos;
                    ev.noteNumber   = static_cast<std::uint8_t> (msg.getNoteNumber());
                    ev.channel      = static_cast<std::uint8_t> (msg.getChannel());
                    ev.velocity1    = msg.getFloatVelocity();
                    ev.arpIndex     = 0;
                    rawEvents[static_cast<size_t> (rawCount++)] = ev;
                }
                else if ((msg.isNoteOff() || (msg.isNoteOn() && msg.getVelocity() == 0)) && rawCount < kMaxArpEvents)
                {
                    ArpEvent ev;
                    ev.type         = ArpEventType::NoteOff;
                    ev.sampleOffset = pos;
                    ev.noteNumber   = static_cast<std::uint8_t> (msg.getNoteNumber());
                    ev.channel      = static_cast<std::uint8_t> (msg.getChannel());
                    ev.arpIndex     = 0;
                    rawEvents[static_cast<size_t> (rawCount++)] = ev;
                }
                else if ((msg.isAllNotesOff() || msg.isAllSoundOff()) && rawCount < kMaxArpEvents)
                {
                    ArpEvent ev;
                    ev.type         = ArpEventType::AllNotesOff;
                    ev.sampleOffset = pos;
                    ev.arpIndex     = 0;
                    rawEvents[static_cast<size_t> (rawCount++)] = ev;
                }
                else if (msg.isPitchWheel())
                {
                    synth.dispatchPitchWheel (msg.getChannel(), msg.getPitchWheelValue());
                }
                else if (msg.isController())
                {
                    synth.dispatchController (msg.getChannel(), msg.getControllerNumber(), msg.getControllerValue());
                }
            }

            // Cuando el host/procesador suministra arpMidiOverride, los motores ARP/SEQ reciben
            // todas las pulsaciones y liberaciones fisicas sin que Mono/Legato las colapse.
            std::array<ArpEvent, kMaxArpEvents> overrideEvents {};
            int overrideCount = 0;
            const std::array<ArpEvent, kMaxArpEvents>* arpEventsPtr = &rawEvents;
            int arpEventsCount = rawCount;

            if (arpMidiOverride != nullptr)
            {
                for (const auto metadata : *arpMidiOverride)
                {
                    const auto msg = metadata.getMessage();
                    const int pos = std::clamp (metadata.samplePosition, 0, std::max (0, numSamples - 1));

                    if (msg.isNoteOn() && msg.getVelocity() > 0 && overrideCount < kMaxArpEvents)
                    {
                        ArpEvent ev;
                        ev.type         = ArpEventType::NoteOn;
                        ev.sampleOffset = pos;
                        ev.noteNumber   = static_cast<std::uint8_t> (msg.getNoteNumber());
                        ev.channel      = static_cast<std::uint8_t> (msg.getChannel());
                        ev.velocity1    = msg.getFloatVelocity();
                        ev.arpIndex     = 0;
                        overrideEvents[static_cast<size_t> (overrideCount++)] = ev;
                    }
                    else if ((msg.isNoteOff() || (msg.isNoteOn() && msg.getVelocity() == 0)) && overrideCount < kMaxArpEvents)
                    {
                        ArpEvent ev;
                        ev.type         = ArpEventType::NoteOff;
                        ev.sampleOffset = pos;
                        ev.noteNumber   = static_cast<std::uint8_t> (msg.getNoteNumber());
                        ev.channel      = static_cast<std::uint8_t> (msg.getChannel());
                        ev.arpIndex     = 0;
                        overrideEvents[static_cast<size_t> (overrideCount++)] = ev;
                    }
                    else if ((msg.isAllNotesOff() || msg.isAllSoundOff()) && overrideCount < kMaxArpEvents)
                    {
                        ArpEvent ev;
                        ev.type         = ArpEventType::AllNotesOff;
                        ev.sampleOffset = pos;
                        ev.arpIndex     = 0;
                        overrideEvents[static_cast<size_t> (overrideCount++)] = ev;
                    }
                }
                arpEventsPtr = &overrideEvents;
                arpEventsCount = overrideCount;
            }

            std::array<std::array<ArpEvent, kMaxArpEvents>, kNumArps> arpOut {};
            std::array<int, kNumArps> arpOutCounts {};
            for (int a = 0; a < kNumArps; ++a)
                arpOutCounts[static_cast<size_t> (a)] = engines[static_cast<size_t> (a)].processBlock (
                    *arpEventsPtr, arpEventsCount, numSamples, transport, arpOut[static_cast<size_t> (a)]);

            std::array<ArpEvent, 256> schedule {};
            int schedCount = 0;

            for (int i = 0; i < rawCount && schedCount < 256; ++i)
                schedule[static_cast<size_t> (schedCount++)] = rawEvents[static_cast<size_t> (i)];

            for (int a = 0; a < kNumArps; ++a)
            {
                const int cnt = arpOutCounts[static_cast<size_t> (a)];
                for (int i = 0; i < cnt && schedCount < 256; ++i)
                    schedule[static_cast<size_t> (schedCount++)] = arpOut[static_cast<size_t> (a)][static_cast<size_t> (i)];
            }

            std::stable_sort (schedule.begin(), schedule.begin() + schedCount,
                              [] (const ArpEvent& a, const ArpEvent& b) { return a.sampleOffset < b.sampleOffset; });

            outNoiseMidi.clear();

            int cursor = 0;
            for (int i = 0; i < schedCount; ++i)
            {
                const auto& ev = schedule[static_cast<size_t> (i)];
                if (ev.sampleOffset > cursor)
                {
                    synth.renderSubBlock (outBuffer, cursor, ev.sampleOffset - cursor);
                    cursor = ev.sampleOffset;
                }

                const int stream = static_cast<int> (ev.arpIndex);
                const bool activeStream = (stream >= 0 && stream <= kNumArps)
                                            && streamUsed[static_cast<size_t> (stream)];
                switch (ev.type)
                {
                    case ArpEventType::NoteOn:
                        if (activeStream)
                            synth.noteOnStream (stream, ev.channel, ev.noteNumber, ev.velocity1, ev.velocity2, ev.slideTimeSec);
                        break;
                    case ArpEventType::NoteOff:
                        synth.noteOffStream (stream, ev.channel, ev.noteNumber, true);
                        break;
                    case ArpEventType::Legato:
                        if (activeStream)
                            synth.legatoStream (stream, ev.channel, ev.noteNumber, ev.velocity1, ev.velocity2, ev.slideTimeSec);
                        break;
                    case ArpEventType::AllNotesOff:
                        synth.allNotesOffStream (stream, false);
                        break;
                }
            }

            if (cursor < numSamples)
                synth.renderSubBlock (outBuffer, cursor, numSamples - cursor);
        }

    private:
        std::array<ArpEngine, kNumArps> engines { ArpEngine (0), ArpEngine (1), ArpEngine (2), ArpEngine (3) };
        std::array<std::array<std::atomic<float>*, kNumArps>, kNumRoutingUnits> unitRouteRaws {};
        std::array<std::atomic<int>, kNumRoutingUnits> unitRouteAtomics {};
        std::array<int, kNumRoutingUnits> prevRoutes {};
        std::array<bool, kNumArps> prevEnabled {};
        juce::MidiBuffer noiseMidiScratch;
    };
}
