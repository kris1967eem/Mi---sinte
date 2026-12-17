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


