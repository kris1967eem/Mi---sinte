#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <memory>
#include <vector>
#include "ArpTypes.h"

namespace arp_core
{
    struct MidiClipNote
    {
        double       startPpq = 0.0;
        double       endPpq   = 0.25;
        std::uint8_t note     = 60;
        float        velocity = 0.85f;
    };

    struct MidiClipData
    {
        std::array<MidiClipNote, kMaxClipNotes> notes {};
        int          noteCount     = 0;
        double       loopLengthPpq = 4.0;
        juce::String name;

        static std::shared_ptr<const MidiClipData> loadFromFile (const juce::File& file)
        {
            juce::FileInputStream stream (file);
            if (! stream.openedOk())
                return nullptr;

            juce::MidiFile midiFile;
            if (! midiFile.readFrom (stream))
                return nullptr;

            const short timeFormat = midiFile.getTimeFormat();
            const bool isPpq = (timeFormat > 0);
            if (! isPpq)
                midiFile.convertTimestampTicksToSeconds();

            auto toPpq = [isPpq, timeFormat] (double rawTs) -> double
            {
                return isPpq ? (rawTs / static_cast<double> (timeFormat)) : (rawTs * 2.0);
            };

            struct PendingNote { double startPpq; float vel; bool active; };
            std::array<std::array<PendingNote, 128>, 16> pending {};

            auto clip = std::make_shared<MidiClipData>();
            clip->name = file.getFileNameWithoutExtension();

            double maxEnd = 0.0;
            for (int t = 0; t < midiFile.getNumTracks(); ++t)
            {
                const auto* track = midiFile.getTrack (t);
                if (track == nullptr)
                    continue;

                for (int e = 0; e < track->getNumEvents(); ++e)
                {
                    const auto* holder = track->getEventPointer (e);
                    if (holder == nullptr)
                        continue;

                    const auto& msg = holder->message;
                    const double ppq = std::max (0.0, toPpq (msg.getTimeStamp()));
                    const int ch = std::clamp (msg.getChannel() - 1, 0, 15);
                    const int nn = std::clamp (msg.getNoteNumber(), 0, 127);

                    if (msg.isNoteOn() && msg.getVelocity() > 0)
                    {
                        pending[static_cast<size_t> (ch)][static_cast<size_t> (nn)] = {
                            ppq, msg.getFloatVelocity(), true
                        };
                    }
                    else if (msg.isNoteOff() || (msg.isNoteOn() && msg.getVelocity() == 0))
                    {
                        auto& p = pending[static_cast<size_t> (ch)][static_cast<size_t> (nn)];
                        if (p.active && clip->noteCount < kMaxClipNotes)
                        {
                            const double endPpq = std::max (p.startPpq + 0.03125, ppq);
                            clip->notes[static_cast<size_t> (clip->noteCount++)] = {
                                p.startPpq, endPpq, static_cast<std::uint8_t> (nn), p.vel
                            };
                            maxEnd = std::max (maxEnd, endPpq);
                            p.active = false;
                        }
                    }
                }
            }

            if (clip->noteCount == 0)
                return nullptr;

            std::sort (clip->notes.begin(),
                       clip->notes.begin() + clip->noteCount,
                       [] (const MidiClipNote& a, const MidiClipNote& b)
                       {
                           return (a.startPpq < b.startPpq)
                               || (a.startPpq == b.startPpq && a.note < b.note);
                       });

            clip->loopLengthPpq = std::max (1.0, std::ceil (maxEnd));
            return clip;
        }

        juce::String serialise() const
        {
            juce::XmlElement root ("ArpMidiClip");
            root.setAttribute ("name", name);
            root.setAttribute ("len", loopLengthPpq);
            for (int i = 0; i < noteCount; ++i)
            {
                const auto& n = notes[static_cast<size_t> (i)];
                auto* e = root.createNewChildElement ("N");
                e->setAttribute ("s", n.startPpq);
                e->setAttribute ("e", n.endPpq);
                e->setAttribute ("n", static_cast<int> (n.note));
                e->setAttribute ("v", static_cast<double> (n.velocity));
            }
            return root.toString (juce::XmlElement::TextFormat().singleLine());
        }

        static std::shared_ptr<const MidiClipData> deserialise (const juce::String& text)
        {
            if (text.isEmpty())
                return nullptr;
            auto xml = juce::parseXML (text);
            if (xml == nullptr || ! xml->hasTagName ("ArpMidiClip"))
                return nullptr;

            auto clip = std::make_shared<MidiClipData>();
            clip->name = xml->getStringAttribute ("name");
            clip->loopLengthPpq = std::max (0.25, xml->getDoubleAttribute ("len", 4.0));
            for (auto* e : xml->getChildIterator())
            {
                if (! e->hasTagName ("N") || clip->noteCount >= kMaxClipNotes)
                    continue;
                clip->notes[static_cast<size_t> (clip->noteCount++)] = {
                    e->getDoubleAttribute ("s", 0.0),
                    std::max (e->getDoubleAttribute ("s", 0.0) + 0.015625, e->getDoubleAttribute ("e", 0.25)),
                    static_cast<std::uint8_t> (std::clamp (e->getIntAttribute ("n", 60), 0, 127)),
                    std::clamp (static_cast<float> (e->getDoubleAttribute ("v", 0.85)), 0.0f, 1.0f)
                };
            }
            return (clip->noteCount > 0) ? clip : nullptr;
        }
    };

    // Intercambio lock-free Message Thread -> Audio Thread con liberacion diferida
    class MidiClipSlot
    {
    public:
        void publish (std::shared_ptr<const MidiClipData> next)
        {
            const MidiClipData* newRaw = next.get();
            activePtr.exchange (newRaw, std::memory_order_acq_rel);
            if (currentOwner != nullptr)
                retired.push_back ({ std::move (currentOwner), 12 });
            currentOwner = std::move (next);
        }

        void clear()
        {
            publish (nullptr);
        }

        // Llamar desde el hilo de mensajes (timer) para liberar clips antiguos sin riesgo
        void reclaimRetired()
        {
            for (auto it = retired.begin(); it != retired.end();)
            {
                if (--(it->ticksLeft) <= 0)
                    it = retired.erase (it);
                else
                    ++it;
            }
        }

        const MidiClipData* getAudioPtr() const noexcept
        {
            return activePtr.load (std::memory_order_acquire);
        }

        std::shared_ptr<const MidiClipData> getMessageOwner() const
        {
            return currentOwner;
        }

        juce::String getClipName() const
        {
            return (currentOwner != nullptr) ? currentOwner->name : juce::String();
        }

    private:
        struct RetiredClip
        {
            std::shared_ptr<const MidiClipData> ptr;
            int ticksLeft = 12;
        };

        std::atomic<const MidiClipData*> activePtr { nullptr };
        std::shared_ptr<const MidiClipData> currentOwner;
        std::vector<RetiredClip> retired;
    };
}