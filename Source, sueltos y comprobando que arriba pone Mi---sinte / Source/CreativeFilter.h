#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

class CreativeFilter
{
public:
    enum Mode
    {
        LP12 = 0, HP12, BP12, Notch,
        LP24, HP24, Acid,
        CombPlus, CombMinus, Formant, Phaser,
        AllPass, Flanger, DjFilter, DualNotch,
        Modal, LoFiSH,
        NumModes
    };

    void prepare (double sr)
    {
        if (sr > 0.0)
            sampleRate = sr;

        if (combBufL.size() != kCombSize)
        {
            combBufL.assign (kCombSize, 0.0f);
            combBufR.assign (kCombSize, 0.0f);
        }
        reset();
    }

    void reset() noexcept
    {
        for (auto& st : svf)
            st = SvfState();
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

    void setParams (int mode, double fcHz, double reso01) noexcept
    {
        curMode = std::clamp (mode, 0, NumModes - 1);
        curReso = std::clamp (reso01, 0.0, 1.0);
        curFc   = std::clamp (fcHz, 20.0, 0.45 * sampleRate);

        const double k = 1.0 / (0.5 * std::pow (40.0, curReso));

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
                const double norm = std::clamp (std::log (curFc / 20.0) / kLog1000, 0.0, 1.0);
                static constexpr double f1Tbl[5] = { 300.0, 450.0,  730.0,  530.0,  270.0 };
                static constexpr double f2Tbl[5] = { 870.0, 800.0, 1090.0, 1840.0, 2290.0 };
                static constexpr double f3Tbl[5] = { 2240.0, 2830.0, 2440.0, 2480.0, 3010.0 };
                const double scaled = norm * 4.0;
                const int idx = std::min (3, (int) scaled);
                const double t = scaled - (double) idx;
                const double f1 = f1Tbl[idx] + (f1Tbl[idx + 1] - f1Tbl[idx]) * t;
                const double f2 = f2Tbl[idx] + (f2Tbl[idx + 1] - f2Tbl[idx]) * t;
                const double f3 = f3Tbl[idx] + (f3Tbl[idx + 1] - f3Tbl[idx]) * t;
                const double q = 1.0 / (3.2 + curReso * 12.0);
                setSvf (0, f1, q);
                setSvf (1, f2, q);
                setSvf (2, f3, q * 1.2);
                break;
            }

            case Phaser:
            {
                const double g = std::tan (kPi * curFc / sampleRate);
                apG = g / (1.0 + g);
                combFb = curReso * 0.86;
                break;
            }

            case AllPass:
            {
                const double kAp = 1.0 / (0.6 + curReso * 6.0);
                setSvf (0, curFc, kAp);
                setSvf (1, std::min (curFc * 1.25, 0.45 * sampleRate), kAp);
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

            case DualNotch:
            {
                const double kDn = 1.0 / (0.7 + curReso * 8.0);
                setSvf (0, std::max (20.0, curFc * 0.65), kDn);
                setSvf (1, std::min (0.45 * sampleRate, curFc * 1.55), kDn);
                break;
            }

            case Modal:
            {
                const double qm = 1.0 / (4.0 + curReso * 42.0);
                setSvf (0, curFc, qm);
                setSvf (1, std::min (0.45 * sampleRate, curFc * 1.5), qm);
                setSvf (2, std::min (0.45 * sampleRate, curFc * 2.0), qm * 1.2);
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

    inline void processStereo (double inL, double inR, float& outL, float& outR) noexcept
    {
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
                outL = (float) tickSvf (0, inL, 3, false);
                outR = (float) tickSvf (0, inR, 3, true);
                break;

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
                const double dry = 0.12 * (1.0 - 0.6 * curReso);
                const double yL = dry * inL + 0.90 * tickSvf (0, inL, 2, false) + 0.75 * tickSvf (1, inL, 2, false) + 0.45 * tickSvf (2, inL, 2, false);
                const double yR = dry * inR + 0.90 * tickSvf (0, inR, 2, true)  + 0.75 * tickSvf (1, inR, 2, true)  + 0.45 * tickSvf (2, inR, 2, true);
                outL = (float) (yL * 0.55);
                outR = (float) (yR * 0.55);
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

            case AllPass:
            {
                const double l1 = tickSvf (0, inL, 4, false);
                const double r1 = tickSvf (0, inR, 4, true);
                outL = (float) tickSvf (1, l1, 4, false);
                outR = (float) tickSvf (1, r1, 4, true);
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

            case DualNotch:
            {
                const double l1 = tickSvf (0, inL, 3, false);
                const double r1 = tickSvf (0, inR, 3, true);
                outL = (float) tickSvf (1, l1, 3, false);
                outR = (float) tickSvf (1, r1, 3, true);
                break;
            }

            case Modal:
            {
                const double dry = 0.25 * (1.0 - 0.85 * curReso);
                const double yL = dry * inL + 0.70 * tickSvf (0, inL, 2, false) + 0.50 * tickSvf (1, inL, 2, false) + 0.35 * tickSvf (2, inL, 2, false);
                const double yR = dry * inR + 0.70 * tickSvf (0, inR, 2, true)  + 0.50 * tickSvf (1, inR, 2, true)  + 0.35 * tickSvf (2, inR, 2, true);
                outL = (float) (yL * 0.6);
                outR = (float) (yR * 0.6);
                break;
            }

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

            default:
                outL = (float) inL;
                outR = (float) inR;
                break;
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
    int curMode = LP12;
    double curFc = 20000.0, curReso = 0.1;

    std::array<SvfState, 3> svf;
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
