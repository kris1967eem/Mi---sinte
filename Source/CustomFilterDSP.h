#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
#include <array>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

namespace custom_filter
{
    inline constexpr int kTableSize = 2048;
    inline constexpr int kNumBands  = 8;

    class CustomFilterStore
    {
    public:
        CustomFilterStore() { resetToDefault(); }

        void resetToDefault()
        {
            const juce::SpinLock::ScopedLockType sl (lock);
            tables[0].fill (0.0f);
            tables[1].fill (0.0f);
            version.fetch_add (1, std::memory_order_release);
        }

        void resetSlot (int slot)
        {
            const int s = std::clamp (slot, 0, 1);
            const juce::SpinLock::ScopedLockType sl (lock);
            tables[(size_t) s].fill (0.0f);
            version.fetch_add (1, std::memory_order_release);
        }

        void setSample (int slot, int idx, float db) noexcept
        {
            if (slot < 0 || slot > 1 || idx < 0 || idx >= kTableSize) return;
            tables[(size_t) slot][(size_t) idx] = std::clamp (db, -24.0f, 24.0f);
        }

        void notifyChanged() noexcept { version.fetch_add (1, std::memory_order_release); }
        uint32_t getVersion() const noexcept { return version.load (std::memory_order_acquire); }

        void copySlot (int slot, std::array<float, kTableSize>& dst) const noexcept
        {
            const juce::SpinLock::ScopedLockType sl (lock);
            dst = tables[(size_t) std::clamp (slot, 0, 1)];
        }

        void applyTool (int slot, int toolId)
        {
            const int s = std::clamp (slot, 0, 1);
            const juce::SpinLock::ScopedLockType sl (lock);
            auto& t = tables[(size_t) s];

            if (toolId == 0)
            {
                t.fill (0.0f);
            }
            else if (toolId == 1)
            {
                auto tmp = t;
                for (int pass = 0; pass < 4; ++pass)
                {
                    for (int i = 1; i < kTableSize - 1; ++i)
                        t[(size_t) i] = 0.25f * tmp[(size_t) (i - 1)] + 0.5f * tmp[(size_t) i] + 0.25f * tmp[(size_t) (i + 1)];
                    tmp = t;
                }
            }
            else if (toolId == 2)
            {
                for (int i = 0; i < kTableSize / 2; ++i)
                    t[(size_t) (kTableSize - 1 - i)] = t[(size_t) i];
            }
            else if (toolId == 3)
            {
                for (auto& v : t) v = -v;
            }
            else if (toolId == 4)
            {
                float mx = 0.001f;
                for (float v : t) mx = std::max (mx, std::abs (v));
                const float scale = 18.0f / mx;
                for (auto& v : t) v = std::clamp (v * scale, -24.0f, 24.0f);
            }
            else if (toolId == 5)
            {
                for (int i = 0; i < kTableSize; ++i)
                    t[(size_t) i] = 14.0f * std::cos (6.2831853f * 6.0f * (float) i / (float) kTableSize);
            }
            else if (toolId == 6)
            {
                static constexpr float centers[4] = { 0.28f, 0.45f, 0.68f, 0.82f };
                for (int i = 0; i < kTableSize; ++i)
                {
                    const float x = (float) i / (float) kTableSize;
                    float sum = -8.0f;
                    for (float c : centers)
                    {
                        const float d = (x - c) / 0.035f;
                        sum += 22.0f * std::exp (-0.5f * d * d);
                    }
                    t[(size_t) i] = std::clamp (sum, -24.0f, 24.0f);
                }
            }
            else if (toolId == 7)
            {
                for (int i = 0; i < kTableSize; ++i)
                {
                    const int step = (i * 6) / kTableSize;
                    t[(size_t) i] = (step % 2 == 0) ? 12.0f : -14.0f;
                }
            }
            version.fetch_add (1, std::memory_order_release);
        }

        bool loadWavCycle (int slot, const juce::File& file)
        {
            juce::AudioFormatManager fm;
            fm.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (file));
            if (r == nullptr || r->lengthInSamples < 4) return false;

            const int len = (int) juce::jmin<juce::int64> (r->lengthInSamples, 65536);
            juce::AudioBuffer<float> buf (1, len);
            r->read (&buf, 0, len, 0, true, false);
            const float* src = buf.getReadPointer (0);

            float peak = 0.0001f;
            for (int i = 0; i < len; ++i) peak = std::max (peak, std::abs (src[i]));

            const int s = std::clamp (slot, 0, 1);
            const juce::SpinLock::ScopedLockType sl (lock);
            for (int i = 0; i < kTableSize; ++i)
            {
                const double pos = (double) i * (double) (len - 1) / (double) (kTableSize - 1);
                const int i0 = (int) pos;
                const int i1 = std::min (i0 + 1, len - 1);
                const float fr = (float) (pos - (double) i0);
                const float v = (src[i0] + (src[i1] - src[i0]) * fr) / peak;
                tables[(size_t) s][(size_t) i] = std::clamp (v * 18.0f, -24.0f, 24.0f);
            }
            version.fetch_add (1, std::memory_order_release);
            return true;
        }

        static juce::File getPresetsDirectory()
        {
            auto dir = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                           .getChildFile ("DIFFRAKT").getChildFile ("CustomFilters");
            if (! dir.exists()) dir.createDirectory();
            return dir;
        }

        bool savePreset (int slot, const juce::File& file) const
        {
            std::array<float, kTableSize> copy;
            copySlot (slot, copy);
            juce::MemoryBlock mb (copy.data(), sizeof (float) * kTableSize);
            return file.replaceWithData (mb.getData(), mb.getSize());
        }

        bool loadPreset (int slot, const juce::File& file)
        {
            juce::MemoryBlock mb;
            if (! file.loadFileAsData (mb) || mb.getSize() < sizeof (float) * kTableSize)
                return false;
            const auto* src = static_cast<const float*> (mb.getData());
            const int s = std::clamp (slot, 0, 1);
            const juce::SpinLock::ScopedLockType sl (lock);
            for (int i = 0; i < kTableSize; ++i)
                tables[(size_t) s][(size_t) i] = std::clamp (src[i], -24.0f, 24.0f);
            version.fetch_add (1, std::memory_order_release);
            return true;
        }

        juce::String serialiseBothSlots() const
        {
            const juce::SpinLock::ScopedLockType sl (lock);
            juce::MemoryBlock mb (sizeof (float) * kTableSize * 2);
            std::memcpy (mb.getData(), tables[0].data(), sizeof (float) * kTableSize);
            std::memcpy (static_cast<char*> (mb.getData()) + sizeof (float) * kTableSize,
                         tables[1].data(), sizeof (float) * kTableSize);
            return mb.toBase64Encoding();
        }

        void deserialiseBothSlots (const juce::String& b64)
        {
            juce::MemoryBlock mb;
            if (! mb.fromBase64Encoding (b64) || mb.getSize() < sizeof (float) * kTableSize * 2)
                return;
            const auto* src = static_cast<const float*> (mb.getData());
            const juce::SpinLock::ScopedLockType sl (lock);
            std::memcpy (tables[0].data(), src, sizeof (float) * kTableSize);
            std::memcpy (tables[1].data(), src + kTableSize, sizeof (float) * kTableSize);
            version.fetch_add (1, std::memory_order_release);
        }

    private:
        mutable juce::SpinLock lock;
        std::array<std::array<float, kTableSize>, 2> tables {};
        std::atomic<uint32_t> version { 1 };
    };

    class CustomFilterDSP
    {
    public:
        void prepare (double sr) noexcept
        {
            sampleRate = (sr > 1000.0 ? sr : 44100.0);
            coeffSmooth = 1.0 - std::exp (-1.0 / (0.0025 * sampleRate));
            reset();
            dirty = true;
        }

        void reset() noexcept
        {
            for (auto& s : states) s = {};
            lpState = {};
            fbL = fbR = 0.0;
            needsSnap = true;
            dirty = true;
        }

        void setStore (const CustomFilterStore* s) noexcept
        {
            if (store != s) { store = s; cachedVersion = 0; dirty = true; }
        }

        void setControls (double cutoffHz, double resonance01, double morph01) noexcept
        {
            const double fc = std::clamp (cutoffHz, 20.0, 0.45 * sampleRate);
            const double r  = std::clamp (resonance01, 0.0, 1.0);
            const double m  = std::clamp (morph01, 0.0, 1.0);
            if (std::abs (fc - cutoffHzCurrent) > 0.25
                || std::abs (r - resonanceCurrent) > 1.0e-4
                || std::abs (m - morphCurrent) > 1.0e-4)
            {
                cutoffHzCurrent  = fc;
                resonanceCurrent = r;
                morphCurrent     = m;
                dirty = true;
            }
        }

        void setPoint (int, double, double, bool) noexcept {}

        void update() noexcept
        {
            if (store != nullptr)
            {
                const uint32_t v = store->getVersion();
                if (v != cachedVersion)
                {
                    store->copySlot (0, tableA);
                    store->copySlot (1, tableB);
                    cachedVersion = v;
                    dirty = true;
                }
            }
            if (! dirty) return;

            constexpr double kTwoPi = 6.28318530718;
            const double cutoffRatio = cutoffHzCurrent / 20000.0;
            const double qBand = 2.2 + 6.5 * resonanceCurrent;

            for (int b = 0; b < kNumBands; ++b)
            {
                const double normX = ((double) b + 0.5) / (double) kNumBands;
                const double idxF = normX * (double) (kTableSize - 1);
                const int i0 = std::clamp ((int) idxF, 0, kTableSize - 1);
                const int i1 = std::min (i0 + 1, kTableSize - 1);
                const double fr = idxF - (double) i0;

                const double gA = (double) tableA[(size_t) i0] + ((double) tableA[(size_t) i1] - (double) tableA[(size_t) i0]) * fr;
                const double gB = (double) tableB[(size_t) i0] + ((double) tableB[(size_t) i1] - (double) tableB[(size_t) i0]) * fr;
                const double gainDb = gA + (gB - gA) * morphCurrent;

                const double fBase = 20.0 * std::pow (1000.0, normX);
                const double f = std::clamp (fBase * cutoffRatio, 20.0, 0.45 * sampleRate);
                const double A = std::pow (10.0, gainDb / 40.0);
                const double w = kTwoPi * f / sampleRate;
                const double sn = std::sin (w), cs = std::cos (w);
                const double alpha = sn / (2.0 * qBand);
                const double a0 = 1.0 + alpha / A;

                auto& c = targetCoeffs[(size_t) b];
                c.b0 = (1.0 + alpha * A) / a0;
                c.b1 = (-2.0 * cs) / a0;
                c.b2 = (1.0 - alpha * A) / a0;
                c.a1 = (-2.0 * cs) / a0;
                c.a2 = (1.0 - alpha / A) / a0;
            }

            const double w = kTwoPi * std::clamp (cutoffHzCurrent, 20.0, 0.45 * sampleRate) / sampleRate;
            const double cs = std::cos (w), sn = std::sin (w);
            const double qLp = 0.70710678 * std::pow (9.0, std::pow (resonanceCurrent, 1.15));
            const double alpha = sn / (2.0 * qLp);
            const double a0 = 1.0 + alpha;
            targetLpCoeffs.b0 = ((1.0 - cs) * 0.5) / a0;
            targetLpCoeffs.b1 = (1.0 - cs) / a0;
            targetLpCoeffs.b2 = targetLpCoeffs.b0;
            targetLpCoeffs.a1 = (-2.0 * cs) / a0;
            targetLpCoeffs.a2 = (1.0 - alpha) / a0;

            if (needsSnap)
            {
                currentCoeffs = targetCoeffs;
                currentLpCoeffs = targetLpCoeffs;
                needsSnap = false;
            }
            dirty = false;
        }

        inline void process (double inL, double inR, float& outL, float& outR) noexcept
        {
            update();
            const double fbAmt = 0.16 * resonanceCurrent * resonanceCurrent;
            double l = inL - fbAmt * std::tanh (fbL);
            double r = inR - fbAmt * std::tanh (fbR);

            for (int b = 0; b < kNumBands; ++b)
            {
                auto& c = currentCoeffs[(size_t) b];
                const auto& t = targetCoeffs[(size_t) b];
                c.b0 += (t.b0 - c.b0) * coeffSmooth;
                c.b1 += (t.b1 - c.b1) * coeffSmooth;
                c.b2 += (t.b2 - c.b2) * coeffSmooth;
                c.a1 += (t.a1 - c.a1) * coeffSmooth;
                c.a2 += (t.a2 - c.a2) * coeffSmooth;

                auto& s = states[(size_t) b];
                const double yl = c.b0 * l + s.z1L;
                s.z1L = c.b1 * l - c.a1 * yl + s.z2L;
                s.z2L = c.b2 * l - c.a2 * yl;
                const double yr = c.b0 * r + s.z1R;
                s.z1R = c.b1 * r - c.a1 * yr + s.z2R;
                s.z2R = c.b2 * r - c.a2 * yr;
                l = yl; r = yr;
            }

            auto& lp = currentLpCoeffs;
            lp.b0 += (targetLpCoeffs.b0 - lp.b0) * coeffSmooth;
            lp.b1 += (targetLpCoeffs.b1 - lp.b1) * coeffSmooth;
            lp.b2 += (targetLpCoeffs.b2 - lp.b2) * coeffSmooth;
            lp.a1 += (targetLpCoeffs.a1 - lp.a1) * coeffSmooth;
            lp.a2 += (targetLpCoeffs.a2 - lp.a2) * coeffSmooth;

            const double yl = lp.b0 * l + lpState.z1L;
            lpState.z1L = lp.b1 * l - lp.a1 * yl + lpState.z2L;
            lpState.z2L = lp.b2 * l - lp.a2 * yl;
            const double yr = lp.b0 * r + lpState.z1R;
            lpState.z1R = lp.b1 * r - lp.a1 * yr + lpState.z2R;
            lpState.z2R = lp.b2 * r - lp.a2 * yr;

            fbL = yl;
            fbR = yr;
            outL = (float) yl;
            outR = (float) yr;
        }

    private:
        struct Coeff { double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0; };
        struct State { double z1L = 0.0, z2L = 0.0, z1R = 0.0, z2R = 0.0; };

        const CustomFilterStore* store = nullptr;
        uint32_t cachedVersion = 0;
        std::array<float, kTableSize> tableA {};
        std::array<float, kTableSize> tableB {};

        double sampleRate = 44100.0;
        double cutoffHzCurrent = 20000.0, resonanceCurrent = 0.1, morphCurrent = 0.0;
        double coeffSmooth = 0.01, fbL = 0.0, fbR = 0.0;
        bool dirty = true, needsSnap = true;

        std::array<Coeff, kNumBands> coeffs_unused {};
        std::array<Coeff, kNumBands> targetCoeffs {};
        std::array<Coeff, kNumBands> currentCoeffs {};
        std::array<State, kNumBands> states {};
        Coeff targetLpCoeffs {}, currentLpCoeffs {};
        State lpState {};
    };
}
