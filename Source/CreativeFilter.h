#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>
#include "CustomFilterDSP.h"

class CreativeFilter
{
public:
    enum Mode
    {
        LP12 = 0, HP12, BP12, Notch,
        LP24, HP24, Acid,
        CombPlus, CombMinus, Formant, Phaser,
        Flanger, DjFilter, LoFiSH, Custom, Resonator,
        NumModes
    };

    void prepare (double sr)
    {
        if (sr > 0.0)
            sampleRate = sr;
        driveSmoothingCoeff = 1.0 - std::exp (-1.0 / (0.010 * sampleRate));

        if (combBufL.size() != kCombSize)
        {
            combBufL.assign (kCombSize, 0.0f);
            combBufR.assign (kCombSize, 0.0f);
        }
        customFilter.prepare (sampleRate);
        reset();
    }

    void reset() noexcept
    {
        for (auto& st : svf)
            st = SvfState();
        customFilter.reset();
        for (int i = 0; i < 6; ++i)
        {
            apStateL[i] = 0.0;
            apStateR[i] = 0.0;
        }
        acidSt[0] = acidSt[1] = acidSt[2] = acidSt[3] = 0.0;
        acidStR[0] = acidStR[1] = acidStR[2] = acidStR[3] = 0.0;
        shPhase = 0.0;
        shHoldL = shHoldR = 0.0;
        flangerPhase = 0.0;
        combDampL = combDampR = 0.0;

        if (combDirty)
        {
            std::fill (combBufL.begin(), combBufL.end(), 0.0f);
            std::fill (combBufR.begin(), combBufR.end(), 0.0f);
            combWrite = 0;
            combDirty = false;
        }
    }

    void setDrive (double driveDb) noexcept
    {
        const double db = std::clamp (driveDb, 0.0, 24.0);
        targetDriveGain = std::pow (10.0, db / 20.0);
    }

    void setParams (int mode, double fcHz, double reso01) noexcept
    {
        curMode = std::clamp (mode, 0, (int) Custom);
        curReso = std::clamp (reso01, 0.0, 1.0);
        curFc   = std::clamp (fcHz, 20.0, 0.45 * sampleRate);
        customFilter.setControls (curFc, curReso);

        // Musical resonance range: Q 0.707 .. 12.0. The exponential
        // taper gives useful movement through the full knob travel without
        // making the top end excessively abrupt.
        const double qMain = 0.7071067811865476
                           * std::pow (12.0 / 0.7071067811865476, std::pow (curReso, 1.12));
        const double k = 1.0 / qMain;

        switch (curMode)
        {
            case LP12:
            case HP12:
            case BP12:
            case Notch:
            case LP24:
            case HP24:
                setSvf (0, curFc, k);
                if (curMode == LP24 || curMode == HP24)
                    setSvf (1, curFc, std::max (0.6, std::sqrt (k)));
                break;

            case Acid:
            {
                const double g1 = std::tan (kPi * std::min (curFc, 0.43 * sampleRate) / sampleRate);
                acidG = g1 / (1.0 + g1);
                acidFb = curReso * 3.65;
                break;
            }

            case CombPlus:
            case CombMinus:
            {
                const double d = std::clamp (sampleRate / curFc, 2.0, (double) (kCombSize - 4));
                combDelay = d;
                // Feedback remains positive and bounded; Comb +/- polarity is applied
                // to the feed-forward tap in tickComb(), where it creates the actual comb response.
                combFb = 0.10 + 0.78 * curReso;
                break;
            }

            case Formant:
            {
                // Five-formant vocal tract. Cutoff sweeps smoothly through A-E-I-O-U.
                // Each vowel has five resonant peaks (F1..F5); RESO controls bandwidth.
                static constexpr double formants[5][5] = {
                    { 800.0, 1150.0, 2900.0, 3900.0, 4950.0 }, // A
                    { 400.0, 1700.0, 2600.0, 3200.0, 3600.0 }, // E
                    { 350.0, 2000.0, 2800.0, 3600.0, 4200.0 }, // I
                    { 450.0,  800.0, 2830.0, 3800.0, 4950.0 }, // O
                    { 325.0,  700.0, 2530.0, 3500.0, 4500.0 }  // U
                };
                const double position = std::clamp (std::log (curFc / 20.0) / kLog1000, 0.0, 1.0) * 4.0;
                const int vowel = std::min (3, (int) position);
                const double morph = position - (double) vowel;
                // Wider, more vocal formants; excessive Q made I/O/U lose
                // their upper formants and sound weak on pitched waveforms.
                const double q = 2.4 + curReso * 3.6;
                for (int band = 0; band < 5; ++band)
                {
                    const double f = formants[vowel][band]
                                   + (formants[vowel + 1][band] - formants[vowel][band]) * morph;
                    setSvf (band, f, 1.0 / q);
                }
                break;
            }

            case Resonator:
            {
                // Five parallel resonators tuned to the harmonic series.
                // The old in-between ratios sounded metallic and unpitched.
                static constexpr double ratios[5] = { 1.0, 2.0, 3.0, 4.0, 5.0 };
                // Independent resonant bands: a much wider useful Q range
                // makes the upper RESO travel audible on harmonic material.
                const double q = 2.2 + 22.0 * std::pow (curReso, 1.35);
                for (int band = 0; band < 5; ++band)
                    setSvf (band, std::min (0.45 * sampleRate, curFc * ratios[band]), 1.0 / q);
                break;
            }

            case Phaser:
            {
                const double g = std::tan (kPi * curFc / sampleRate);
                apG = g / (1.0 + g);
                combFb = 0.965 * std::pow (curReso, 1.45);
                break;
            }


            case Flanger:
            {
                const double norm = std::clamp (std::log (curFc / 20.0) / kLog1000, 0.0, 1.0);
                const double ms = 12.0 * std::pow (0.15 / 12.0, norm);
                flangerBaseDelay = std::clamp (ms * 0.001 * sampleRate, 2.0, (double) (kCombSize - 8));
                flangerDepth = std::min (0.0030 * sampleRate, flangerBaseDelay * 0.45);
                combDelay = flangerBaseDelay;
                combFb = 0.10 + 0.78 * curReso;
                break;
            }

            case DjFilter:
            {
                const double norm = std::clamp (std::log (curFc / 20.0) / kLog1000, 0.0, 1.0);
                djNorm = norm;
                if (norm < 0.48)
                {
                    const double t = norm / 0.48;
                    const double fc = 20.0 * std::pow (1000.0, t);
                    setSvf (0, fc, k);
                }
                else if (norm > 0.52)
                {
                    const double t = (norm - 0.52) / 0.48;
                    const double fc = 20.0 * std::pow (1000.0, t);
                    setSvf (0, fc, k);
                }
                break;
            }



            case LoFiSH:
            {
                const double srHold = std::clamp (curFc * 2.4, 45.0, sampleRate);
                // Low-pass before sample-rate reduction to limit harsh fold-back aliasing.
                setSvf (0, std::min (curFc, 0.45 * srHold), k);
                shInc = srHold / sampleRate;
                break;
            }

            default:
                break;
        }
    }

    void setCustomPoint (int index, double normalizedFrequency, double gainDb, bool enabled) noexcept
    {
        customFilter.setPoint (index, normalizedFrequency, gainDb, enabled);
    }

    inline void processStereo (double inL, double inR, float& outL, float& outR) noexcept
    {
        // Input saturation before the filter. A 10 ms control ramp avoids
        // zipper noise when DRIVE is automated; at 0 dB the signal is untouched.
        driveGain += (targetDriveGain - driveGain) * driveSmoothingCoeff;
        if (driveGain > 1.000001)
        {
            inL = std::tanh (inL * driveGain);
            inR = std::tanh (inR * driveGain);
        }

        switch (curMode)
        {
            case LP12:
                outL = (float) tickSvf (0, inL, 0, false);
                outR = (float) tickSvf (0, inR, 0, true);
                break;
            case HP12:
                outL = (float) tickSvf (0, inL, 1, false);
                outR = (float) tickSvf (0, inR, 1, true);
                break;
            case BP12:
                outL = (float) tickSvf (0, inL, 2, false);
                outR = (float) tickSvf (0, inR, 2, true);
                break;
            case Notch:
            {
                // RESO adds a positive, controllable band-pass peak at the notch centre.
                const double l = tickSvf (0, inL, 5, false);
                const double r = tickSvf (0, inR, 5, true);
                outL = (float) l;
                outR = (float) r;
                break;
            }

            case LP24:
            {
                const double l1 = tickSvf (0, inL, 0, false);
                const double r1 = tickSvf (0, inR, 0, true);
                outL = (float) tickSvf (1, l1, 0, false);
                outR = (float) tickSvf (1, r1, 0, true);
                break;
            }

            case HP24:
            {
                const double l1 = tickSvf (0, inL, 1, false);
                const double r1 = tickSvf (0, inR, 1, true);
                outL = (float) tickSvf (1, l1, 1, false);
                outR = (float) tickSvf (1, r1, 1, true);
                break;
            }

            case Acid:
                outL = (float) tickAcid (inL, acidSt);
                outR = (float) tickAcid (inR, acidStR);
                break;

            case CombPlus:
            case CombMinus:
                tickComb (inL, inR, outL, outR, false);
                break;

            case Formant:
            {
                static constexpr double gains[5] = { 1.00, 0.86, 0.66, 0.43, 0.28 };
                double vocalL = 0.0, vocalR = 0.0;
                for (int band = 0; band < 5; ++band)
                {
                    vocalL += gains[band] * tickSvf (band, inL, 2, false);
                    vocalR += gains[band] * tickSvf (band, inR, 2, true);
                }
                // Do not divide by the sum of all five band gains: most notes
                // excite only one or two formants, so that normalization caused
                // a 10 dB-class level loss, especially on I/O/U.
                const double wet = 0.78;
                // Narrower bands carry less broadband energy. Add a gentle
                // Q-dependent make-up gain so RESO changes character, not level.
                const double formantMakeup = 1.25 * std::pow ((2.4 + curReso * 3.6) / 2.4, 0.58);
                outL = (float) ((1.0 - wet) * inL + wet * vocalL * formantMakeup);
                outR = (float) ((1.0 - wet) * inR + wet * vocalR * formantMakeup);
                break;
            }

            case Resonator:
            {
                static constexpr double gains[5] = { 1.00, 0.72, 0.52, 0.38, 0.28 };
                double resonantL = 0.0, resonantR = 0.0;
                for (int band = 0; band < 5; ++band)
                {
                    resonantL += gains[band] * tickSvf (band, inL, 2, false);
                    resonantR += gains[band] * tickSvf (band, inR, 2, true);
                }
                // Normalize to the strongest individual partial, not the sum
                // of all partial weights. A resonator should retain level when
                // only one harmonic is strongly excited.
                const double wet = 0.68;
                const double resonatorMakeup = std::pow ((2.2 + curReso * 3.8) / 2.2, 0.20);
                outL = (float) ((1.0 - wet) * inL + wet * resonantL * resonatorMakeup);
                outR = (float) ((1.0 - wet) * inR + wet * resonantR * resonatorMakeup);
                break;
            }

            case Phaser:
            {
                double xL = inL - combFb * fastTanh (apStateL[5]);
                double xR = inR - combFb * fastTanh (apStateR[5]);
                for (int s = 0; s < 6; ++s)
                {
                    const double vL = (xL - apStateL[s]) * apG;
                    const double lpL = vL + apStateL[s];
                    apStateL[s] = lpL + vL;
                    xL = 2.0 * lpL - xL;

                    const double vR = (xR - apStateR[s]) * apG;
                    const double lpR = vR + apStateR[s];
                    apStateR[s] = lpR + vR;
                    xR = 2.0 * lpR - xR;
                }
                outL = (float) (0.55 * (inL + xL));
                outR = (float) (0.55 * (inR + xR));
                break;
            }

            case Flanger:
            {
                // A gentle internal sweep gives this mode real movement rather than
                // the static comb coloration of a fixed delay.
                flangerPhase += (2.0 * kPi * 0.18) / sampleRate;
                if (flangerPhase >= 2.0 * kPi)
                    flangerPhase -= 2.0 * kPi;
                combDelay = std::clamp (flangerBaseDelay + std::sin (flangerPhase) * flangerDepth,
                                        2.0, (double) (kCombSize - 4));
                tickComb (inL, inR, outL, outR, true);
                break;
            }

            case DjFilter:
                if (djNorm < 0.48)
                {
                    const double yL = tickSvf (0, inL, 0, false);
                    const double yR = tickSvf (0, inR, 0, true);
                    const double blend = std::clamp ((djNorm - 0.43) / 0.05, 0.0, 1.0);
                    outL = (float) (yL + (inL - yL) * blend);
                    outR = (float) (yR + (inR - yR) * blend);
                }
                else if (djNorm > 0.52)
                {
                    const double yL = tickSvf (0, inL, 1, false);
                    const double yR = tickSvf (0, inR, 1, true);
                    const double blend = std::clamp ((0.57 - djNorm) / 0.05, 0.0, 1.0);
                    outL = (float) (yL + (inL - yL) * blend);
                    outR = (float) (yR + (inR - yR) * blend);
                }
                else
                {
                    outL = (float) inL;
                    outR = (float) inR;
                }
                break;

            case LoFiSH:
            {
                // Anti-alias low-pass runs continuously before the sample-and-hold stage.
                const double preL = tickSvf (0, inL, 0, false);
                const double preR = tickSvf (0, inR, 0, true);
                shPhase += shInc;
                if (shPhase >= 1.0)
                {
                    shPhase -= std::floor (shPhase);
                    shHoldL = preL;
                    shHoldR = preR;
                }
                outL = (float) shHoldL;
                outR = (float) shHoldR;
                break;
            }

            case Custom:
                customFilter.process (inL, inR, outL, outR);
                break;

            default:
                outL = (float) inL;
                outR = (float) inR;
                break;
        }

        // A small, bounded make-up gain keeps the output level more consistent
        // across the filter bank as RESO increases. Formant and Resonator have
        // dedicated, frequency-aware compensation in their own mix stages.
        if (curMode != Formant && curMode != Resonator && curMode != Custom)
        {
            const float makeup = (float) (1.0 + 0.35 * curReso);
            outL *= makeup;
            outR *= makeup;
        }
    }

private:
    static constexpr int kCombSize = 4096;
    static constexpr int kCombMask = kCombSize - 1;
    static constexpr double kPi = 3.14159265358979323846;
    static constexpr double kLog1000 = 6.907755278982137;

    struct SvfState
    {
        double g = 0.0, h = 1.0, k = 1.0;
        double sL1 = 0.0, sL2 = 0.0, sR1 = 0.0, sR2 = 0.0;
    };

    static inline double fastTanh (double x) noexcept
    {
        const double c = std::clamp (x, -3.0, 3.0);
        const double c2 = c * c;
        return c * (27.0 + c2) / (27.0 + 9.0 * c2);
    }

    void setSvf (int idx, double fc, double k) noexcept
    {
        auto& s = svf[(size_t) idx];
        const double f = std::clamp (fc, 20.0, 0.45 * sampleRate);
        s.k = k;
        s.g = std::tan (kPi * f / sampleRate);
        s.h = 1.0 / (1.0 + s.g * (s.g + s.k));
    }

    inline double tickSvf (int idx, double x, int outKind, bool right) noexcept
    {
        auto& s = svf[(size_t) idx];
        double& st1 = right ? s.sR1 : s.sL1;
        double& st2 = right ? s.sR2 : s.sL2;

        const double hp = (x - (s.k + s.g) * st1 - st2) * s.h;
        const double bp = s.g * hp + st1;
        const double lp = s.g * bp + st2;
        st1 = s.g * hp + bp;
        st2 = s.g * bp + lp;

        switch (outKind)
        {
            case 0:  return lp;
            case 1:  return hp;
            case 2:  return s.k * bp;
            case 3:  return hp + lp;
            case 5:  return hp + lp + (10.0 * std::pow (curReso, 1.25)) * s.k * bp;
            default: return hp + lp - s.k * bp;
        }
    }

    inline double tickAcid (double x, double* st) noexcept
    {
        const double fb = acidFb * fastTanh (st[3] * 1.15);
        double u = fastTanh (x * (1.0 + 0.9 * curReso) - fb);
        for (int p = 0; p < 4; ++p)
        {
            const double v = (u - st[p]) * acidG;
            u = v + st[p];
            st[p] = u + v;
        }
        return u;
    }

    inline void tickComb (double inL, double inR, float& outL, float& outR, bool isFlanger) noexcept
    {
        if (combBufL.empty())
        {
            outL = (float) inL;
            outR = (float) inR;
            return;
        }

        combDirty = true;
        const int i0 = (int) combDelay;
        const float fr = (float) (combDelay - (double) i0);

        const int idxA = (combWrite - i0) & kCombMask;
        const int idxB = (combWrite - i0 - 1) & kCombMask;

        const double dL = (double) (combBufL[(size_t) idxA] + (combBufL[(size_t) idxB] - combBufL[(size_t) idxA]) * fr);
        const double dR = (double) (combBufR[(size_t) idxA] + (combBufR[(size_t) idxB] - combBufR[(size_t) idxA]) * fr);

        combDampL = 0.72 * dL + 0.28 * combDampL;
        combDampR = 0.72 * dR + 0.28 * combDampR;

        const double fbL = combFb * fastTanh (combDampL);
        const double fbR = combFb * fastTanh (combDampR);

        combBufL[(size_t) combWrite] = (float) fastTanh (inL + fbL);
        combBufR[(size_t) combWrite] = (float) fastTanh (inR + fbR);
        combWrite = (combWrite + 1) & kCombMask;

        if (isFlanger)
        {
            outL = (float) (0.5 * (inL + dL));
            outR = (float) (0.5 * (inR + dR));
        }
        else
        {
            const double polarity = (curMode == CombMinus) ? -1.0 : 1.0;
            outL = (float) (0.5 * (inL + polarity * dL));
            outR = (float) (0.5 * (inR + polarity * dR));
        }
    }

    double sampleRate = 44100.0;
    double driveGain = 1.0, targetDriveGain = 1.0, driveSmoothingCoeff = 0.002;
    int curMode = LP12;
    double curFc = 20000.0, curReso = 0.1;

    CustomFilterDSP customFilter;
    std::array<SvfState, 5> svf;
    double acidSt[4] {}, acidStR[4] {};
    double acidG = 0.2, acidFb = 0.0;
    double apStateL[6] {}, apStateR[6] {};
    double apG = 0.2, djNorm = 0.5;
    double shPhase = 0.0, shInc = 1.0, shHoldL = 0.0, shHoldR = 0.0;
    double flangerPhase = 0.0, flangerBaseDelay = 100.0, flangerDepth = 20.0;

    std::vector<float> combBufL, combBufR;
    int combWrite = 0;
    double combDelay = 100.0, combFb = 0.5, combDampL = 0.0, combDampR = 0.0;
    bool combDirty = false;
};
