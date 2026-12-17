#pragma once
// ============================================================================
//  KloudsCore.h  -  Motor de Porciones Granulares Estereo + Ruido Afinado
//  Modulo 100% independiente en namespace klouds (no toca ningun otro oscilador)
// ============================================================================
#include <juce_audio_basics/juce_audio_basics.h>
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
    inline constexpr int kGrainsPerNode    = 12;   // 12 granos estereo por nodo activo (24 max simultaneos -> CPU muy baja)
    inline constexpr int kWindowSize       = 1024;
    inline constexpr int kPanSteps         = 256;
    inline constexpr float kC4Hz           = 261.625565f;
    inline constexpr double kTwoPiD        = 6.2831853071795864769;

    // Porcion sobre la forma de onda del sample (ajustable manualmente con start01 y end01)
    struct SliceRegion
    {
        int id = 0;
        juce::String name;
        juce::Colour colour { 0xff38bdf8 };
        float start01 = 0.0f;      // 0..1 inicio de la porcion en el sample
        float end01   = 0.1f;      // 0..1 fin de la porcion en el sample
        float brightness = 0.5f;   // 0..1 brillo espectral estimado para colorear
        float energy     = 0.5f;   // 0..1 energia RMS
    };

    // Nodo colocado en la linea de tiempo de morphing con sus 9 controles 100% individuales
    struct KloudNode
    {
        int sliceIndex    = 0;
        float timelinePos = 0.0f;  // 0..1 posicion en la barra de morphing
        float level       = 1.0f;  // 0..1.5 volumen individual
        float pitchSemis  = 0.0f;  // -24..+24 st
        float sizeMs      = 140.0f;// 15..600 ms duracion de cada micro-grano
        float densityHz   = 22.0f; // 1..80 Hz frecuencia de disparo
        float spray       = 0.25f; // 0..1 aleatoriedad dentro de la porcion [start01..end01]
        float spread      = 0.50f; // 0..1 dispersion estereo L/R
        float detail      = 1.0f;  // 0..1 filtro armonico (1 = brillo completo, 0 = cuerpo calido)
        float noise       = 0.0f;  // 0..1 disolucion progresiva del grano en aire/ruido afinado
        float pan         = 0.0f;  // -1..+1 panorama individual
        juce::Colour colour { 0xff38bdf8 };
        juce::String name;
    };

    struct BakedKloudNode
    {
        float timelinePos = 0.0f;
        float start01     = 0.0f;
        float end01       = 0.1f;
        float level       = 1.0f;
        float pitchRatio  = 1.0f;
        float sizeMs      = 140.0f;
        float densityHz   = 22.0f;
        float spray       = 0.25f;
        float spread      = 0.50f;
        float detail      = 1.0f;
        float noise       = 0.0f;
        float panL        = 1.0f;
        float panR        = 1.0f;
    };

    struct KloudsSnapshot
    {
        uint64_t generation = 0;
        std::shared_ptr<const SamplerData> sampleData;
        std::vector<BakedKloudNode> nodes;
    };

    struct KloudsDisplayState
    {
        std::atomic<float> playhead01 { -1.0f };
        std::atomic<int>   activeVoices { 0 };
        std::atomic<int>   previewSlice { -1 };
    };

    // Tablas pre-calculadas (ventanas Hann y paneo de potencia constante)
    struct KloudsTables
    {
        float winHann[kWindowSize + 1] {};
        float panL[kPanSteps] {};
        float panR[kPanSteps] {};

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
        }

        static const KloudsTables& get()
        {
            static const KloudsTables t;
            return t;
        }
    };

    // Divide un SamplerData en numSlices porciones iguales y calcula su color segun brillo/energia
    inline std::vector<SliceRegion> sliceSampleData (const SamplerData& data, int numSlices)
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

            double sumSq = 0.0;
            double diffSq = 0.0;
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

            const float hue = std::fmod (0.52f + (float) i / (float) count * 0.44f + s.brightness * 0.12f, 1.0f);
            s.colour = juce::Colour::fromHSV (hue, 0.82f, std::clamp (0.76f + s.energy * 0.24f, 0.72f, 1.0f), 1.0f);
            slices.push_back (std::move (s));
        }

        return slices;
    }
    // Almacena el sample cargado, las porciones ajustables y los nodos de la linea de tiempo
    class KloudsStore
    {
    public:
        std::function<void (std::shared_ptr<const KloudsSnapshot>)> onSnapshotReady;

        KloudsStore()
        {
            resetToDefault();
        }

        void resetToDefault()
        {
            sampleData = granular::makeDefaultSample();
            sampleName = "Default Pluck Chord";
            samplePath.clear();
            desiredSliceCount = 12;
            reslice (12);
        }

        bool loadFromSamplerData (std::shared_ptr<const SamplerData> data, const juce::String& fullPath)
        {
            if (data == nullptr || data->numSamples < 32 || data->ch0.empty())
                return false;

            ++dataGeneration;
            sampleData = std::move (data);
            sampleName = sampleData->name.isNotEmpty() ? sampleData->name : juce::File (fullPath).getFileNameWithoutExtension();
            samplePath = fullPath;
            reslice (desiredSliceCount);
            return true;
        }

        // Cambia el numero de porciones (2..24) y puebla la linea de tiempo automaticamente
        void reslice (int newCount)
        {
            desiredSliceCount = juce::jlimit (2, kMaxSlices, newCount);
            if (sampleData == nullptr)
                return;

            slices = sliceSampleData (*sampleData, desiredSliceCount);
            autoPopulateAllSlices();
        }

        // Permite ajustar manualmente los bordes [start01, end01] de cualquier porcion sobre la forma de onda
        void updateSliceBounds (int sliceIdx, float newStart01, float newEnd01)
        {
            if (sliceIdx < 0 || sliceIdx >= (int) slices.size())
                return;

            float s0 = juce::jlimit (0.0f, 0.99f, std::min (newStart01, newEnd01));
            float s1 = juce::jlimit (s0 + 0.005f, 1.0f, std::max (newStart01, newEnd01));
            slices[(size_t) sliceIdx].start01 = s0;
            slices[(size_t) sliceIdx].end01   = s1;
            rebake();
        }

        void autoPopulateAllSlices()
        {
            nodes.clear();
            if (slices.empty())
            {
                rebake();
                return;
            }

            const int n = std::min (kMaxTimelineNodes, (int) slices.size());
            for (int i = 0; i < n; ++i)
            {
                KloudNode node;
                node.sliceIndex  = i;
                node.timelinePos = (n == 1) ? 0.5f : (0.02f + 0.96f * ((float) i / (float) (n - 1)));
                node.level       = 1.0f;
                node.pitchSemis  = 0.0f;
                node.sizeMs      = 150.0f;
                node.densityHz   = 22.0f;
                node.spray       = 0.20f;
                node.spread      = 0.45f;
                node.detail      = 1.0f;
                node.noise       = 0.0f;
                node.pan         = 0.0f;
                node.colour      = slices[(size_t) i].colour;
                node.name        = slices[(size_t) i].name;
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
            KloudNode node;
            node.sliceIndex  = si;
            node.timelinePos = juce::jlimit (0.0f, 1.0f, pos01);
            node.colour      = slices[(size_t) si].colour;
            node.name        = slices[(size_t) si].name;
            nodes.push_back (std::move (node));
            sortAndTrack ((int) nodes.size() - 1);
            rebake();
            return selectedNode;
        }

        void moveNode (int idx, float newPos01)
        {
            if (idx < 0 || idx >= (int) nodes.size())
                return;
            nodes[(size_t) idx].timelinePos = juce::jlimit (0.0f, 1.0f, newPos01);
            sortAndTrack (idx);
            rebake();
        }

        void removeNode (int idx)
        {
            if (idx < 0 || idx >= (int) nodes.size() || nodes.size() <= 1)
                return;
            nodes.erase (nodes.begin() + idx);
            selectedNode = juce::jlimit (0, (int) nodes.size() - 1, selectedNode);
            rebake();
        }

        void updateSelectedNode (float level, float pitchSemis, float sizeMs, float densityHz,
                                 float spray, float spread, float detail, float noise, float pan)
        {
            if (selectedNode < 0 || selectedNode >= (int) nodes.size())
                return;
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

        void selectNode (int idx)
        {
            if (nodes.empty()) { selectedNode = -1; return; }
            selectedNode = juce::jlimit (0, (int) nodes.size() - 1, idx);
            uiRev.fetch_add (1, std::memory_order_relaxed);
        }

        int getSelectedNodeIndex() const { return selectedNode; }
        const KloudNode* getSelectedNode() const
        {
            if (selectedNode >= 0 && selectedNode < (int) nodes.size())
                return &nodes[(size_t) selectedNode];
            return nullptr;
        }

        juce::String serialiseState() const
        {
            juce::String out;
            out << "S:";
            for (int i = 0; i < (int) slices.size(); ++i)
            {
                if (i > 0) out << ",";
                out << juce::String (slices[(size_t) i].start01, 5) << ":"
                    << juce::String (slices[(size_t) i].end01, 5);
            }
            out << "|N:";
            for (int i = 0; i < (int) nodes.size(); ++i)
            {
                if (i > 0) out << ";";
                const auto& n = nodes[(size_t) i];
                out << n.sliceIndex << ","
                    << juce::String (n.timelinePos, 5) << ","
                    << juce::String (n.level, 4) << ","
                    << juce::String (n.pitchSemis, 3) << ","
                    << juce::String (n.sizeMs, 2) << ","
                    << juce::String (n.densityHz, 2) << ","
                    << juce::String (n.spray, 4) << ","
                    << juce::String (n.spread, 4) << ","
                    << juce::String (n.detail, 4) << ","
                    << juce::String (n.noise, 4) << ","
                    << juce::String (n.pan, 4);
            }
            return out;
        }

        void deserialiseState (const juce::String& text)
        {
            const int nPos = text.indexOf ("|N:");
            if (! text.startsWith ("S:") || nPos < 0 || sampleData == nullptr)
                return;

            const auto sPart = text.substring (2, nPos);
            const auto nPart = text.substring (nPos + 3);

            juce::StringArray sTokens;
            sTokens.addTokens (sPart, ",", "");
            if (sTokens.size() >= 2)
            {
                const int count = juce::jlimit (2, kMaxSlices, sTokens.size());
                desiredSliceCount = count;
                slices = sliceSampleData (*sampleData, count);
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
                    }
                }
            }

            if (slices.empty())
                return;

            std::vector<KloudNode> parsed;
            juce::StringArray nTokens;
            nTokens.addTokens (nPart, ";", "");
            for (const auto& tok : nTokens)
            {
                if (tok.isEmpty() || (int) parsed.size() >= kMaxTimelineNodes)
                    continue;
                juce::StringArray fields;
                fields.addTokens (tok, ",", "");
                if (fields.size() >= 11)
                {
                    KloudNode n;
                    n.sliceIndex  = juce::jlimit (0, (int) slices.size() - 1, fields[0].getIntValue());
                    n.timelinePos = juce::jlimit (0.0f, 1.0f, fields[1].getFloatValue());
                    n.level       = juce::jlimit (0.0f, 1.5f, fields[2].getFloatValue());
                    n.pitchSemis  = juce::jlimit (-24.0f, 24.0f, fields[3].getFloatValue());
                    n.sizeMs      = juce::jlimit (15.0f, 600.0f, fields[4].getFloatValue());
                    n.densityHz   = juce::jlimit (1.0f, 80.0f, fields[5].getFloatValue());
                    n.spray       = juce::jlimit (0.0f, 1.0f, fields[6].getFloatValue());
                    n.spread      = juce::jlimit (0.0f, 1.0f, fields[7].getFloatValue());
                    n.detail      = juce::jlimit (0.0f, 1.0f, fields[8].getFloatValue());
                    n.noise       = juce::jlimit (0.0f, 1.0f, fields[9].getFloatValue());
                    n.pan         = juce::jlimit (-1.0f, 1.0f, fields[10].getFloatValue());
                    n.colour      = slices[(size_t) n.sliceIndex].colour;
                    n.name        = slices[(size_t) n.sliceIndex].name;
                    parsed.push_back (std::move (n));
                }
            }

            if (! parsed.empty())
            {
                nodes = std::move (parsed);
                sortAndTrack (0);
                rebake();
            }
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
            const int targetSlice = nodes[(size_t) juce::jlimit (0, (int) nodes.size() - 1, trackIdx)].sliceIndex;

            std::sort (nodes.begin(), nodes.end(), [] (const KloudNode& a, const KloudNode& b)
            {
                return a.timelinePos < b.timelinePos;
            });

            selectedNode = 0;
            for (int i = 0; i < (int) nodes.size(); ++i)
            {
                if (std::abs (nodes[(size_t) i].timelinePos - targetPos) < 1.0e-5f
                    && nodes[(size_t) i].sliceIndex == targetSlice)
                {
                    selectedNode = i;
                    break;
                }
            }
        }

        void rebake()
        {
            auto next = std::make_shared<KloudsSnapshot>();
            next->generation = ++snapshotSeq;
            next->sampleData = sampleData;
            next->nodes.reserve (nodes.size());

            for (const auto& n : nodes)
            {
                if (slices.empty()) break;
                const int si = juce::jlimit (0, (int) slices.size() - 1, n.sliceIndex);
                const auto& sl = slices[(size_t) si];

                BakedKloudNode bn;
                bn.timelinePos = n.timelinePos;
                bn.start01     = sl.start01;
                bn.end01       = sl.end01;
                bn.level       = n.level;
                bn.pitchRatio  = std::exp2 (n.pitchSemis / 12.0f);
                bn.sizeMs      = n.sizeMs;
                bn.densityHz   = n.densityHz;
                bn.spray       = n.spray;
                bn.spread      = n.spread;
                bn.detail      = n.detail;
                bn.noise       = n.noise;

                const float panAng = (std::clamp (n.pan, -1.0f, 1.0f) + 1.0f) * 0.78539816f;
                bn.panL = std::cos (panAng) * 1.41421356f;
                bn.panR = std::sin (panAng) * 1.41421356f;

                next->nodes.push_back (bn);
            }

            snapshot = next;
            uiRev.fetch_add (1, std::memory_order_relaxed);
            if (onSnapshotReady)
                onSnapshotReady (next);
        }

        std::shared_ptr<const SamplerData> sampleData;
        std::vector<SliceRegion> slices;
        std::vector<KloudNode> nodes;
        int desiredSliceCount = 12;
        int selectedNode = 0;
        uint64_t dataGeneration = 0;
        uint64_t snapshotSeq = 0;
        juce::String sampleName;
        juce::String samplePath;
        std::shared_ptr<const KloudsSnapshot> snapshot;
        std::atomic<uint32_t> uiRev { 1 };
    };

    // ========================================================================
    //  KloudsOscillator: Motor DSP de Doble Banco Granular Estereo + Ruido Afinado
    //  - Procesa estrictamente los 2 nodos adyacentes (idxA e idxB) con fundido de potencia constante.
    //  - Cada nodo tiene su propio pool de 12 granos estereo dentro de [start01, end01].
    //  - DETAIL esculpe los armonicos con un filtro resonante suave por nodo.
    //  - NOISE disuelve el propio grano en aire/ruido afinado al pitch de la nota tocada.
    // ========================================================================
    class KloudsOscillator
    {
    public:
        static constexpr int kCtrlInterval = 32;

        KloudsOscillator() noexcept
        {
            tables = &KloudsTables::get();
            rng = 0x9e3779b9u;
        }

        void prepare (double sampleRate)
        {
            sr = sampleRate > 0.0 ? sampleRate : 44100.0;
            juce::dsp::ProcessSpec spec;
            spec.sampleRate = sr;
            spec.maximumBlockSize = 512;
            spec.numChannels = 1;

            for (int s = 0; s < 2; ++s)
            {
                detailFilterL[s].prepare (spec);
                detailFilterR[s].prepare (spec);
                detailFilterL[s].setType (juce::dsp::StateVariableTPTFilterType::lowpass);
                detailFilterR[s].setType (juce::dsp::StateVariableTPTFilterType::lowpass);

                tunedNoiseFilterL[s].prepare (spec);
                tunedNoiseFilterR[s].prepare (spec);
                tunedNoiseFilterL[s].setType (juce::dsp::StateVariableTPTFilterType::bandpass);
                tunedNoiseFilterR[s].setType (juce::dsp::StateVariableTPTFilterType::bandpass);
            }

            smoothPos.reset (sr, 0.015);
            reset (0.0f);
        }

        void reset (float startPhase01)
        {
            const uint32_t seedOff = (uint32_t) ((startPhase01 - std::floor (startPhase01)) * 65535.0f);
            rng = (0x9e3779b9u ^ (seedOff + 1u)) | 1u;

            for (int s = 0; s < 2; ++s)
            {
                banks[s].killAll();
                banks[s].nodeIdx = -1;
                banks[s].gridCounter = 0.0;
                detailFilterL[s].reset();
                detailFilterR[s].reset();
                tunedNoiseFilterL[s].reset();
                tunedNoiseFilterR[s].reset();
                cachedDetail[s] = -1.0f;
                cachedPitchHz[s] = -1.0f;
            }
            lastSnapGen = 0;
            ctrlCounter = 0;
            hasInit = false;
        }

        void processStereoSample (const KloudsSnapshot* snap, float pos01, double baseDt,
                                  float& outL, float& outR) noexcept
        {
            outL = 0.0f;
            outR = 0.0f;

            if (snap == nullptr || snap->nodes.empty() || snap->sampleData == nullptr || baseDt <= 0.0)
                return;

            const auto& sd = *snap->sampleData;
            if (sd.numSamples < 16 || sd.ch0.empty())
                return;

            if (snap->generation != lastSnapGen)
            {
                lastSnapGen = snap->generation;
                hasInit = false;
                for (int s = 0; s < 2; ++s)
                {
                    banks[s].killAll();
                    banks[s].nodeIdx = -1;
                    banks[s].gridCounter = 0.0;
                }
            }

            smoothPos.setTargetValue (std::clamp (pos01, 0.0f, 1.0f));
            const float curPos = smoothPos.getNextValue();

            if (! hasInit || --ctrlCounter <= 0)
            {
                updateControl (snap, curPos, baseDt);
                ctrlCounter = kCtrlInterval;
            }

            const float* c0 = sd.ch0.data();
            const float* c1 = (sd.numChannels > 1 && (int) sd.ch1.size() >= sd.numSamples) ? sd.ch1.data() : nullptr;
            const int nSamples = sd.numSamples;
            const double srcRate = sd.sampleRate > 0.0 ? sd.sampleRate : 44100.0;

            float accL = 0.0f, accR = 0.0f;

            for (int s = 0; s < 2; ++s)
            {
                GrainBank& bank = banks[s];
                if (bank.nodeIdx < 0 || bank.nodeIdx >= (int) snap->nodes.size() || bank.weight <= 1.0e-4f)
                    continue;

                const BakedKloudNode& bn = snap->nodes[(size_t) bank.nodeIdx];

                bank.gridCounter -= 1.0;
                if (bank.gridCounter <= 0.0)
                {
                    spawnGrainInSlice (bank, bn, nSamples, srcRate, baseDt);
                    bank.gridCounter += bank.spawnInterval;
                    if (bank.gridCounter < 1.0)
                        bank.gridCounter = 1.0;
                }

                float bL = 0.0f, bR = 0.0f;
                const double minSamp = (double) bn.start01 * (double) (nSamples - 1);
                const double maxSamp = std::max (minSamp + 2.0, (double) bn.end01 * (double) (nSamples - 1) - 1.0e-3);

                const float noiseAmt = std::clamp (bn.noise, 0.0f, 1.0f);
                const double jitterSpan = (double) (noiseAmt * noiseAmt) * 18.0;

                for (int g = 0; g < kGrainsPerNode; ++g)
                {
                    MicroGrain& gr = bank.grains[(size_t) g];
                    if (! gr.active)
                        continue;

                    double readPos = gr.pos;
                    if (jitterSpan > 0.001)
                        readPos = std::clamp (readPos + (double) (rand01() * 2.0f - 1.0f) * jitterSpan, minSamp, maxSamp);

                    const int i0 = std::clamp ((int) readPos, 0, nSamples - 2);
                    const float fr = (float) (readPos - (double) i0);
                    const int i1 = i0 + 1;

                    const float aL = c0[i0];
                    const float sL = aL + (c0[i1] - aL) * fr;
                    float sR = sL;
                    if (c1 != nullptr)
                    {
                        const float aR = c1[i0];
                        sR = aR + (c1[i1] - aR) * fr;
                    }

                    const float wp = gr.phase * (float) kWindowSize;
                    const int wi = std::clamp ((int) wp, 0, kWindowSize - 1);
                    const float win = tables->winHann[wi] + (tables->winHann[wi + 1] - tables->winHann[wi]) * (wp - (float) wi);

                    bL += sL * win * gr.gl;
                    bR += sR * win * gr.gr;

                    gr.pos += gr.inc;
                    if (gr.pos >= maxSamp)
                    {
                        gr.pos = std::max (minSamp, 2.0 * maxSamp - gr.pos);
                        gr.inc = -gr.inc;
                    }
                    else if (gr.pos <= minSamp)
                    {
                        gr.pos = std::min (maxSamp, 2.0 * minSamp - gr.pos);
                        gr.inc = -gr.inc;
                    }

                    gr.phase += gr.phaseInc;
                    if (gr.phase >= 1.0f)
                    {
                        gr.active = false;
                        --bank.activeCount;
                    }
                }

                bL *= bank.normGain;
                bR *= bank.normGain;

                if (bn.detail < 0.995f)
                {
                    bL = detailFilterL[s].processSample (0, bL);
                    bR = detailFilterR[s].processSample (0, bR);
                }

                if (noiseAmt > 0.005f)
                {
                    const float excitL = bL * (0.45f + 0.55f * (rand01() * 2.0f - 1.0f))
                                       + (rand01() * 2.0f - 1.0f) * 0.14f * std::abs (bL);
                    const float excitR = bR * (0.45f + 0.55f * (rand01() * 2.0f - 1.0f))
                                       + (rand01() * 2.0f - 1.0f) * 0.14f * std::abs (bR);

                    const float resL = tunedNoiseFilterL[s].processSample (0, excitL) * 2.8f;
                    const float resR = tunedNoiseFilterR[s].processSample (0, excitR) * 2.8f;

                    const float dryW = std::cos (noiseAmt * 1.5707963f);
                    const float wetW = std::sin (noiseAmt * 1.5707963f);
                    bL = bL * dryW + resL * wetW;
                    bR = bR * dryW + resR * wetW;
                }

                const float nodeGain = bank.weight * bn.level;
                accL += bL * nodeGain * bn.panL;
                accR += bR * nodeGain * bn.panR;
            }

            outL = accL;
            outR = accR;
        }
    private:
        struct MicroGrain
        {
            bool   active = false;
            double pos = 0.0;
            double inc = 1.0;
            float  phase = 0.0f;
            float  phaseInc = 0.0f;
            float  gl = 1.0f;
            float  gr = 1.0f;
        };

        struct GrainBank
        {
            int nodeIdx = -1;
            float weight = 0.0f;
            float normGain = 1.0f;
            double spawnInterval = 2000.0;
            double gridCounter = 0.0;
            int activeCount = 0;
            std::array<MicroGrain, kGrainsPerNode> grains {};

            void killAll() noexcept
            {
                for (auto& g : grains)
                    g.active = false;
                activeCount = 0;
            }
        };

        float rand01() noexcept
        {
            rng ^= rng << 13;
            rng ^= rng >> 17;
            rng ^= rng << 5;
            return (float) (rng >> 8) * (1.0f / 16777216.0f);
        }

        void spawnGrainInSlice (GrainBank& bank, const BakedKloudNode& bn,
                                int nSamples, double srcRate, double baseDt) noexcept
        {
            if (bank.activeCount >= kGrainsPerNode)
                return;

            int slot = -1;
            for (int i = 0; i < kGrainsPerNode; ++i)
            {
                if (! bank.grains[(size_t) i].active)
                {
                    slot = i;
                    break;
                }
            }
            if (slot < 0)
                return;

            MicroGrain& gr = bank.grains[(size_t) slot];

            const double minSamp = (double) bn.start01 * (double) (nSamples - 1);
            const double maxSamp = std::max (minSamp + 2.0, (double) bn.end01 * (double) (nSamples - 1) - 1.0e-3);
            const double span = maxSamp - minSamp;

            const double center = minSamp + span * 0.25;
            const double offset = (double) rand01() * span * std::clamp ((double) bn.spray, 0.05, 1.0);
            gr.pos = std::clamp (center + offset, minSamp, maxSamp);

            const double noteRatio = (baseDt * sr) / (double) kC4Hz;
            const double totalRatio = std::clamp (noteRatio * (double) bn.pitchRatio, 0.0625, 16.0);
            gr.inc = totalRatio * (srcRate / sr);

            const double sizeSamples = std::max (32.0, (double) bn.sizeMs * 0.001 * sr);
            gr.phase = 0.0f;
            gr.phaseInc = (float) (1.0 / sizeSamples);

            const float pan = (rand01() * 2.0f - 1.0f) * std::clamp (bn.spread, 0.0f, 1.0f);
            const int pi = std::clamp ((int) ((pan * 0.5f + 0.5f) * (float) (kPanSteps - 1) + 0.5f), 0, kPanSteps - 1);
            gr.gl = tables->panL[pi];
            gr.gr = tables->panR[pi];

            gr.active = true;
            ++bank.activeCount;
        }

        void updateControl (const KloudsSnapshot* snap, float pos01, double baseDt) noexcept
        {
            const auto& nodes = snap->nodes;
            const int count = (int) nodes.size();

            int idxA = 0, idxB = 0;
            float t = 0.0f;

            if (count == 1 || pos01 <= nodes[0].timelinePos)
            {
                idxA = idxB = 0;
                t = 0.0f;
            }
            else if (pos01 >= nodes[(size_t) (count - 1)].timelinePos)
            {
                idxA = idxB = count - 1;
                t = 0.0f;
            }
            else
            {
                for (int i = 0; i < count - 1; ++i)
                {
                    if (pos01 >= nodes[(size_t) i].timelinePos && pos01 <= nodes[(size_t) (i + 1)].timelinePos)
                    {
                        idxA = i;
                        idxB = i + 1;
                        const float span = std::max (1.0e-5f, nodes[(size_t) idxB].timelinePos - nodes[(size_t) idxA].timelinePos);
                        t = std::clamp ((pos01 - nodes[(size_t) idxA].timelinePos) / span, 0.0f, 1.0f);
                        break;
                    }
                }
            }

            const int targetIdx[2] = { idxA, (idxB != idxA) ? idxB : -1 };
            const float targetW[2] = { (idxA == idxB) ? 1.0f : std::cos (t * 1.5707963f),
                                       (idxA == idxB) ? 0.0f : std::sin (t * 1.5707963f) };

            for (int s = 0; s < 2; ++s)
            {
                GrainBank& bank = banks[s];
                if (bank.nodeIdx != targetIdx[s])
                {
                    bank.nodeIdx = targetIdx[s];
                    bank.killAll();
                    bank.gridCounter = 0.0;
                    cachedDetail[s] = -1.0f;
                    cachedPitchHz[s] = -1.0f;
                }

                bank.weight = targetW[s];
                if (bank.nodeIdx < 0 || bank.nodeIdx >= count)
                    continue;

                const BakedKloudNode& bn = nodes[(size_t) bank.nodeIdx];
                const double dens = std::clamp ((double) bn.densityHz, 1.0, 80.0);
                bank.spawnInterval = sr / dens;

                const double overlap = std::min ((double) kGrainsPerNode, dens * (double) bn.sizeMs * 0.001);
                bank.normGain = (float) (1.35 / std::sqrt (std::max (1.0, overlap)));

                if (std::abs (bn.detail - cachedDetail[s]) > 0.005f)
                {
                    cachedDetail[s] = bn.detail;
                    const float cutoff = 180.0f * std::pow (18000.0f / 180.0f, std::clamp (bn.detail, 0.0f, 1.0f));
                    detailFilterL[s].setCutoffFrequency (cutoff);
                    detailFilterR[s].setCutoffFrequency (cutoff);
                    detailFilterL[s].setResonance (0.75f);
                    detailFilterR[s].setResonance (0.75f);
                }

                const float targetHz = std::clamp ((float) (baseDt * sr) * bn.pitchRatio, 40.0f, (float) (sr * 0.42));
                if (std::abs (targetHz - cachedPitchHz[s]) > 1.0f)
                {
                    cachedPitchHz[s] = targetHz;
                    tunedNoiseFilterL[s].setCutoffFrequency (targetHz);
                    tunedNoiseFilterR[s].setCutoffFrequency (targetHz);
                    tunedNoiseFilterL[s].setResonance (6.5f);
                    tunedNoiseFilterR[s].setResonance (6.5f);
                }
            }

            hasInit = true;
        }

        const KloudsTables* tables = nullptr;
        double sr = 44100.0;
        uint64_t lastSnapGen = 0;
        int ctrlCounter = 0;
        bool hasInit = false;
        uint32_t rng = 1u;

        juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothPos;
        std::array<GrainBank, 2> banks {};

        std::array<juce::dsp::StateVariableTPTFilter<float>, 2> detailFilterL {};
        std::array<juce::dsp::StateVariableTPTFilter<float>, 2> detailFilterR {};
        std::array<juce::dsp::StateVariableTPTFilter<float>, 2> tunedNoiseFilterL {};
        std::array<juce::dsp::StateVariableTPTFilter<float>, 2> tunedNoiseFilterR {};
        std::array<float, 2> cachedDetail { -1.0f, -1.0f };
        std::array<float, 2> cachedPitchHz { -1.0f, -1.0f };
    };
}


