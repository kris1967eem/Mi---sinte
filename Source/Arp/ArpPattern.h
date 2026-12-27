#pragma once
#include <juce_core/juce_core.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include "ArpTypes.h"

namespace arp_core
{
    struct ArpNoteSlot
    {
        std::int8_t  note     = -1;  // -1 = vacio; 0..127 MIDI en SEQ; en ARP solo marca actividad/offset
        std::uint8_t velocity = 100; // 1..127
    };

    struct ArpStep
    {
        std::array<ArpNoteSlot, kMaxNotesPerStep> notes {};
        std::uint8_t noteCount   = 0;
        float        velo1       = 0.85f; // 0..1
        float        velo2       = 0.50f; // 0..1
        bool         active      = false;
        bool         tie         = false;
        bool         slide       = false;
        float        probability = 1.0f;  // 0..1

        void clearNotes() noexcept
        {
            noteCount = 0;
            for (auto& n : notes)
                n = ArpNoteSlot{};
        }

        bool addNote (int midiNote, int vel = 100) noexcept
        {
            const std::int8_t clamped = static_cast<std::int8_t> (std::clamp (midiNote, 0, 127));
            for (std::uint8_t i = 0; i < noteCount; ++i)
            {
                if (notes[i].note == clamped)
                {
                    notes[i].velocity = static_cast<std::uint8_t> (std::clamp (vel, 1, 127));
                    active = true;
                    return true;
                }
            }
            if (noteCount >= kMaxNotesPerStep)
                return false;

            notes[noteCount].note     = clamped;
            notes[noteCount].velocity = static_cast<std::uint8_t> (std::clamp (vel, 1, 127));
            ++noteCount;
            active = true;
            return true;
        }

        void removeNote (int midiNote) noexcept
        {
            for (std::uint8_t i = 0; i < noteCount; ++i)
            {
                if (notes[i].note == midiNote)
                {
                    for (std::uint8_t j = i; j + 1 < noteCount; ++j)
                        notes[j] = notes[j + 1];
                    notes[noteCount - 1] = ArpNoteSlot{};
                    --noteCount;
                    return;
                }
            }
        }
    };

    struct ArpPattern
    {
        std::array<ArpStep, kMaxSteps> steps {};

        void initDefault() noexcept
        {
            for (int i = 0; i < kMaxSteps; ++i)
            {
                auto& s = steps[static_cast<size_t> (i)];
                s = ArpStep{};
                s.active = (i < 16);
                s.velo1  = (i % 4 == 0) ? 0.95f : ((i % 2 == 0) ? 0.80f : 0.65f);
                s.velo2  = 0.25f + 0.50f * static_cast<float> (i % 8) / 7.0f;
            }
            // Notas por defecto para que el modo SEQ suene inmediatamente al cambiar
            static constexpr int kSeedNotes[8] = { 48, 51, 55, 58, 60, 58, 55, 51 };
            for (int i = 0; i < 16; ++i)
            {
                auto& s = steps[static_cast<size_t> (i)];
                s.addNote (kSeedNotes[i % 8], 100);
            }
        }

        void clearAll() noexcept
        {
            for (auto& s : steps)
                s = ArpStep{};
        }

        void rotate (int lengthSteps, int delta) noexcept
        {
            const int len = std::clamp (lengthSteps, 1, kMaxSteps);
            if (len <= 1 || delta == 0)
                return;
            int shift = delta % len;
            if (shift < 0)
                shift += len;

            std::array<ArpStep, kMaxSteps> copy = steps;
            for (int i = 0; i < len; ++i)
                steps[static_cast<size_t> ((i + shift) % len)] = copy[static_cast<size_t> (i)];
        }

        void applyEuclidean (int lengthSteps, int pulses, int rotation = 0) noexcept
        {
            const int len = std::clamp (lengthSteps, 1, kMaxSteps);
            const int k   = std::clamp (pulses, 0, len);
            for (int i = 0; i < len; ++i)
            {
                const int idx = ((i - rotation) % len + len) % len;
                const bool hit = (k > 0) && (((idx * k) % len) < k);
                steps[static_cast<size_t> (i)].active = hit;
                if (hit && steps[static_cast<size_t> (i)].noteCount == 0)
                    steps[static_cast<size_t> (i)].addNote (60, 100);
            }
        }

        std::unique_ptr<juce::XmlElement> toXml (const juce::String& tagName = "ArpPattern") const
        {
            auto xml = std::make_unique<juce::XmlElement> (tagName);
            for (int i = 0; i < kMaxSteps; ++i)
            {
                const auto& s = steps[static_cast<size_t> (i)];
                auto* se = xml->createNewChildElement ("S");
                se->setAttribute ("i", i);
                se->setAttribute ("a", s.active ? 1 : 0);
                se->setAttribute ("t", s.tie ? 1 : 0);
                se->setAttribute ("sl", s.slide ? 1 : 0);
                se->setAttribute ("v1", static_cast<double> (s.velo1));
                se->setAttribute ("v2", static_cast<double> (s.velo2));
                se->setAttribute ("pr", static_cast<double> (s.probability));

                if (s.noteCount > 0)
                {
                    juce::String notesStr;
                    for (std::uint8_t k = 0; k < s.noteCount; ++k)
                    {
                        if (k > 0) notesStr << ",";
                        notesStr << static_cast<int> (s.notes[k].note) << ":" << static_cast<int> (s.notes[k].velocity);
                    }
                    se->setAttribute ("n", notesStr);
                }
            }
            return xml;
        }

        void fromXml (const juce::XmlElement& xml)
        {
            clearAll();
            for (auto* se : xml.getChildIterator())
            {
                if (! se->hasTagName ("S"))
                    continue;
                const int i = se->getIntAttribute ("i", -1);
                if (i < 0 || i >= kMaxSteps)
                    continue;

                auto& s = steps[static_cast<size_t> (i)];
                s.active      = se->getIntAttribute ("a", 0) != 0;
                s.tie         = se->getIntAttribute ("t", 0) != 0;
                s.slide       = se->getIntAttribute ("sl", 0) != 0;
                s.velo1       = std::clamp (static_cast<float> (se->getDoubleAttribute ("v1", 0.85)), 0.0f, 1.0f);
                s.velo2       = std::clamp (static_cast<float> (se->getDoubleAttribute ("v2", 0.50)), 0.0f, 1.0f);
                s.probability = std::clamp (static_cast<float> (se->getDoubleAttribute ("pr", 1.00)), 0.0f, 1.0f);

                const auto nStr = se->getStringAttribute ("n");
                if (nStr.isNotEmpty())
                {
                    juce::StringArray pairs;
                    pairs.addTokens (nStr, ",", "");
                    for (const auto& pair : pairs)
                    {
                        const int colon = pair.indexOfChar (':');
                        if (colon > 0)
                            s.addNote (pair.substring (0, colon).getIntValue(),
                                       pair.substring (colon + 1).getIntValue());
                    }
                }
            }
        }
    };

    struct ArpPatternBank
    {
        std::array<ArpPattern, kNumPatternSlots> slots {};

        void initDefaults() noexcept
        {
            for (auto& slot : slots)
                slot.initDefault();
        }

        juce::String serialise() const
        {
            juce::XmlElement root ("ArpBank");
            root.setAttribute ("v", 1);
            for (int i = 0; i < kNumPatternSlots; ++i)
            {
                auto p = slots[static_cast<size_t> (i)].toXml ("P");
                p->setAttribute ("slot", i);
                root.addChildElement (p.release());
            }
            return root.toString (juce::XmlElement::TextFormat().singleLine());
        }

        bool deserialise (const juce::String& text)
        {
            if (text.isEmpty())
                return false;
            auto xml = juce::parseXML (text);
            if (xml == nullptr || ! xml->hasTagName ("ArpBank"))
                return false;

            for (auto* child : xml->getChildIterator())
            {
                if (! child->hasTagName ("P"))
                    continue;
                const int s = child->getIntAttribute ("slot", -1);
                if (s >= 0 && s < kNumPatternSlots)
                    slots[static_cast<size_t> (s)].fromXml (*child);
            }
            return true;
        }
    };

    // Triple buffer wait-free (1 escritor UI, 1 lector Audio): cero locks y cero alloc en processBlock
    class ArpBankTripleBuffer
    {
    public:
        ArpBankTripleBuffer()
        {
            for (auto& b : buffers)
                b.initDefaults();
        }

        void publish (const ArpPatternBank& src) noexcept
        {
            buffers[static_cast<size_t> (writeIdx)] = src;
            const int prev = sharedIdx.exchange (writeIdx | kDirtyBit, std::memory_order_acq_rel);
            writeIdx = prev & kIndexMask;
        }

        const ArpPatternBank& acquireLatest() noexcept
        {
            if ((sharedIdx.load (std::memory_order_acquire) & kDirtyBit) != 0)
            {
                const int prev = sharedIdx.exchange (readIdx, std::memory_order_acq_rel);
                readIdx = prev & kIndexMask;
            }
            return buffers[static_cast<size_t> (readIdx)];
        }

    private:
        static constexpr int kDirtyBit  = 0x10;
        static constexpr int kIndexMask = 0x03;

        std::array<ArpPatternBank, 3> buffers {};
        int writeIdx = 0;
        int readIdx  = 1;
        std::atomic<int> sharedIdx { 2 };
    };
}