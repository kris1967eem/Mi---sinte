#pragma once
#include <array>
#include <algorithm>
#include <cmath>

// Fixed-size, allocation-free custom filter: editable peaking nodes followed by a
// resonant low-pass stage. Frequencies are logarithmic (20 Hz..20 kHz).
class CustomFilterDSP
{
public:
    static constexpr int kPoints = 8;

    void prepare (double sr) noexcept
    {
        sampleRate = (sr > 1000.0 ? sr : 44100.0);
        smoothing = 1.0 - std::exp (-1.0 / (0.010 * sampleRate));
        reset();
        dirty = true;
    }

    void reset() noexcept
    {
        for (auto& s : states) s = {};
        for (auto& c : currentCoeffs) c = {};
        cutoffState = {};
        currentCutoffCoeffs = {};
    }

    void setControls (double cutoffHz, double resonance01) noexcept
    {
        const double fc = std::clamp (cutoffHz, 20.0, 0.45 * sampleRate);
        const double r = std::clamp (resonance01, 0.0, 1.0);
        if (std::abs (fc - cutoffHzCurrent) > 0.1 || std::abs (r - resonanceCurrent) > 1.0e-5)
        {
            cutoffHzCurrent = fc;
            resonanceCurrent = r;
            dirty = true;
        }
    }

    void setPoint (int index, double normalizedFrequency, double gainDb, bool enabled) noexcept
    {
        if (index < 0 || index >= kPoints) return;
        const double x = std::clamp (normalizedFrequency, 0.0, 1.0);
        const double g = std::clamp (gainDb, -18.0, 18.0);
        if (std::abs (x - points[(size_t) index].x) > 1.0e-5 || std::abs (g - points[(size_t) index].gain) > 1.0e-4 || enabled != points[(size_t) index].enabled)
        {
            points[(size_t) index] = { x, g, enabled };
            dirty = true;
        }
    }

    void update() noexcept
    {
        if (! dirty) return;
        // Sort by frequency without allocation. Equal/near-equal nodes remain stable.
        auto sorted = points;
        // Bounded insertion sort: exactly eight elements, no heap allocation on the audio thread.
        for (int i = 1; i < kPoints; ++i)
        {
            const auto value = sorted[(size_t) i];
            int j = i - 1;
            while (j >= 0 && sorted[(size_t) j].x > value.x)
            {
                sorted[(size_t) (j + 1)] = sorted[(size_t) j];
                --j;
            }
            sorted[(size_t) (j + 1)] = value;
        }
        for (int i = 0; i < kPoints; ++i)
        {
            // CUTOFF moves the complete user-drawn response along the log-frequency axis.
            const double f = (20.0 * std::pow (1000.0, sorted[(size_t) i].x))
                           * (cutoffHzCurrent / 20000.0);
            const double gain = sorted[(size_t) i].gain;
            auto& c = coeffs[(size_t) i];
            if (! sorted[(size_t) i].enabled || std::abs (gain) < 0.015)
            {
                c = { 1.0, 0.0, 0.0, 0.0, 0.0 };
                continue;
            }
            const double q = 1.8 + 10.2 * resonanceCurrent;
            const double A = std::pow (10.0, gain / 40.0);
            const double w = 2.0 * 3.14159265358979323846 * std::clamp (f, 20.0, 0.45 * sampleRate) / sampleRate;
            const double sn = std::sin (w), cs = std::cos (w);
            const double alpha = sn / (2.0 * q);
            const double a0 = 1.0 + alpha / A;
            c.b0 = (1.0 + alpha * A) / a0;
            c.b1 = (-2.0 * cs) / a0;
            c.b2 = (1.0 - alpha * A) / a0;
            c.a1 = (-2.0 * cs) / a0;
            c.a2 = (1.0 - alpha / A) / a0;
        }

        // The Custom curve is hosted inside a real resonant low-pass stage:
        // CUTOFF and RESO therefore remain functional even with a flat curve.
        const double w = 2.0 * 3.14159265358979323846 * std::clamp (cutoffHzCurrent, 20.0, 0.45 * sampleRate) / sampleRate;
        const double cs = std::cos (w), sn = std::sin (w);
        const double q = 0.7071067811865476 * std::pow (12.0 / 0.7071067811865476, std::pow (resonanceCurrent, 1.12));
        const double alpha = sn / (2.0 * q);
        const double a0 = 1.0 + alpha;
        cutoffCoeffs.b0 = ((1.0 - cs) * 0.5) / a0;
        cutoffCoeffs.b1 = (1.0 - cs) / a0;
        cutoffCoeffs.b2 = cutoffCoeffs.b0;
        cutoffCoeffs.a1 = (-2.0 * cs) / a0;
        cutoffCoeffs.a2 = (1.0 - alpha) / a0;
        dirty = false;
    }

    void process (double inL, double inR, float& outL, float& outR) noexcept
    {
        update();
        double l = inL, r = inR;
        for (int i = 0; i < kPoints; ++i)
        {
            auto& c = currentCoeffs[(size_t) i];
            const auto& target = coeffs[(size_t) i];
            c.b0 += (target.b0 - c.b0) * smoothing;
            c.b1 += (target.b1 - c.b1) * smoothing;
            c.b2 += (target.b2 - c.b2) * smoothing;
            c.a1 += (target.a1 - c.a1) * smoothing;
            c.a2 += (target.a2 - c.a2) * smoothing;
            auto& s = states[(size_t) i];
            const double yl = c.b0 * l + s.z1L;
            s.z1L = c.b1 * l - c.a1 * yl + s.z2L;
            s.z2L = c.b2 * l - c.a2 * yl;
            const double yr = c.b0 * r + s.z1R;
            s.z1R = c.b1 * r - c.a1 * yr + s.z2R;
            s.z2R = c.b2 * r - c.a2 * yr;
            l = yl; r = yr;
        }

        auto& c = currentCutoffCoeffs;
        c.b0 += (cutoffCoeffs.b0 - c.b0) * smoothing;
        c.b1 += (cutoffCoeffs.b1 - c.b1) * smoothing;
        c.b2 += (cutoffCoeffs.b2 - c.b2) * smoothing;
        c.a1 += (cutoffCoeffs.a1 - c.a1) * smoothing;
        c.a2 += (cutoffCoeffs.a2 - c.a2) * smoothing;
        const double yl = c.b0 * l + cutoffState.z1L;
        cutoffState.z1L = c.b1 * l - c.a1 * yl + cutoffState.z2L;
        cutoffState.z2L = c.b2 * l - c.a2 * yl;
        const double yr = c.b0 * r + cutoffState.z1R;
        cutoffState.z1R = c.b1 * r - c.a1 * yr + cutoffState.z2R;
        cutoffState.z2R = c.b2 * r - c.a2 * yr;
        outL = (float) yl; outR = (float) yr;
    }

private:
    struct Point { double x = 0.0, gain = 0.0; bool enabled = false; };
    struct Coeff { double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0; };
    struct State { double z1L = 0.0, z2L = 0.0, z1R = 0.0, z2R = 0.0; };
    double sampleRate = 44100.0;
    std::array<Point, kPoints> points {{
        {0.0,0.0,false},{1.0/7.0,0.0,false},{2.0/7.0,0.0,false},{3.0/7.0,0.0,false},
        {4.0/7.0,0.0,false},{5.0/7.0,0.0,false},{6.0/7.0,0.0,false},{1.0,0.0,false}
    }};
    std::array<Coeff, kPoints> coeffs {};
    std::array<Coeff, kPoints> currentCoeffs {};
    Coeff cutoffCoeffs {};
    Coeff currentCutoffCoeffs {};
    State cutoffState {};
    double cutoffHzCurrent = 20000.0;
    double resonanceCurrent = 0.1;
    std::array<State, kPoints> states {};
    double smoothing = 0.002;
    bool dirty = true;
};
