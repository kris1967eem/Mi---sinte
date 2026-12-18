#pragma once
// ============================================================================
//  KloudsCore.h  -  Motor de Porciones Granulares Estereo (64 granos + 4 nodos)
// ============================================================================
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_dsp/juce_dsp.h>
#include <juce_graphics/juce_graphics.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <vector>
#include "NoiseSamplerEngine.h"

namespace klouds
{
    inline constexpr int kMaxSlices        = 24;
    inline constexpr int kMaxTimelineNodes = 24;
    inline constexpr int kMaxPoolGrains    = 64;
    inline constexpr int kWindowSize       = 1024;
    inline constexpr int kPanSteps         = 256;
    inline constexpr int kExpTableSize     = 512;
    inline constexpr float kC4Hz           = 261.625565f;
    inline constexpr double kTwoPiD        = 6.2831853071795864769;

    inline juce::File getDefaultGrainsFolder()
    {
        auto dir = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                       .getChildFile ("DIFFRAKT")
                       .getChildFile ("Grains");
        if (! dir.exists())
            dir.createDirectory();
        return dir;
    }

    struct SliceRegion
    {
        int id = 0;
        juce::String name;
        juce::Colour colour { 0xff38bdf8 };
        float start01 = 0.0f;
        float end01   = 0.1f;
        float brightness = 0.5f;
        float energy     = 0.5f;
        float rmsGain    = 1.0f;
    };

    struct KloudNode
    {
        int sliceIndex      = 0;
        float timelinePos   = 0.0f;
        float regionStart01 = 0.0f;
        float regionEnd01   = 0.14f;
        float level         = 1.0f;
        float pitchSemis    = 0.0f;
        float sizeMs        = 180.0f;
        float densityHz     = 24.0f;
        float spray         = 0.25f;
        float spread        = 0.50f;
        float detail        = 0.50f;
        float noise         = 0.0f;
        float pan           = 0.0f;
        float decayMs       = 180.0f;
        float envAttackMs   = 25.0f;
        float envDecayMs    = 180.0f;
        float envSustain    = 0.90f;
        float envReleaseMs  = 220.0f;
        juce::Colour colour { 0xff38bdf8 };
        juce::String name;

        std::shared_ptr<const SamplerData> customSample;
        float customStart01 = 0.0f;
        float customEnd01   = 1.0f;
        juce::String customGrainPath;
    };
    struct BakedKloudNode
    {
        float timelinePos   = 0.0f;
        float regionStart01 = 0.0f;
        float regionEnd01   = 0.14f;
        float start01       = 0.0f;
        float end01         = 0.1f;
        float level         = 1.0f;
        float rmsCompGain   = 1.0f;
        float pitchRatio    = 1.0f;
        float sizeMs        = 180.0f;
        float densityHz     = 24.0f;
        float spray         = 0.25f;
        float spread        = 0.50f;
        float detail        = 0.50f;
        float noise         = 0.0f;
        float decayMs       = 180.0f;
        float envAttackMs   = 25.0f;
        float envDecayMs    = 180.0f;
        float envSustain    = 0.90f;
        float envReleaseMs  = 220.0f;
        float panL          = 1.0f;
        float panR          = 1.0f;
        std::shared_ptr<const SamplerData> sampleOverride;
    };

    struct KloudsSnapshot
    {
        uint64_t generation = 0;
        float masterGain = 3.0f;
        std::shared_ptr<const SamplerData> sampleData;
        std::vector<SliceRegion> slices;
        std::vector<BakedKloudNode> nodes;
    };

    struct KloudsDisplayState
    {
        std::atomic<float> playhead01 { -1.0f };
        std::atomic<int>   activeVoices { 0 };
        std::atomic<int>   previewSlice { -1 };
    };

    struct KloudsTables
    {
        float winHann[kWindowSize + 1] {};
        float panL[kPanSteps] {};
        float panR[kPanSteps] {};
        float cutoffTable[kExpTableSize] {};

        KloudsTables()
        {
            const double pi = std::acos (-1.0);
            for (int i = 0; i <= kWindowSize; ++i)
            {
                const double x = (double) i / (double) kWindowSize;
                winHann[i] = (float) (0.5 * (1.0 - std::cos (2.0 * pi * x)));
            }
            winHann[0] = 0.0f;
            winHann[kWindowSize] = 0.0f;

            for (int i = 0; i < kPanSteps; ++i)
            {
                const double pan = (double) i / (double) (kPanSteps - 1);
                const double ang = pan * pi * 0.5;
                panL[i] = (float) (std::cos (ang) * 1.41421356);
                panR[i] = (float) (std::sin (ang) * 1.41421356);
            }

            for (int i = 0; i < kExpTableSize; ++i)
            {
                const double t = (double) i / (double) (kExpTableSize - 1);
                cutoffTable[i] = (float) (140.0 * std::pow (19000.0 / 140.0, t));
            }
        }

        float lookupCutoff (float norm01) const noexcept
        {
            const float p = std::clamp (norm01, 0.0f, 1.0f) * (float) (kExpTableSize - 1);
            const int idx = std::clamp ((int) p, 0, kExpTableSize - 2);
            return cutoffTable[idx] + (cutoffTable[idx + 1] - cutoffTable[idx]) * (p - (float) idx);
        }

        static const KloudsTables& get()
        {
            static const KloudsTables t;
            return t;
        }
    };

    inline float computeSliceRmsGain (const SamplerData& data, float start01, float end01)
    {
        const int total = std::max (1, data.numSamples);
        const bool hasStereo = (data.numChannels > 1 && (int) data.ch1.size() >= total);
        const int i0 = juce::jlimit (0, total - 1, (int) (start01 * (float) total));
        const int i1 = juce::jlimit (i0 + 1, total, (int) (end01 * (float) total));

        double sumSq = 0.0;
        int cnt = 0;
        for (int idx = i0; idx < i1; idx += 2)
        {
            float v = data.ch0[(size_t) idx];
            if (hasStereo)
                v = 0.5f * (v + data.ch1[(size_t) idx]);
            sumSq += (double) v * (double) v;
            ++cnt;
        }

        const float rms = (float) std::sqrt (sumSq / (double) std::max (1, cnt));
        if (rms < 1.0e-4f)
            return 1.0f;

        const float ratio = 0.16f / rms;
        return std::clamp (std::pow (ratio, 0.55f), 0.55f, 2.4f);
    }

    inline std::vector<SliceRegion> sliceSampleData (const SamplerData& data, int numSlices, float hueOffset = 0.0f)
    {
        const int count = juce::jlimit (2, kMaxSlices, numSlices);
        std::vector<SliceRegion> slices;
        slices.reserve ((size_t) count);

        const int total = std::max (1, data.numSamples);
        const bool hasStereo = (data.numChannels > 1 && (int) data.ch1.size() >= total);

        for (int i = 0; i < count; ++i)
        {
            SliceRegion s;
            s.id      = i;
            s.start01 = (float) i / (float) count;
            s.end01   = (float) (i + 1) / (float) count;
            s.name    = "Slice " + juce::String (i + 1);
            const int i0 = juce::jlimit (0, total - 1, (int) (s.start01 * (float) total));
            const int i1 = juce::jlimit (i0 + 1, total, (int) (s.end01 * (float) total));

            double sumSq = 0.0, diffSq = 0.0;
            float prev = 0.0f;
            int cnt = 0;

            for (int idx = i0; idx < i1; idx += 2)
            {
                float v = data.ch0[(size_t) idx];
                if (hasStereo)
                    v = 0.5f * (v + data.ch1[(size_t) idx]);
                sumSq += (double) v * (double) v;
                const double d = (double) (v - prev);
                diffSq += d * d;
                prev = v;
                ++cnt;
            }

            const float rms = (float) std::sqrt (sumSq / (double) std::max (1, cnt));
            const float zcrProxy = (sumSq > 1.0e-9) ? std::clamp ((float) std::sqrt (diffSq / sumSq) * 0.65f, 0.0f, 1.0f) : 0.3f;

            s.energy     = std::clamp (rms * 2.5f, 0.2f, 1.0f);
            s.brightness = zcrProxy;
            s.rmsGain    = computeSliceRmsGain (data, s.start01, s.end01);

            const float hue = std::fmod (0.52f + hueOffset + (float) i / (float) count * 0.44f + s.brightness * 0.12f, 1.0f);
            s.colour = juce::Colour::fromHSV (hue < 0.0f ? hue + 1.0f : hue, 0.82f, std::clamp (0.76f + s.energy * 0.24f, 0.72f, 1.0f), 1.0f);
            slices.push_back (std::move (s));
        }

        return slices;
    }

    class KloudsStore
    {
    public:
        std::function<void (std::shared_ptr<const KloudsSnapshot>)> onSnapshotReady;

        KloudsStore() { resetToDefault(); }

        void resetToDefault()
        {
            sampleData = granular::makeDefaultSample();
            sampleName = "Default Pluck Chord";
            samplePath.clear();
            desiredSliceCount = 12;
            masterGain = 3.0f;
            paletteHueOffset = 0.0f;
            reslice (12);
        }

        void clearAll()
        {
            ++dataGeneration;
            sampleData.reset();
            sampleName.clear();
            samplePath.clear();
            slices.clear();
            nodes.clear();
            selectedNode = -1;
            display.previewSlice.store (-1, std::memory_order_relaxed);
            rebake();
        }

        float getPaletteHueOffset() const { return paletteHueOffset; }

        void setMasterGain (float newGain)
        {
            const float clamped = juce::jlimit (0.0f, 8.0f, newGain);
            if (std::abs (clamped - masterGain) > 1.0e-5f)
            {
                masterGain = clamped;
                rebake();
            }
        }

        float getMasterGain() const { return masterGain; }

        bool loadFromSamplerData (std::shared_ptr<const SamplerData> data, const juce::String& fullPath)
        {
            if (data == nullptr || data->numSamples < 32 || data->ch0.empty())
                return false;

            ++dataGeneration;
            sampleData = std::move (data);
            sampleName = sampleData->name.isNotEmpty() ? sampleData->name : juce::File (fullPath).getFileNameWithoutExtension();
            samplePath = fullPath;

            const float step = std::fmod ((float) dataGeneration * 0.371f + (float) (juce::Time::getMillisecondCounter() & 255) / 256.0f, 1.0f);
            paletteHueOffset = step;

            reslice (desiredSliceCount);
            return true;
        }

        void reslice (int newCount)
        {
            desiredSliceCount = juce::jlimit (2, kMaxSlices, newCount);
            if (sampleData == nullptr)
                return;

            slices = sliceSampleData (*sampleData, desiredSliceCount, paletteHueOffset);
            autoPopulateAllSlices();
        }

        void updateSliceBounds (int sliceIdx, float newStart01, float newEnd01)
        {
            if (sliceIdx < 0 || sliceIdx >= (int) slices.size())
                return;

            float s0 = juce::jlimit (0.0f, 0.99f, std::min (newStart01, newEnd01));
            float s1 = juce::jlimit (s0 + 0.005f, 1.0f, std::max (newStart01, newEnd01));
            slices[(size_t) sliceIdx].start01 = s0;
            slices[(size_t) sliceIdx].end01   = s1;
            if (sampleData != nullptr)
                slices[(size_t) sliceIdx].rmsGain = computeSliceRmsGain (*sampleData, s0, s1);
            rebake();
        }

        void autoPopulateAllSlices()
        {
            nodes.clear();
            if (slices.empty()) { selectedNode = -1; rebake(); return; }

            const int n = std::min (kMaxTimelineNodes, (int) slices.size());
            const float halfSpan = juce::jlimit (0.03f, 0.22f, 0.72f / (float) std::max (1, n));
            for (int i = 0; i < n; ++i)
            {
                KloudNode node;
                node.sliceIndex    = i;
                node.timelinePos   = (n == 1) ? 0.5f : (0.04f + 0.92f * ((float) i / (float) (n - 1)));
                node.regionStart01 = (i == 0) ? 0.0f : juce::jlimit (0.0f, node.timelinePos - 0.005f, node.timelinePos - halfSpan);
                node.regionEnd01   = (i == n - 1) ? 1.0f : juce::jlimit (node.timelinePos + 0.005f, 1.0f, node.timelinePos + halfSpan);
                node.level         = 1.0f;
                node.pitchSemis    = 0.0f;
                node.sizeMs        = 180.0f;
                node.densityHz     = 24.0f;
                node.spray         = 0.25f;
                node.spread        = 0.50f;
                node.detail        = 0.50f;
                node.noise         = 0.0f;
                node.pan           = 0.0f;
                node.decayMs       = 180.0f;
                node.envAttackMs   = 25.0f;
                node.envDecayMs    = 180.0f;
                node.envSustain    = 0.90f;
                node.envReleaseMs  = 220.0f;
                node.colour        = slices[(size_t) i].colour;
                node.name          = slices[(size_t) i].name;
                nodes.push_back (std::move (node));
            }
            selectedNode = 0;
            rebake();
        }

        int addNode (int sliceIdx, float pos01)
        {
            if (slices.empty() || (int) nodes.size() >= kMaxTimelineNodes)
                return selectedNode;

            const int si = juce::jlimit (0, (int) slices.size() - 1, sliceIdx);
            const float p = juce::jlimit (0.0f, 1.0f, pos01);
            KloudNode node;
            node.sliceIndex    = si;
            node.timelinePos   = p;
            node.regionStart01 = juce::jlimit (0.0f, p - 0.005f, p - 0.08f);
            node.regionEnd01   = juce::jlimit (p + 0.005f, 1.0f, p + 0.08f);
            node.sizeMs        = 180.0f;
            node.densityHz     = 24.0f;
            node.detail        = 0.50f;
            node.colour        = slices[(size_t) si].colour;
            node.name          = slices[(size_t) si].name;
            nodes.push_back (std::move (node));
            sortAndTrack ((int) nodes.size() - 1);
            rebake();
            return selectedNode;
        }

        void moveNode (int idx, float newPos01)
        {
            if (idx < 0 || idx >= (int) nodes.size()) return;
            auto& n = nodes[(size_t) idx];
            const float leftW  = std::max (0.005f, n.timelinePos - n.regionStart01);
            const float rightW = std::max (0.005f, n.regionEnd01 - n.timelinePos);
            const float p = juce::jlimit (0.0f, 1.0f, newPos01);
            n.timelinePos   = p;
            n.regionStart01 = juce::jlimit (0.0f, std::max (0.0f, p - 0.005f), p - leftW);
            n.regionEnd01   = juce::jlimit (std::min (1.0f, p + 0.005f), 1.0f, p + rightW);
            sortAndTrack (idx);
            rebake();
        }
        void setNodeRegionBounds (int idx, float newStart01, float newEnd01)
        {
            if (idx < 0 || idx >= (int) nodes.size()) return;
            auto& n = nodes[(size_t) idx];
            n.regionStart01 = juce::jlimit (0.0f, std::max (0.0f, n.timelinePos - 0.005f), newStart01);
            n.regionEnd01   = juce::jlimit (std::min (1.0f, n.timelinePos + 0.005f), 1.0f, newEnd01);
            rebake();
        }

        void setNodeAdsr (int idx, float attackMs, float decayMs, float sustain01, float releaseMs)
        {
            if (idx < 0 || idx >= (int) nodes.size()) return;
            auto& n = nodes[(size_t) idx];
            n.envAttackMs  = juce::jlimit (5.0f, 2000.0f, attackMs);
            n.envDecayMs   = juce::jlimit (10.0f, 2000.0f, decayMs);
            n.envSustain   = juce::jlimit (0.0f, 1.0f, sustain01);
            n.envReleaseMs = juce::jlimit (10.0f, 3000.0f, releaseMs);
            rebake();
        }

        void removeNode (int idx)
        {
            if (idx < 0 || idx >= (int) nodes.size()) return;
            nodes.erase (nodes.begin() + idx);
            selectedNode = nodes.empty() ? -1 : juce::jlimit (0, (int) nodes.size() - 1, selectedNode);
            rebake();
        }

        void updateSelectedNode (float level, float pitchSemis, float sizeMs, float densityHz,
                                 float spray, float spread, float detail, float noise, float pan)
        {
            if (selectedNode < 0 || selectedNode >= (int) nodes.size()) return;
            auto& n = nodes[(size_t) selectedNode];
            n.level      = juce::jlimit (0.0f, 1.5f, level);
            n.pitchSemis = juce::jlimit (-24.0f, 24.0f, pitchSemis);
            n.sizeMs     = juce::jlimit (15.0f, 600.0f, sizeMs);
            n.densityHz  = juce::jlimit (1.0f, 80.0f, densityHz);
            n.spray      = juce::jlimit (0.0f, 1.0f, spray);
            n.spread     = juce::jlimit (0.0f, 1.0f, spread);
            n.detail     = juce::jlimit (0.0f, 1.0f, detail);
            n.noise      = juce::jlimit (0.0f, 1.0f, noise);
            n.pan        = juce::jlimit (-1.0f, 1.0f, pan);
            rebake();
        }

        bool saveNodeToGrainFile (int idx, const juce::File& targetFile) const
        {
            if (idx < 0 || idx >= (int) nodes.size()) return false;
            const auto& n = nodes[(size_t) idx];
            const auto srcData = (n.customSample != nullptr) ? n.customSample : sampleData;
            if (srcData == nullptr || srcData->numSamples < 8) return false;

            float s0 = 0.0f, s1 = 1.0f;
            if (n.customSample != nullptr) { s0 = n.customStart01; s1 = n.customEnd01; }
            else if (! slices.empty())
            {
                const int si = juce::jlimit (0, (int) slices.size() - 1, n.sliceIndex);
                s0 = slices[(size_t) si].start01;
                s1 = slices[(size_t) si].end01;
            }

            const int i0 = juce::jlimit (0, srcData->numSamples - 2, (int) (s0 * (float) srcData->numSamples));
            const int i1 = juce::jlimit (i0 + 4, srcData->numSamples, (int) (s1 * (float) srcData->numSamples));
            const int len = i1 - i0;
            const int numCh = (srcData->numChannels > 1 && (int) srcData->ch1.size() >= i1) ? 2 : 1;

            juce::MemoryBlock audioBlock;
            {
                juce::WavAudioFormat wav;
                auto memStream = std::make_unique<juce::MemoryOutputStream> (audioBlock, false);
                std::unique_ptr<juce::AudioFormatWriter> writer (
                    wav.createWriterFor (memStream.get(), srcData->sampleRate, (unsigned int) numCh, 24, {}, 0));
                if (writer == nullptr) return false;
                memStream.release();

                juce::AudioBuffer<float> buf (numCh, len);
                buf.copyFrom (0, 0, srcData->ch0.data() + i0, len);
                if (numCh > 1) buf.copyFrom (1, 0, srcData->ch1.data() + i0, len);
                writer->writeFromAudioSampleBuffer (buf, 0, len);
            }

            juce::ValueTree vt ("KloudGrain");
            vt.setProperty ("version", 1, nullptr);
            vt.setProperty ("name", n.name.isNotEmpty() ? n.name : targetFile.getFileNameWithoutExtension(), nullptr);
            vt.setProperty ("colour", (int) n.colour.getARGB(), nullptr);
            vt.setProperty ("leftSpan", std::max (0.005f, n.timelinePos - n.regionStart01), nullptr);
            vt.setProperty ("rightSpan", std::max (0.005f, n.regionEnd01 - n.timelinePos), nullptr);
            vt.setProperty ("level", n.level, nullptr);
            vt.setProperty ("pitchSemis", n.pitchSemis, nullptr);
            vt.setProperty ("sizeMs", n.sizeMs, nullptr);
            vt.setProperty ("densityHz", n.densityHz, nullptr);
            vt.setProperty ("spray", n.spray, nullptr);
            vt.setProperty ("spread", n.spread, nullptr);
            vt.setProperty ("detail", n.detail, nullptr);
            vt.setProperty ("noise", n.noise, nullptr);
            vt.setProperty ("pan", n.pan, nullptr);
            vt.setProperty ("envAttackMs", n.envAttackMs, nullptr);
            vt.setProperty ("envDecayMs", n.envDecayMs, nullptr);
            vt.setProperty ("envSustain", n.envSustain, nullptr);
            vt.setProperty ("envReleaseMs", n.envReleaseMs, nullptr);
            vt.setProperty ("audioWav", juce::var (audioBlock), nullptr);

            targetFile.getParentDirectory().createDirectory();
            juce::FileOutputStream out (targetFile);
            if (! out.openedOk()) return false;
            out.setPosition (0); out.truncate();
            vt.writeToStream (out);
            return true;
        }
        int loadGrainFileAtPos (const juce::File& grainFile, float pos01)
        {
            if (! grainFile.existsAsFile() || (int) nodes.size() >= kMaxTimelineNodes) return -1;

            juce::FileInputStream in (grainFile);
            if (! in.openedOk()) return -1;

            auto vt = juce::ValueTree::readFromStream (in);
            if (! vt.isValid() || ! vt.hasType ("KloudGrain")) return -1;

            const auto* block = vt.getProperty ("audioWav").getBinaryData();
            if (block == nullptr || block->getSize() < 44) return -1;

            juce::WavAudioFormat wav;
            auto memIn = std::make_unique<juce::MemoryInputStream> (*block, false);
            std::unique_ptr<juce::AudioFormatReader> reader (wav.createReaderFor (memIn.release(), true));
            if (reader == nullptr || reader->lengthInSamples < 4) return -1;

            const int len = (int) reader->lengthInSamples;
            const int ch  = (int) juce::jmin<unsigned int> (reader->numChannels, 2);
            juce::AudioBuffer<float> buf (ch, len);
            if (! reader->read (&buf, 0, len, 0, true, ch > 1)) return -1;

            auto sd = std::make_shared<SamplerData>();
            sd->name        = vt.getProperty ("name", grainFile.getFileNameWithoutExtension()).toString();
            sd->sampleRate  = reader->sampleRate > 0.0 ? reader->sampleRate : 44100.0;
            sd->numChannels = ch;
            sd->numSamples  = len;
            sd->lengthSec   = (double) len / sd->sampleRate;
            sd->ch0.assign (buf.getReadPointer (0), buf.getReadPointer (0) + len);
            if (ch > 1) sd->ch1.assign (buf.getReadPointer (1), buf.getReadPointer (1) + len);

            const float p = juce::jlimit (0.0f, 1.0f, pos01);
            const float leftW  = juce::jlimit (0.005f, 0.95f, (float) vt.getProperty ("leftSpan", 0.08f));
            const float rightW = juce::jlimit (0.005f, 0.95f, (float) vt.getProperty ("rightSpan", 0.08f));

            KloudNode node;
            node.sliceIndex      = -1;
            node.timelinePos     = p;
            node.regionStart01   = juce::jlimit (0.0f, std::max (0.0f, p - 0.005f), p - leftW);
            node.regionEnd01     = juce::jlimit (std::min (1.0f, p + 0.005f), 1.0f, p + rightW);
            node.level           = (float) vt.getProperty ("level", 1.0f);
            node.pitchSemis      = (float) vt.getProperty ("pitchSemis", 0.0f);
            node.sizeMs          = (float) vt.getProperty ("sizeMs", 180.0f);
            node.densityHz       = (float) vt.getProperty ("densityHz", 24.0f);
            node.spray           = (float) vt.getProperty ("spray", 0.25f);
            node.spread          = (float) vt.getProperty ("spread", 0.50f);
            node.detail          = (float) vt.getProperty ("detail", 0.50f);
            node.noise           = (float) vt.getProperty ("noise", 0.0f);
            node.pan             = (float) vt.getProperty ("pan", 0.0f);
            node.envAttackMs     = (float) vt.getProperty ("envAttackMs", 25.0f);
            node.envDecayMs      = (float) vt.getProperty ("envDecayMs", 180.0f);
            node.envSustain      = (float) vt.getProperty ("envSustain", 0.90f);
            node.envReleaseMs    = (float) vt.getProperty ("envReleaseMs", 220.0f);
            node.colour          = juce::Colour ((juce::uint32) (int) vt.getProperty ("colour", (int) 0xfff59e0b));
            node.name            = sd->name;
            node.customSample    = std::move (sd);
            node.customStart01   = 0.0f;
            node.customEnd01     = 1.0f;
            node.customGrainPath = grainFile.getFullPathName();

            nodes.push_back (std::move (node));
            sortAndTrack ((int) nodes.size() - 1);
            rebake();
            return selectedNode;
        }

        void selectNode (int idx)
        {
            if (nodes.empty()) { selectedNode = -1; return; }
            selectedNode = juce::jlimit (0, (int) nodes.size() - 1, idx);
            uiRev.fetch_add (1, std::memory_order_relaxed);
        }

        int getSelectedNodeIndex() const { return selectedNode; }
        const KloudNode* getSelectedNode() const
        {
            if (selectedNode >= 0 && selectedNode < (int) nodes.size()) return &nodes[(size_t) selectedNode];
            return nullptr;
        }

        juce::String serialiseState() const
        {
            juce::String out;
            out << "G:" << juce::String (masterGain, 4) << "|S:";
            for (int i = 0; i < (int) slices.size(); ++i)
            {
                if (i > 0) out << ",";
                out << juce::String (slices[(size_t) i].start01, 5) << ":" << juce::String (slices[(size_t) i].end01, 5);
            }
            out << "|N:";
            for (int i = 0; i < (int) nodes.size(); ++i)
            {
                if (i > 0) out << ";";
                const auto& n = nodes[(size_t) i];
                out << n.sliceIndex << "," << juce::String (n.timelinePos, 5) << "," << juce::String (n.level, 4) << ","
                    << juce::String (n.pitchSemis, 3) << "," << juce::String (n.sizeMs, 2) << "," << juce::String (n.densityHz, 2) << ","
                    << juce::String (n.spray, 4) << "," << juce::String (n.spread, 4) << "," << juce::String (n.detail, 4) << ","
                    << juce::String (n.noise, 4) << "," << juce::String (n.pan, 4) << "," << juce::String (n.decayMs, 2) << ","
                    << (n.customGrainPath.isNotEmpty() ? juce::Base64::toBase64 (n.customGrainPath.toRawUTF8(), n.customGrainPath.getNumBytesAsUTF8()) : juce::String()) << ","
                    << juce::String (n.regionStart01, 5) << "," << juce::String (n.regionEnd01, 5) << ","
                    << juce::String (n.envAttackMs, 1) << "," << juce::String (n.envDecayMs, 1) << ","
                    << juce::String (n.envSustain, 4) << "," << juce::String (n.envReleaseMs, 1);
            }
            return out;
        }
        void deserialiseState (const juce::String& text)
        {
            juce::String body = text;
            if (body.startsWith ("G:"))
            {
                const int pipeIdx = body.indexOfChar ('|');
                if (pipeIdx > 2)
                {
                    masterGain = juce::jlimit (0.0f, 8.0f, body.substring (2, pipeIdx).getFloatValue());
                    body = body.substring (pipeIdx + 1);
                }
            }

            const int nPos = body.indexOf ("|N:");
            if (! body.startsWith ("S:") || nPos < 0) return;

            const auto sPart = body.substring (2, nPos);
            const auto nPart = body.substring (nPos + 3);
            if (sPart.isEmpty() && nPart.isEmpty()) { clearAll(); return; }

            if (sampleData != nullptr)
            {
                juce::StringArray sTokens;
                sTokens.addTokens (sPart, ",", "");
                if (sTokens.size() >= 2)
                {
                    const int count = juce::jlimit (2, kMaxSlices, sTokens.size());
                    desiredSliceCount = count;
                    slices = sliceSampleData (*sampleData, count, paletteHueOffset);
                    for (int i = 0; i < count && i < (int) slices.size(); ++i)
                    {
                        juce::StringArray bounds;
                        bounds.addTokens (sTokens[i], ":", "");
                        if (bounds.size() == 2)
                        {
                            float s0 = juce::jlimit (0.0f, 0.99f, bounds[0].getFloatValue());
                            float s1 = juce::jlimit (s0 + 0.005f, 1.0f, bounds[1].getFloatValue());
                            slices[(size_t) i].start01 = s0;
                            slices[(size_t) i].end01   = s1;
                            slices[(size_t) i].rmsGain = computeSliceRmsGain (*sampleData, s0, s1);
                        }
                    }
                }
            }

            std::vector<KloudNode> parsed;
            juce::StringArray nTokens;
            nTokens.addTokens (nPart, ";", "");
            for (const auto& tok : nTokens)
            {
                if (tok.isEmpty() || (int) parsed.size() >= kMaxTimelineNodes) continue;
                juce::StringArray fields;
                fields.addTokens (tok, ",", "");
                if (fields.size() >= 11)
                {
                    const int rawSliceIdx = fields[0].getIntValue();
                    const float pos       = juce::jlimit (0.0f, 1.0f, fields[1].getFloatValue());
                    const float lvl       = juce::jlimit (0.0f, 1.5f, fields[2].getFloatValue());
                    const float pitch     = juce::jlimit (-24.0f, 24.0f, fields[3].getFloatValue());
                    const float sz        = juce::jlimit (15.0f, 600.0f, fields[4].getFloatValue());
                    const float dens      = juce::jlimit (1.0f, 80.0f, fields[5].getFloatValue());
                    const float spray     = juce::jlimit (0.0f, 1.0f, fields[6].getFloatValue());
                    const float spread    = juce::jlimit (0.0f, 1.0f, fields[7].getFloatValue());
                    const float detail    = juce::jlimit (0.0f, 1.0f, fields[8].getFloatValue());
                    const float noise     = juce::jlimit (0.0f, 1.0f, fields[9].getFloatValue());
                    const float pan       = juce::jlimit (-1.0f, 1.0f, fields[10].getFloatValue());
                    const float decay     = (fields.size() >= 12) ? juce::jlimit (10.0f, 3000.0f, fields[11].getFloatValue()) : 180.0f;
                    const float rStart    = (fields.size() >= 14) ? juce::jlimit (0.0f, pos, fields[13].getFloatValue()) : std::max (0.0f, pos - 0.08f);
                    const float rEnd      = (fields.size() >= 15) ? juce::jlimit (pos, 1.0f, fields[14].getFloatValue()) : std::min (1.0f, pos + 0.08f);
                    const float envA      = (fields.size() >= 16) ? juce::jlimit (5.0f, 2000.0f, fields[15].getFloatValue()) : 25.0f;
                    const float envD      = (fields.size() >= 17) ? juce::jlimit (10.0f, 2000.0f, fields[16].getFloatValue()) : 180.0f;
                    const float envS      = (fields.size() >= 18) ? juce::jlimit (0.0f, 1.0f, fields[17].getFloatValue()) : 0.90f;
                    const float envR      = (fields.size() >= 19) ? juce::jlimit (10.0f, 3000.0f, fields[18].getFloatValue()) : 220.0f;
                    juce::String grainPath;
                    if (fields.size() >= 13 && fields[12].isNotEmpty())
                    {
                        juce::MemoryOutputStream dec;
                        if (juce::Base64::convertFromBase64 (dec, fields[12]))
                            grainPath = dec.toString();
                    }

                    if (rawSliceIdx < 0 && grainPath.isNotEmpty() && juce::File (grainPath).existsAsFile())
                    {
                        const int prevCount = (int) nodes.size();
                        nodes = parsed;
                        if (loadGrainFileAtPos (juce::File (grainPath), pos) >= 0 && (int) nodes.size() > prevCount)
                        {
                            auto& loaded = nodes.back();
                            loaded.level = lvl; loaded.pitchSemis = pitch; loaded.sizeMs = sz;
                            loaded.densityHz = dens; loaded.spray = spray; loaded.spread = spread;
                            loaded.detail = detail; loaded.noise = noise; loaded.pan = pan;
                            loaded.decayMs = decay; loaded.regionStart01 = rStart; loaded.regionEnd01 = rEnd;
                            loaded.envAttackMs = envA; loaded.envDecayMs = envD; loaded.envSustain = envS; loaded.envReleaseMs = envR;
                            parsed = nodes;
                        }
                        continue;
                    }

                    if (! slices.empty() && rawSliceIdx >= 0)
                    {
                        KloudNode n;
                        n.sliceIndex  = juce::jlimit (0, (int) slices.size() - 1, rawSliceIdx);
                        n.timelinePos = pos; n.regionStart01 = rStart; n.regionEnd01 = rEnd;
                        n.level = lvl; n.pitchSemis = pitch; n.sizeMs = sz;
                        n.densityHz = dens; n.spray = spray; n.spread = spread; n.detail = detail;
                        n.noise = noise; n.pan = pan; n.decayMs = decay;
                        n.envAttackMs = envA; n.envDecayMs = envD; n.envSustain = envS; n.envReleaseMs = envR;
                        n.colour = slices[(size_t) n.sliceIndex].colour;
                        n.name   = slices[(size_t) n.sliceIndex].name;
                        parsed.push_back (std::move (n));
                    }
                }
            }
            nodes = std::move (parsed);
            if (! nodes.empty()) sortAndTrack (0);
            else selectedNode = -1;
            rebake();
        }
        std::shared_ptr<const SamplerData> getSampleData() const { return sampleData; }
        const std::vector<SliceRegion>& getSlices() const { return slices; }
        const std::vector<KloudNode>& getNodes() const { return nodes; }
        int getSliceCount() const { return (int) slices.size(); }
        const juce::String& getSampleName() const { return sampleName; }
        const juce::String& getSamplePath() const { return samplePath; }
        std::shared_ptr<const KloudsSnapshot> getSnapshot() const { return snapshot; }
        uint32_t getUiRevision() const { return uiRev.load (std::memory_order_relaxed); }
        KloudsDisplayState display;

    private:
        void sortAndTrack (int trackIdx)
        {
            if (nodes.empty()) { selectedNode = -1; return; }
            const float targetPos = nodes[(size_t) juce::jlimit (0, (int) nodes.size() - 1, trackIdx)].timelinePos;
            const juce::String targetName = nodes[(size_t) juce::jlimit (0, (int) nodes.size() - 1, trackIdx)].name;
            std::sort (nodes.begin(), nodes.end(), [] (const KloudNode& a, const KloudNode& b) { return a.timelinePos < b.timelinePos; });
            selectedNode = 0;
            for (int i = 0; i < (int) nodes.size(); ++i)
                if (std::abs (nodes[(size_t) i].timelinePos - targetPos) < 1.0e-5f && nodes[(size_t) i].name == targetName)
                { selectedNode = i; break; }
        }

        void rebake()
        {
            auto next = std::make_shared<KloudsSnapshot>();
            next->generation = ++snapshotSeq;
            next->masterGain = masterGain;
            next->sampleData = sampleData;
            next->slices     = slices;
            next->nodes.reserve (nodes.size());

            for (const auto& n : nodes)
            {
                BakedKloudNode bn;
                bn.timelinePos = n.timelinePos; bn.regionStart01 = n.regionStart01; bn.regionEnd01 = n.regionEnd01;
                if (n.customSample != nullptr)
                {
                    bn.sampleOverride = n.customSample;
                    bn.start01 = n.customStart01; bn.end01 = n.customEnd01;
                    bn.rmsCompGain = computeSliceRmsGain (*n.customSample, n.customStart01, n.customEnd01);
                }
                else
                {
                    if (slices.empty()) continue;
                    const int si = juce::jlimit (0, (int) slices.size() - 1, n.sliceIndex);
                    bn.start01 = slices[(size_t) si].start01; bn.end01 = slices[(size_t) si].end01;
                    bn.rmsCompGain = slices[(size_t) si].rmsGain;
                }
                bn.level = n.level; bn.pitchRatio = std::exp2 (n.pitchSemis / 12.0f);
                bn.sizeMs = n.sizeMs; bn.densityHz = n.densityHz; bn.spray = n.spray;
                bn.spread = n.spread; bn.detail = n.detail; bn.noise = n.noise;
                bn.decayMs = n.decayMs; bn.envAttackMs = n.envAttackMs; bn.envDecayMs = n.envDecayMs;
                bn.envSustain = n.envSustain; bn.envReleaseMs = n.envReleaseMs;
                const float panAng = (std::clamp (n.pan, -1.0f, 1.0f) + 1.0f) * 0.78539816f;
                bn.panL = std::cos (panAng) * 1.41421356f;
                bn.panR = std::sin (panAng) * 1.41421356f;
                next->nodes.push_back (bn);
            }
            snapshot = next;
            uiRev.fetch_add (1, std::memory_order_relaxed);
            if (onSnapshotReady) onSnapshotReady (next);
        }

        std::shared_ptr<const SamplerData> sampleData;
        std::vector<SliceRegion> slices;
        std::vector<KloudNode> nodes;
        int desiredSliceCount = 12, selectedNode = 0;
        float masterGain = 3.0f, paletteHueOffset = 0.0f;
        uint64_t dataGeneration = 0, snapshotSeq = 0;
        juce::String sampleName, samplePath;
        std::shared_ptr<const KloudsSnapshot> snapshot;
        std::atomic<uint32_t> uiRev { 1 };
    };
    class KloudsOscillator
    {
    public:
        static constexpr int kMaxActiveMix = 4;

        KloudsOscillator() noexcept { tables = &KloudsTables::get(); rng = 0x9e3779b9u; }

        void prepare (double sampleRate)
        {
            sr = sampleRate > 0.0 ? sampleRate : 44100.0;
            juce::dsp::ProcessSpec spec { sr, 512, 1 };
            detailFilterL.prepare (spec); detailFilterR.prepare (spec);
            detailFilterL.setType (juce::dsp::StateVariableTPTFilterType::lowpass);
            detailFilterR.setType (juce::dsp::StateVariableTPTFilterType::lowpass);

            airShelfL.prepare (spec); airShelfR.prepare (spec);
            airShelfL.coefficients = juce::dsp::IIR::Coefficients<float>::makeHighShelf (sr, 2400.0f, 0.707f, 1.0f);
            airShelfR.coefficients = juce::dsp::IIR::Coefficients<float>::makeHighShelf (sr, 2400.0f, 0.707f, 1.0f);

            tunedNoiseFilterL.prepare (spec); tunedNoiseFilterR.prepare (spec);
            tunedNoiseFilterL.setType (juce::dsp::StateVariableTPTFilterType::bandpass);
            tunedNoiseFilterR.setType (juce::dsp::StateVariableTPTFilterType::bandpass);

            tunedNoiseOctL.prepare (spec); tunedNoiseOctR.prepare (spec);
            tunedNoiseOctL.setType (juce::dsp::StateVariableTPTFilterType::bandpass);
            tunedNoiseOctR.setType (juce::dsp::StateVariableTPTFilterType::bandpass);

            smoothPos.reset (sr, 0.010);
            smoothDetailCutoff.reset (sr, 0.015);
            smoothNoiseHz.reset (sr, 0.008);
            reset (0.0f);
        }

        void reset (float startPhase01)
        {
            const uint32_t seedOff = (uint32_t) ((startPhase01 - std::floor (startPhase01)) * 65535.0f);
            rng = (0x9e3779b9u ^ (seedOff + 1u)) | 1u;
            for (auto& g : pool) g.active = false;
            for (auto& ne : nodeEnvs) { ne.stage = 0; ne.level = 0.0f; }
            activeGrains = 0; spawnCounter = 0.0;
            detailFilterL.reset(); detailFilterR.reset();
            airShelfL.reset(); airShelfR.reset();
            tunedNoiseFilterL.reset(); tunedNoiseFilterR.reset();
            tunedNoiseOctL.reset(); tunedNoiseOctR.reset();
            lastShelfDetail = -1.0f;
            hasInit = false;
        }

        void processStereoBlock (const KloudsSnapshot* snap, float pos01, double baseDt,
                                 float* dstL, float* dstR, int numSamples, int maxGrainsCap = kMaxPoolGrains) noexcept
        {
            std::fill_n (dstL, numSamples, 0.0f);
            std::fill_n (dstR, numSamples, 0.0f);
            if (snap == nullptr || snap->nodes.empty() || baseDt <= 0.0 || numSamples <= 0) return;

            const float clampedPos = std::clamp (pos01, 0.0f, 1.0f);
            if (! hasInit) { smoothPos.setCurrentAndTargetValue (clampedPos); updateControl (snap, clampedPos, baseDt, numSamples); }
            else { smoothPos.setTargetValue (clampedPos); updateControl (snap, smoothPos.skip (numSamples), baseDt, numSamples); }

            if (activeGrains == 0 && (activeMixCount == 0 || regionEnvGain <= 1.0e-4f)) return;
            const int grainCap = std::clamp (maxGrainsCap, 8, kMaxPoolGrains);

            for (int n = 0; n < numSamples; ++n)
            {
                spawnCounter -= 1.0;
                if (spawnCounter <= 0.0)
                {
                    if (activeMixCount > 0 && regionEnvGain > 0.001f && activeGrains < grainCap) spawnNextGrain (snap, baseDt);
                    spawnCounter = std::max (1.0, spawnCounter + spawnInterval);
                }

                float accL = 0.0f, accR = 0.0f;
                int countAlive = 0;
                for (int i = 0; i < kMaxPoolGrains; ++i)
                {
                    PoolGrain& gr = pool[(size_t) i];
                    if (! gr.active) continue;
                    const float nodeEnv = (gr.nodeIndex >= 0 && gr.nodeIndex < kMaxTimelineNodes) ? nodeEnvs[(size_t) gr.nodeIndex].level : 1.0f;
                    if (nodeEnv <= 1.0e-5f) { gr.active = false; continue; }

                    const float sL = readHermite (gr.c0, gr.nSamp, gr.posL);
                    const float sR = readHermite (gr.c1 != nullptr ? gr.c1 : gr.c0, gr.nSamp, gr.posR);

                    float env = 1.0f;
                    if (gr.phase < gr.attackEnd)
                    {
                        const float wp = (gr.phase * gr.invAttackEnd) * (0.5f * (float) kWindowSize);
                        const int wi = std::clamp ((int) wp, 0, kWindowSize - 1);
                        env = tables->winHann[wi] + (tables->winHann[wi + 1] - tables->winHann[wi]) * (wp - (float) wi);
                    }
                    else if (gr.phase > gr.decayStart)
                    {
                        const float relU = std::clamp ((gr.phase - gr.decayStart) * gr.invReleaseSpan, 0.0f, 1.0f);
                        const float wp = (0.5f + relU * 0.5f) * (float) kWindowSize;
                        const int wi = std::clamp ((int) wp, 0, kWindowSize - 1);
                        env = tables->winHann[wi] + (tables->winHann[wi + 1] - tables->winHann[wi]) * (wp - (float) wi);
                    }

                    const float finalEnv = env * nodeEnv * gr.bounceFade;
                    accL += sL * finalEnv * gr.gl; accR += sR * finalEnv * gr.gr;
                    ++countAlive;

                    advanceGrainPos (gr.posL, gr.incL, gr.minSamp, gr.maxSamp, gr.bounceFade);
                    advanceGrainPos (gr.posR, gr.incR, gr.minSamp, gr.maxSamp, gr.bounceFade);
                    gr.bounceFade = std::min (1.0f, gr.bounceFade + 0.04f);
                    gr.phase += gr.phaseInc;
                    if (gr.phase >= 1.0f) { gr.active = false; --countAlive; }
                }
                activeGrains = countAlive;

                float bL = accL, bR = accR;

                // DETAIL limpio sin aliasing: < 0.5 poda parciales (LPF); > 0.5 realza parciales altos (High-Shelf puro)
                if (blockDetail < 0.495f)
                {
                    bL = detailFilterL.processSample (0, bL);
                    bR = detailFilterR.processSample (0, bR);
                }
                else if (blockDetail > 0.505f)
                {
                    bL = airShelfL.processSample (bL);
                    bR = airShelfR.processSample (bR);
                }

                // NOISE: crossfade progresivo hacia ruido resonante afinado (Q alto) tocable en el teclado
                if (blockNoise > 0.005f)
                {
                    const float sigEnv = std::max (0.015f, 0.5f * (std::abs (bL) + std::abs (bR)));
                    const float whiteL = (rand01() * 2.0f - 1.0f) * sigEnv;
                    const float whiteR = (rand01() * 2.0f - 1.0f) * sigEnv;

                    const float pitchGainComp = std::clamp (std::sqrt (lastTargetHz / 261.625f), 0.55f, 2.2f);
                    const float tunedFundL = tunedNoiseFilterL.processSample (0, whiteL) * 4.8f * pitchGainComp;
                    const float tunedFundR = tunedNoiseFilterR.processSample (0, whiteR) * 4.8f * pitchGainComp;
                    const float tunedOctL  = tunedNoiseOctL.processSample (0, whiteL) * 2.4f * pitchGainComp;
                    const float tunedOctR  = tunedNoiseOctR.processSample (0, whiteR) * 2.4f * pitchGainComp;

                    const float tunedL = tunedFundL + tunedOctL;
                    const float tunedR = tunedFundR + tunedOctR;

                    const float dryW = std::cos (blockNoise * 1.5707963f);
                    const float wetW = std::sin (blockNoise * 1.5707963f);
                    bL = bL * dryW + tunedL * wetW;
                    bR = bR * dryW + tunedR * wetW;
                }

                dstL[n] = bL;
                dstR[n] = bR;
            }
        }
    private:
        struct PoolGrain
        {
            bool active = false;
            int nodeIndex = 0, nSamp = 0;
            std::shared_ptr<const SamplerData> sample;
            const float* c0 = nullptr;
            const float* c1 = nullptr;
            double posL = 0.0, posR = 0.0, incL = 1.0, incR = 1.0, minSamp = 0.0, maxSamp = 2.0;
            float phase = 0.0f, phaseInc = 0.0f, attackEnd = 0.22f, invAttackEnd = 4.5f;
            float decayStart = 0.78f, invReleaseSpan = 4.5f, bounceFade = 1.0f, gl = 1.0f, gr = 1.0f;
        };
        struct NodeEnvState { int stage = 0; float level = 0.0f; };

        static float readHermite (const float* data, int nSamp, double pos) noexcept
        {
            const int i1 = std::clamp ((int) pos, 0, nSamp - 1);
            const int i0 = std::max (0, i1 - 1);
            const int i2 = std::min (nSamp - 1, i1 + 1);
            const int i3 = std::min (nSamp - 1, i1 + 2);
            const float f = (float) (pos - (double) i1);
            const float y0 = data[i0], y1 = data[i1], y2 = data[i2], y3 = data[i3];
            const float c1 = 0.5f * (y2 - y0);
            const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
            const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
            return ((c3 * f + c2) * f + c1) * f + y1;
        }

        static void advanceGrainPos (double& pos, double& inc, double minS, double maxS, float& fade) noexcept
        {
            pos += inc;
            if (pos >= maxS) { pos = std::max (minS, 2.0 * maxS - pos); inc = -inc; fade = 0.25f; }
            else if (pos <= minS) { pos = std::min (maxS, 2.0 * minS - pos); inc = -inc; fade = 0.25f; }
        }

        float rand01() noexcept
        {
            rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
            return (float) (rng >> 8) * (1.0f / 16777216.0f);
        }

        void spawnNextGrain (const KloudsSnapshot* snap, double baseDt) noexcept
        {
            if (activeMixCount <= 0) return;
            int slot = -1;
            for (int i = 0; i < kMaxPoolGrains; ++i) if (! pool[(size_t) i].active) { slot = i; break; }
            if (slot < 0) return;

            const float rPick = rand01();
            int chosenIdx = activeNodeIndices[0];
            for (int k = 0; k < activeMixCount; ++k)
                if (rPick <= activeNodeCumWeights[(size_t) k]) { chosenIdx = activeNodeIndices[(size_t) k]; break; }

            if (chosenIdx < 0 || chosenIdx >= (int) snap->nodes.size()) return;
            if (chosenIdx < kMaxTimelineNodes && nodeEnvs[(size_t) chosenIdx].level <= 1.0e-4f) return;

            const BakedKloudNode& bn = snap->nodes[(size_t) chosenIdx];
            auto sd = (bn.sampleOverride != nullptr) ? bn.sampleOverride : snap->sampleData;
            if (sd == nullptr || sd->numSamples < 8 || sd->ch0.empty()) return;

            PoolGrain& gr = pool[(size_t) slot];
            gr.nodeIndex = chosenIdx; gr.sample = sd; gr.nSamp = sd->numSamples;
            gr.c0 = sd->ch0.data();
            gr.c1 = (sd->numChannels > 1 && (int) sd->ch1.size() >= sd->numSamples) ? sd->ch1.data() : nullptr;

            const double srcRate = sd->sampleRate > 0.0 ? sd->sampleRate : 44100.0;
            gr.minSamp = (double) bn.start01 * (double) (sd->numSamples - 1);
            gr.maxSamp = std::max (gr.minSamp + 4.0, (double) bn.end01 * (double) (sd->numSamples - 1) - 1.0e-3);
            const double span = gr.maxSamp - gr.minSamp;

            const float spray = std::clamp (bn.spray, 0.0f, 1.0f);
            const double startNorm = (spray <= 0.01f) ? 0.05 : std::clamp (0.10 + (double) (rand01() * 2.0f - 1.0f) * 0.50 * (double) spray + (double) rand01() * 0.45 * (double) spray, 0.0, 0.96);
            const double basePos = gr.minSamp + span * startNorm;

            const float spread = std::clamp (bn.spread, 0.0f, 1.0f);
            const float rndPan = (rand01() * 2.0f - 1.0f) * spread;
            const double haasOffset = (double) rndPan * (double) spread * std::min (span * 0.18, 0.018 * srcRate);
            gr.posL = std::clamp (basePos - haasOffset * 0.5, gr.minSamp, gr.maxSamp);
            gr.posR = std::clamp (basePos + haasOffset * 0.5, gr.minSamp, gr.maxSamp);

            const double noteRatio = (baseDt * sr) / (double) kC4Hz;
            const double pitchJitter = 1.0 + (double) (rand01() * 2.0f - 1.0f) * (double) (spray * spray) * 0.035;
            const double totalRatio = std::clamp (noteRatio * (double) bn.pitchRatio * pitchJitter, 0.0625, 16.0);
            const double dir = (spray > 0.65f && rand01() < (spray - 0.65f) * 1.1f) ? -1.0 : 1.0;
            gr.incL = dir * totalRatio * (srcRate / sr);
            gr.incR = gr.incL * (1.0 + (double) rndPan * (double) spread * 0.0035);

            const double bodyMs = std::clamp ((double) bn.sizeMs, 15.0, 600.0);
            const double attackMs = std::clamp (bodyMs * 0.22, 6.0, 180.0);
            const double releaseMs = std::clamp (bodyMs * 0.25, 8.0, 220.0);
            const double sustainMs = std::max (12.0, bodyMs * 0.65);
            const double totalMs = attackMs + sustainMs + releaseMs;
            gr.phase = 0.0f;
            gr.phaseInc = (float) (1.0 / std::max (64.0, totalMs * 0.001 * sr));
            gr.attackEnd = (float) std::clamp (attackMs / totalMs, 0.05, 0.42);
            gr.invAttackEnd = 1.0f / std::max (1.0e-4f, gr.attackEnd);
            gr.decayStart = (float) std::clamp ((attackMs + sustainMs) / totalMs, (double) gr.attackEnd + 0.05, 0.92);
            gr.invReleaseSpan = 1.0f / std::max (1.0e-4f, 1.0f - gr.decayStart);
            gr.bounceFade = 1.0f;

            const int pi = std::clamp ((int) ((rndPan * 0.5f + 0.5f) * (float) (kPanSteps - 1) + 0.5f), 0, kPanSteps - 1);
            const float gain = bn.level * bn.rmsCompGain * currentNormGain;
            gr.gl = tables->panL[pi] * bn.panL * gain;
            gr.gr = tables->panR[pi] * bn.panR * gain;
            gr.active = true;
            ++activeGrains;
        }
        void updateControl (const KloudsSnapshot* snap, float pos01, double baseDt, int chunkSamples) noexcept
        {
            const auto& nodes = snap->nodes;
            const int count = std::min (kMaxTimelineNodes, (int) nodes.size());
            const double ctrlDt = (double) chunkSamples / std::max (1.0, sr);
            activeMixCount = 0; float sumWeights = 0.0f, maxLevel = 0.0f;

            for (int i = 0; i < count; ++i)
            {
                const auto& nd = nodes[(size_t) i];
                const bool inside = (pos01 >= nd.regionStart01 && pos01 <= nd.regionEnd01);
                auto& ne = nodeEnvs[(size_t) i];
                if (inside)
                {
                    if (ne.stage == 0 || ne.stage == 4) ne.stage = 1;
                    if (ne.stage == 1) { ne.level += (float) (ctrlDt / std::max (0.005, (double) nd.envAttackMs * 0.001)); if (ne.level >= 1.0f) { ne.level = 1.0f; ne.stage = 2; } }
                    else if (ne.stage == 2) { const float sus = std::clamp (nd.envSustain, 0.0f, 1.0f); ne.level -= (float) (ctrlDt / std::max (0.010, (double) nd.envDecayMs * 0.001)) * (1.0f - sus); if (ne.level <= sus) { ne.level = sus; ne.stage = 3; } }
                    else if (ne.stage == 3) ne.level = std::clamp (nd.envSustain, 0.0f, 1.0f);
                }
                else if (ne.stage != 0)
                {
                    ne.stage = 4; ne.level -= (float) (ctrlDt / std::max (0.010, (double) nd.envReleaseMs * 0.001));
                    if (ne.level <= 0.0f) { ne.level = 0.0f; ne.stage = 0; }
                }
                if (ne.level > 1.0e-4f)
                {
                    maxLevel = std::max (maxLevel, ne.level);
                    if (activeMixCount < kMaxActiveMix) { activeNodeIndices[(size_t) activeMixCount] = i; activeNodeWeights[(size_t) activeMixCount] = ne.level; sumWeights += ne.level; ++activeMixCount; }
                }
            }
            if (activeMixCount == 0 || sumWeights <= 1.0e-4f) { regionEnvGain = 0.0f; return; }
            regionEnvGain = std::clamp (maxLevel, 0.0f, 1.0f);

            double avgDens = 0.0, avgBody = 0.0;
            float avgDetail = 0.0f, avgNoise = 0.0f, avgPitchRatio = 0.0f, accCum = 0.0f;
            for (int k = 0; k < activeMixCount; ++k)
            {
                const float w = activeNodeWeights[(size_t) k] / sumWeights;
                accCum += w; activeNodeCumWeights[(size_t) k] = (k == activeMixCount - 1) ? 1.0f : accCum;
                const BakedKloudNode& bn = nodes[(size_t) activeNodeIndices[(size_t) k]];
                avgDens += (double) bn.densityHz * (double) w; avgBody += (double) bn.sizeMs * (double) w;
                avgDetail += bn.detail * w; avgNoise += bn.noise * w; avgPitchRatio += bn.pitchRatio * w;
            }

            const double totalDens = std::clamp (avgDens * (double) std::min (2, activeMixCount), 1.0, 120.0);
            spawnInterval = sr / totalDens;
            const double overlap = std::min ((double) kMaxPoolGrains, std::max (1.0, totalDens * std::max (0.03, avgBody * 0.001)));
            currentNormGain = (float) (3.2 / std::pow (overlap, 0.36)) * std::clamp (snap->masterGain, 0.0f, 8.0f);

            blockDetail = std::clamp (avgDetail, 0.0f, 1.0f);
            blockNoise  = std::clamp (avgNoise, 0.0f, 1.0f);
            const float lpNorm = std::clamp (blockDetail * 2.0f, 0.0f, 1.0f);
            const float cutoff = tables->lookupCutoff (lpNorm);
            const float targetHz = std::clamp ((float) (baseDt * sr) * avgPitchRatio, 45.0f, (float) (sr * 0.42));

            if (! hasInit)
            {
                smoothDetailCutoff.setCurrentAndTargetValue (cutoff);
                smoothNoiseHz.setCurrentAndTargetValue (targetHz);
                detailFilterL.setCutoffFrequency (cutoff); detailFilterR.setCutoffFrequency (cutoff);
                detailFilterL.setResonance (0.75f); detailFilterR.setResonance (0.75f);
                tunedNoiseFilterL.setCutoffFrequency (targetHz); tunedNoiseFilterR.setCutoffFrequency (targetHz);
                tunedNoiseFilterL.setResonance (34.0f); tunedNoiseFilterR.setResonance (34.0f);
                tunedNoiseOctL.setCutoffFrequency (std::min (targetHz * 2.0f, (float) (sr * 0.45)));
                tunedNoiseOctR.setCutoffFrequency (std::min (targetHz * 2.0f, (float) (sr * 0.45)));
                tunedNoiseOctL.setResonance (28.0f); tunedNoiseOctR.setResonance (28.0f);
                lastTargetHz = targetHz;
                hasInit = true;
            }
            else
            {
                smoothDetailCutoff.setTargetValue (cutoff);
                smoothNoiseHz.setTargetValue (targetHz);
                const float cHz = smoothDetailCutoff.skip (chunkSamples);
                const float nHz = smoothNoiseHz.skip (chunkSamples);
                lastTargetHz = nHz;
                detailFilterL.setCutoffFrequency (cHz); detailFilterR.setCutoffFrequency (cHz);
                tunedNoiseFilterL.setCutoffFrequency (nHz); tunedNoiseFilterR.setCutoffFrequency (nHz);
                const float octHz = std::min (nHz * 2.0f, (float) (sr * 0.45));
                tunedNoiseOctL.setCutoffFrequency (octHz); tunedNoiseOctR.setCutoffFrequency (octHz);
            }

            if (blockDetail > 0.505f && std::abs (blockDetail - lastShelfDetail) > 0.005f)
            {
                lastShelfDetail = blockDetail;
                const float boostNorm = (blockDetail - 0.5f) * 2.0f;
                const float shelfGain = 1.0f + boostNorm * 2.8f; // hasta +11.5 dB limpios sin aliasing
                *airShelfL.coefficients = *juce::dsp::IIR::Coefficients<float>::makeHighShelf (sr, 2400.0f, 0.707f, shelfGain);
                *airShelfR.coefficients = *juce::dsp::IIR::Coefficients<float>::makeHighShelf (sr, 2400.0f, 0.707f, shelfGain);
            }
        }

        const KloudsTables* tables = nullptr;
        double sr = 44100.0, spawnInterval = 2000.0, spawnCounter = 0.0;
        bool hasInit = false;
        uint32_t rng = 1u;
        int activeMixCount = 0, activeGrains = 0;
        std::array<int, kMaxActiveMix> activeNodeIndices {};
        std::array<float, kMaxActiveMix> activeNodeWeights {};
        std::array<float, kMaxActiveMix> activeNodeCumWeights {};
        float regionEnvGain = 0.0f, currentNormGain = 1.0f, blockDetail = 0.5f, blockNoise = 0.0f;
        float lastShelfDetail = -1.0f, lastTargetHz = 261.625f;
        std::array<PoolGrain, kMaxPoolGrains> pool {};
        std::array<NodeEnvState, kMaxTimelineNodes> nodeEnvs {};
        juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothPos;
        juce::SmoothedValue<float, juce::ValueSmoothingTypes::Multiplicative> smoothDetailCutoff, smoothNoiseHz;
        juce::dsp::StateVariableTPTFilter<float> detailFilterL, detailFilterR, tunedNoiseFilterL, tunedNoiseFilterR, tunedNoiseOctL, tunedNoiseOctR;
        juce::dsp::IIR::Filter<float> airShelfL, airShelfR;
    };

    class KloudsPreviewPlayer
    {
    public:
        void prepare (double sampleRate) { sr = sampleRate > 0.0 ? sampleRate : 44100.0; pos = 0.0; env = 0.0f; active = false; }

        void process (juce::AudioBuffer<float>& buffer, std::shared_ptr<const KloudsSnapshot> snapA, int sliceA,
                      std::shared_ptr<const KloudsSnapshot> snapB, int sliceB) noexcept
        {
            const KloudsSnapshot* snap = nullptr; int sliceIdx = -1;
            if (sliceA >= 0 && snapA != nullptr && snapA->sampleData != nullptr) { snap = snapA.get(); sliceIdx = sliceA; }
            else if (sliceB >= 0 && snapB != nullptr && snapB->sampleData != nullptr) { snap = snapB.get(); sliceIdx = sliceB; }

            const bool wantPlay = (snap != nullptr && sliceIdx >= 0);
            if (! wantPlay && ! active && env <= 1.0e-5f) return;

            if (wantPlay && (! active || snap != lastSnap || sliceIdx != lastSlice))
            {
                lastSnap = snap; lastSlice = sliceIdx;
                const auto& sd = *snap->sampleData;
                float s0 = 0.0f, s1 = 1.0f;
                if (sliceIdx < (int) snap->slices.size()) { s0 = snap->slices[(size_t) sliceIdx].start01; s1 = snap->slices[(size_t) sliceIdx].end01; }
                minSamp = (double) s0 * (double) std::max (1, sd.numSamples - 1);
                maxSamp = std::max (minSamp + 4.0, (double) s1 * (double) std::max (1, sd.numSamples - 1));
                pos = minSamp; active = true;
            }

            const int numSamples = buffer.getNumSamples();
            const auto sd = (lastSnap != nullptr) ? lastSnap->sampleData : nullptr;
            if (numSamples <= 0 || sd == nullptr || sd->numSamples < 4 || sd->ch0.empty()) { active = false; env = 0.0f; return; }

            const float* c0 = sd->ch0.data();
            const float* c1 = (sd->numChannels > 1 && (int) sd->ch1.size() >= sd->numSamples) ? sd->ch1.data() : nullptr;
            const double inc = (sd->sampleRate > 0.0 ? sd->sampleRate : 44100.0) / sr;
            const float targetEnv = wantPlay ? 1.0f : 0.0f;
            const float envStep = (float) (1.0 / (0.012 * sr));
            const float rmsComp = (lastSlice >= 0 && lastSlice < (int) lastSnap->slices.size()) ? lastSnap->slices[(size_t) lastSlice].rmsGain : 1.0f;
            const float gain = std::clamp ((lastSnap != nullptr ? lastSnap->masterGain : 3.0f) * 0.45f * rmsComp, 0.0f, 3.8f);

            float* outL = buffer.getWritePointer (0);
            float* outR = buffer.getNumChannels() > 1 ? buffer.getWritePointer (1) : nullptr;

            for (int n = 0; n < numSamples; ++n)
            {
                env = (env < targetEnv) ? std::min (targetEnv, env + envStep) : std::max (targetEnv, env - envStep);
                if (env <= 1.0e-5f && ! wantPlay) { active = false; lastSnap = nullptr; lastSlice = -1; break; }
                const int i0 = std::clamp ((int) pos, 0, sd->numSamples - 2);
                const float fr = (float) (pos - (double) i0);
                const float sL = (c0[i0] + (c0[i0 + 1] - c0[i0]) * fr) * env * gain;
                const float sR = (c1 != nullptr) ? ((c1[i0] + (c1[i0 + 1] - c1[i0]) * fr) * env * gain) : sL;
                outL[n] += sL; if (outR != nullptr) outR[n] += sR;
                pos += inc; if (pos >= maxSamp) pos = minSamp;
            }
        }

    private:
        double sr = 44100.0, pos = 0.0, minSamp = 0.0, maxSamp = 4.0;
        float env = 0.0f; bool active = false;
        const KloudsSnapshot* lastSnap = nullptr; int lastSlice = -1;
    };
}

