#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
#include <juce_graphics/juce_graphics.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <vector>
#include "NoiseSamplerEngine.h"

#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
  #include <emmintrin.h>
  #define FRAKMENTS_USE_SSE2 1
#elif defined(__ARM_NEON) || defined(__aarch64__) || defined(_M_ARM64)
  #include <arm_neon.h>
  #define FRAKMENTS_USE_NEON 1
#endif

namespace frakments
{
  inline constexpr int   kAnalysisFftOrder = 12;
  inline constexpr int   kAnalysisFftSize  = 1 << kAnalysisFftOrder; // 4096 para color/brillo/flatness
  inline constexpr int   kPartialsFftOrder = 13;
  inline constexpr int   kPartialsFftSize  = 1 << kPartialsFftOrder; // 8192 (~5.4 Hz/bin) alta resolucion de parciales
  inline constexpr int   kFragRawLen       = 16384;                  // ~371 ms capturados por fragmento
  inline constexpr int   kMaxPartials      = 64;                     // Hasta 64 parciales estereo por grano
  inline constexpr int   kNoiseResonators  = 6;                      // Resonadores Cytomic SVF para ruido afinado
  inline constexpr int   kMaxCloudFrags    = 36;
  inline constexpr int   kMaxTimelineNodes = 24;
  inline constexpr int   kNumNoiseBands    = 16;
  inline constexpr int   kSubBlock         = 64;
  inline constexpr int   kSineLutBits      = 12;
  inline constexpr int   kSineLutSize      = 1 << kSineLutBits;      // 4096 muestras (~16 KB en cache L1)
  inline constexpr int   kSineLutMask      = kSineLutSize - 1;
  inline constexpr int   kOrgDelayLen      = 4096;
  inline constexpr int   kOrgDelayMask     = kOrgDelayLen - 1;
  inline constexpr float kC4Hz             = 261.625565f;
  inline constexpr float kTwoPiF           = 6.28318530718f;
  inline constexpr double kTwoPiD          = 6.2831853071795864769;

  // Tabla senoidal L1-cache compartida de alta precision (-130 dB THD con interpolacion lineal)
  inline const std::array<float, kSineLutSize + 1>& getSineLut() noexcept
  {
    static const std::array<float, kSineLutSize + 1> lut = []
    {
      std::array<float, kSineLutSize + 1> tbl {};
      for (int i = 0; i <= kSineLutSize; ++i)
        tbl[(size_t) i] = (float) std::sin (kTwoPiD * (double) i / (double) kSineLutSize);
      return tbl;
    }();
    return lut;
  }

  inline float lookupSin32 (uint32_t ph32, const float* lut) noexcept
  {
    constexpr float kInvFrac = 1.0f / 1048576.0f; // 2^20 (32 - 12 bits)
    const uint32_t idx = ph32 >> 20;
    const float frac = (float) (ph32 & 0x000fffffu) * kInvFrac;
    const float y0 = lut[idx];
    return y0 + (lut[idx + 1] - y0) * frac;
  }

  struct RawPartial
  {
    float freqRatio   = 1.0f;  // Frecuencia relativa a refFreqHz
    float ampL        = 0.0f;  // Amplitud canal izquierdo
    float ampR        = 0.0f;  // Amplitud canal derecho
    float stereoPhase = 0.0f;  // Diferencia de fase R - L medida en la muestra (radianes)
    float initPhase   = 0.0f;  // Fase base determinista (0..2*pi)
  };

  struct BakedPartial
  {
    float freqRatio      = 1.0f;
    float ampL           = 0.0f;
    float ampR           = 0.0f;
    float cosDPhi        = 1.0f;
    float sinDPhi        = 0.0f;
    float initPhase      = 0.0f;
    uint32_t initPhase32 = 0u;
  };

  struct Fragment
  {
    int id = 0;
    juce::Colour colour { 0xff2ee6a6 };
    float cloudX = 0.5f;
    float cloudY = 0.5f;
    float cloudZ = 0.5f;
    float sourcePos01 = 0.0f;
    float brightness = 0.5f;
    float noisiness = 0.2f;
    float energy = 0.5f;

    float refFreqHz = kC4Hz;
    float sampleRate = 44100.0f;
    bool hasStereo = false;
    std::vector<float> rawAudio;
    std::vector<float> rawAudioL;
    std::vector<float> rawAudioR;
    std::array<float, kNumNoiseBands> noiseEnv {};
    std::vector<RawPartial> partials;
  };

  struct TimelineNode
  {
    int cloudIndex = 0;
    float timelinePos = 0.0f;  // 0..1
    float level = 1.0f;        // 0..1.5
    float pitchSemis = 0.0f;   // -24..+24
    float straighten = 0.0f;   // 0..1 (0 = parciales crudos reales, 1 = wavetable suave preservando acordes)
    float detail = 1.0f;       // 0..1 (1 = todos los parciales, 0 = 1 onda senoidal pura)
    float noise = 0.0f;        // 0..1 (convierte progresivamente el grano en ruido afinado por teclado)
    float organic = 0.0f;      // 0..1 (amplitud estereo + chorus dimensional)
    float pan = 0.0f;          // -1..+1 (posicion estereo real del grano)
    juce::Colour colour { 0xff2ee6a6 };
  };

  struct BakedAudio
  {
    uint64_t generation = 0;
    int cloudIndex = -1;
    float straighten = 0.0f;
    float detail = 1.0f;
    float refFreqHz = kC4Hz;
    float bakedSampleRate = 44100.0f;
    float noiseBright = 0.5f;
    float noiseWarmth = 0.5f;
    bool isStereo = false;

    std::vector<BakedPartial> partials;
    std::array<float, kNoiseResonators> resRatio { 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f };
    std::array<float, kNoiseResonators> resGainL {};
    std::array<float, kNoiseResonators> resGainR {};
    int activeResonators = 1;
  };

  struct BakedNode
  {
    float timelinePos = 0.0f;
    float level = 1.0f;
    float pitchSemis = 0.0f;
    float pitchRatio = 1.0f;
    float noiseAmt = 0.0f;
    float organicAmt = 0.0f;
    float pan = 0.0f;
    std::shared_ptr<const BakedAudio> audio;
  };

  struct Snapshot
  {
    uint64_t cloudGeneration = 0;
    std::vector<BakedNode> nodes;
  };

  struct DisplayState
  {
    std::atomic<float> playhead01 { -1.0f };
    std::atomic<int>   activeVoices { 0 };
  };

  inline void estimatePitchCmndf (const float* samples, int numSamples, double sr,
                  float& outHz, float& outClarity)
  {
    outHz = kC4Hz;
    outClarity = 0.0f;
    if (samples == nullptr || numSamples < 512 || sr <= 0.0)
      return;

    const int winN = std::min (4096, numSamples);
    const int minLag = std::max (4, (int) std::floor (sr / 750.0));
    const int maxLag = std::min (winN / 2 - 2, (int) std::ceil (sr / 55.0));
    if (maxLag <= minLag + 2)
      return;

    std::vector<double> diff ((size_t) (maxLag + 1), 0.0);
    std::vector<double> cmndf ((size_t) (maxLag + 1), 1.0);
    const int nCmp = winN - maxLag;

    double runningSum = 0.0;
    for (int tau = 1; tau <= maxLag; ++tau)
    {
      double dSum = 0.0;
      for (int n = 0; n < nCmp; n += 2)
      {
        const double dv = (double) samples[n] - (double) samples[n + tau];
        dSum += dv * dv;
      }
      diff[(size_t) tau] = dSum;
      runningSum += dSum;
      cmndf[(size_t) tau] = (runningSum > 1.0e-12) ? (dSum * (double) tau / runningSum) : 1.0;
    }

    int bestTau = -1;
    double minVal = 1.0;
    for (int tau = minLag + 1; tau < maxLag; ++tau)
    {
      const double cur = cmndf[(size_t) tau];
      if (cur < 0.16 && cur <= cmndf[(size_t) (tau - 1)] && cur <= cmndf[(size_t) (tau + 1)])
      {
        bestTau = tau;
        minVal = cur;
        break;
      }
    }

    if (bestTau < 0)
    {
      for (int tau = minLag + 1; tau < maxLag; ++tau)
      {
        if (cmndf[(size_t) tau] < minVal)
        {
          minVal = cmndf[(size_t) tau];
          bestTau = tau;
        }
      }
    }

    if (bestTau <= minLag || minVal >= 0.35)
      return;

    const double s0 = cmndf[(size_t) (bestTau - 1)];
    const double s1 = cmndf[(size_t) bestTau];
    const double s2 = cmndf[(size_t) (bestTau + 1)];
    const double denom = 2.0 * (2.0 * s1 - s2 - s0);
    double tauExact = (double) bestTau;
    if (std::abs (denom) > 1.0e-9)
      tauExact += std::clamp ((s2 - s0) / denom, -0.5, 0.5);

    const float hz = (float) (sr / std::max (1.0, tauExact));
    if (hz >= 50.0f && hz <= 780.0f)
    {
      outHz = hz;
      outClarity = std::clamp ((float) (1.0 - minVal), 0.0f, 1.0f);
    }
  }

  // Extrae hasta 64 parciales estereo sin batidos "wha-wha" usando espectros promediados + separacion minima
  inline void extractStereoPartials (Fragment& frag, int seedIdx)
  {
    frag.partials.clear();
    const int rawLen = (int) frag.rawAudio.size();
    if (rawLen < 16)
      return;

    const double sr = (double) (frag.sampleRate > 0.0f ? frag.sampleRate : 44100.0f);
    const float refHz = std::max (20.0f, frag.refFreqHz);

    const float* inL = (! frag.rawAudioL.empty()) ? frag.rawAudioL.data() : frag.rawAudio.data();
    const float* inR = (frag.hasStereo && frag.rawAudioR.size() == frag.rawAudioL.size())
            ? frag.rawAudioR.data()
            : inL;
    const bool stereoInput = frag.hasStereo && (inR != inL);

    juce::dsp::FFT fft (kPartialsFftOrder);
    const int numBins = kPartialsFftSize / 2;
    const float binHz = (float) (sr / (double) kPartialsFftSize);

    const int anaWinLen = std::min (kPartialsFftSize, rawLen);
    const int numFrames = (rawLen >= kPartialsFftSize + 1024) ? 5
              : ((rawLen >= kPartialsFftSize / 2) ? 3 : 1);

    // Evaluar RMS de cada ventana para ignorar silencios que diluyan el timbre
    std::vector<int> starts ((size_t) numFrames, 0);
    std::vector<double> frameRms ((size_t) numFrames, 0.0);
    double maxFrameRms = 0.0;
    for (int f = 0; f < numFrames; ++f)
    {
      const int st = (numFrames == 1)
        ? 0
        : (int) std::round ((double) f / (double) (numFrames - 1) * (double) (rawLen - anaWinLen));
      starts[(size_t) f] = st;
      double e = 0.0;
      for (int n = 0; n < anaWinLen; ++n)
      {
        const double sL = (double) inL[st + n];
        const double sR = (double) inR[st + n];
        e += 0.5 * (sL * sL + sR * sR);
      }
      frameRms[(size_t) f] = std::sqrt (e / (double) std::max (1, anaWinLen));
      maxFrameRms = std::max (maxFrameRms, frameRms[(size_t) f]);
    }

    std::vector<double> powL ((size_t) numBins, 0.0);
    std::vector<double> powR ((size_t) numBins, 0.0);
    std::vector<double> crossRe ((size_t) numBins, 0.0);
    std::vector<double> crossIm ((size_t) numBins, 0.0);
    std::vector<float> fftL ((size_t) (kPartialsFftSize * 2), 0.0f);
    std::vector<float> fftR ((size_t) (kPartialsFftSize * 2), 0.0f);

    int activeFrames = 0;
    const int padOff = (kPartialsFftSize - anaWinLen) / 2;

    for (int f = 0; f < numFrames; ++f)
    {
      if (maxFrameRms > 1.0e-7 && frameRms[(size_t) f] < maxFrameRms * 0.06)
        continue;

      const int st = starts[(size_t) f];
      double meanL = 0.0, meanR = 0.0;
      for (int n = 0; n < anaWinLen; ++n)
      {
        meanL += (double) inL[st + n];
        meanR += (double) inR[st + n];
      }
      meanL /= (double) anaWinLen;
      meanR /= (double) anaWinLen;

      std::fill (fftL.begin(), fftL.end(), 0.0f);
      if (stereoInput)
        std::fill (fftR.begin(), fftR.end(), 0.0f);

      for (int n = 0; n < anaWinLen; ++n)
      {
        const float w = 0.5f * (1.0f - std::cos (kTwoPiF * (float) n / (float) std::max (1, anaWinLen - 1)));
        fftL[(size_t) (padOff + n)] = (float) ((double) inL[st + n] - meanL) * w;
        if (stereoInput)
          fftR[(size_t) (padOff + n)] = (float) ((double) inR[st + n] - meanR) * w;
      }

      fft.performRealOnlyForwardTransform (fftL.data());
      if (stereoInput)
        fft.performRealOnlyForwardTransform (fftR.data());

      for (int b = 1; b < numBins; ++b)
      {
        const double reL = (double) fftL[(size_t) (2 * b)];
        const double imL = (double) fftL[(size_t) (2 * b + 1)];
        const double pL = reL * reL + imL * imL;
        powL[(size_t) b] += pL;

        if (stereoInput)
        {
          const double reR = (double) fftR[(size_t) (2 * b)];
          const double imR = (double) fftR[(size_t) (2 * b + 1)];
          powR[(size_t) b] += (reR * reR + imR * imR);
          crossRe[(size_t) b] += (reL * reR + imL * imR);
          crossIm[(size_t) b] += (imL * reR - reL * imR);
        }
        else
        {
          powR[(size_t) b] += pL;
          crossRe[(size_t) b] += pL;
        }
      }
      ++activeFrames;
    }

    if (activeFrames <= 0)
      return;

    const double invFrames = 1.0 / (double) activeFrames;
    std::vector<float> magL ((size_t) numBins, 0.0f);
    std::vector<float> magR ((size_t) numBins, 0.0f);
    std::vector<float> magM ((size_t) numBins, 0.0f);
    float maxMag = 0.0f;

    for (int b = 1; b < numBins; ++b)
    {
      const float ml = (float) std::sqrt (powL[(size_t) b] * invFrames);
      const float mr = (float) std::sqrt (powR[(size_t) b] * invFrames);
      const float mm = (float) std::sqrt (0.5 * (powL[(size_t) b] + powR[(size_t) b]) * invFrames);
      magL[(size_t) b] = ml;
      magR[(size_t) b] = mr;
      magM[(size_t) b] = mm;
      if ((float) b * binHz >= 32.0f && (float) b * binHz <= 18500.0f)
        maxMag = std::max (maxMag, mm);
    }

    if (maxMag < 1.0e-7f)
      return;

    struct CandPeak
    {
      float hz = kC4Hz;
      float ampL = 0.0f;
      float ampR = 0.0f;
      float ampM = 0.0f;
      float stereoPh = 0.0f;
      float score = 0.0f;
    };

    std::vector<CandPeak> cands;
    cands.reserve (512);
    const float minPeakMag = maxMag * 0.0022f;

    for (int b = 2; b < numBins - 1; ++b)
    {
      const float cur = magM[(size_t) b];
      const float prv = magM[(size_t) (b - 1)];
      const float nxt = magM[(size_t) (b + 1)];
      if (cur > minPeakMag && cur > prv && cur >= nxt)
      {
        const float denom = prv - 2.0f * cur + nxt;
        float delta = 0.0f;
        if (std::abs (denom) > 1.0e-9f)
          delta = std::clamp (0.5f * (prv - nxt) / denom, -0.5f, 0.5f);

        const float hz = ((float) b + delta) * binHz;
        if (hz < 32.0f || hz > 18500.0f)
          continue;

        const float stPh = stereoInput
          ? (float) std::atan2 (crossIm[(size_t) b], crossRe[(size_t) b])
          : 0.0f;

        CandPeak pk;
        pk.hz = hz;
        pk.ampL = magL[(size_t) b];
        pk.ampR = magR[(size_t) b];
        pk.ampM = cur;
        pk.stereoPh = stPh;
        // Prioriza ligeramente energia en banda grave/media sin apagar armonicos brillantes
        pk.score = cur / std::pow (std::max (0.6f, hz / 261.6256f), 0.16f);
        cands.push_back (pk);
      }
    }

    if (cands.empty())
      return;

    std::sort (cands.begin(), cands.end(), [] (const CandPeak& a, const CandPeak& b)
    {
      return a.score > b.score;
    });

    // Seleccion con separacion minima anti-batido (elimina 100% el efecto "wha-wha" entre lobulos cercanos)
    std::vector<CandPeak> chosen;
    chosen.reserve (kMaxPartials);

    for (const auto& pk : cands)
    {
      int nearIdx = -1;
      float bestDist = 1.0e9f;
      for (int ci = 0; ci < (int) chosen.size(); ++ci)
      {
        const float fOther = chosen[(size_t) ci].hz;
        const float minSepHz = std::max (13.5f, 0.036f * std::min (pk.hz, fOther));
        const float dist = std::abs (pk.hz - fOther);
        if (dist < minSepHz && dist < bestDist)
        {
          bestDist = dist;
          nearIdx = ci;
        }
      }

      if (nearIdx >= 0)
      {
        // Absorber energia del lobulo cercano sin crear batido
        auto& dst = chosen[(size_t) nearIdx];
        dst.ampL = std::hypot (dst.ampL, pk.ampL * 0.65f);
        dst.ampR = std::hypot (dst.ampR, pk.ampR * 0.65f);
        dst.ampM = std::hypot (dst.ampM, pk.ampM * 0.65f);
        continue;
      }

      if ((int) chosen.size() < kMaxPartials)
        chosen.push_back (pk);
    }

    if (chosen.empty())
      return;

    // Elegir el parcial fundamental (Indice 0): sera la senoidal pura cuando DETAIL = 0%
    int fundIdx = 0;
    float bestFundScore = -1.0f;
    for (int ci = 0; ci < (int) chosen.size(); ++ci)
    {
      const float ratio = chosen[(size_t) ci].hz / refHz;
      if (ratio >= 0.45f && ratio <= 2.35f)
      {
        const float distPenalty = 1.0f / (1.0f + 2.5f * std::abs (std::log2 (std::max (0.1f, ratio))));
        const float fScore = chosen[(size_t) ci].ampM * distPenalty;
        if (fScore > bestFundScore)
        {
          bestFundScore = fScore;
          fundIdx = ci;
        }
      }
    }
    if (bestFundScore <= 0.0f)
    {
      // Fallback: pico mas grave que tenga al menos 25% de la amplitud maxima
      float minHz = 1.0e9f;
      for (int ci = 0; ci < (int) chosen.size(); ++ci)
      {
        if (chosen[(size_t) ci].ampM >= chosen[0].ampM * 0.25f && chosen[(size_t) ci].hz < minHz)
        {
          minHz = chosen[(size_t) ci].hz;
          fundIdx = ci;
        }
      }
    }

    if (fundIdx != 0)
      std::swap (chosen[0], chosen[(size_t) fundIdx]);

    // Ordenar parciales 1..N-1 por relevancia perceptual descendente para que DETAIL los retire progresivamente
    if (chosen.size() > 2)
    {
      std::sort (chosen.begin() + 1, chosen.end(), [refHz] (const CandPeak& a, const CandPeak& b)
      {
        const float sa = a.ampM / std::pow (std::max (1.0f, a.hz / refHz), 0.28f);
        const float sb = b.ampM / std::pow (std::max (1.0f, b.hz / refHz), 0.28f);
        return sa > sb;
      });
    }

    // Normalizar energia del fragmento para nivel estable y evitar saltos de ganancia
    double eSum = 0.0;
    for (const auto& pk : chosen)
      eSum += 0.5 * ((double) pk.ampL * (double) pk.ampL + (double) pk.ampR * (double) pk.ampR);
    const float normScale = (eSum > 1.0e-12) ? (1.0f / (float) std::sqrt (eSum)) : 1.0f;

    frag.partials.reserve (chosen.size());
    for (int k = 0; k < (int) chosen.size(); ++k)
    {
      const auto& pk = chosen[(size_t) k];
      RawPartial rp;
      rp.freqRatio = std::clamp (pk.hz / refHz, 0.125f, 48.0f);
      rp.ampL = pk.ampL * normScale;
      rp.ampR = pk.ampR * normScale;
      rp.stereoPhase = (k == 0) ? std::clamp (pk.stereoPh, -0.75f, 0.75f) : pk.stereoPh;
      // Dispersion aurea determinista de fase inicial: evita picos electronicos frios
      const double golden = std::fmod ((double) k * 0.61803398875 + (double) seedIdx * 0.1371, 1.0);
      rp.initPhase = (float) (golden * kTwoPiD);
      frag.partials.push_back (rp);
    }
  }

  // Separa los circulos en la nube (compensando aspecto 3:1 del panel) para seleccion comoda
  inline void separateCloudOrbs (std::vector<Fragment>& cloud)
  {
    const int n = (int) cloud.size();
    if (n <= 1)
      return;

    constexpr float kAspectX = 3.1f;
    constexpr float kMinDist = 0.225f;

    for (int iter = 0; iter < 36; ++iter)
    {
      for (int i = 0; i < n; ++i)
      {
        for (int j = i + 1; j < n; ++j)
        {
          float dx = (cloud[(size_t) j].cloudX - cloud[(size_t) i].cloudX) * kAspectX;
          float dy = (cloud[(size_t) j].cloudY - cloud[(size_t) i].cloudY);
          float d = std::hypot (dx, dy);

          if (d < 1.0e-5f)
          {
            const float ang = (float) ((i * 7 + j * 13) % 16) * 0.392699f;
            dx = std::cos (ang) * 0.02f;
            dy = std::sin (ang) * 0.02f;
            d = 0.02f;
          }

          if (d < kMinDist)
          {
            const float push = (kMinDist - d) * 0.42f / d;
            const float px = (dx * push) / kAspectX;
            const float py = dy * push;
            cloud[(size_t) i].cloudX -= px;
            cloud[(size_t) i].cloudY -= py;
            cloud[(size_t) j].cloudX += px;
            cloud[(size_t) j].cloudY += py;
          }
        }
      }

      for (auto& f : cloud)
      {
        f.cloudX = std::clamp (f.cloudX, 0.06f, 0.94f);
        f.cloudY = std::clamp (f.cloudY, 0.12f, 0.88f);
      }
    }
  }

  // Nube de fabrica rica con parciales estereo limpios (cero batidos wha-wha)
  inline std::vector<Fragment> createDefaultCloud()
  {
    std::vector<Fragment> cloud;
    cloud.reserve (16);

    struct PresetSpec { float bright; float noise; float oddMix; float inharm; float hue; float stereoSpread; };
    static constexpr PresetSpec kSpecs[16] =
    {
      { 0.14f, 0.04f, 0.15f, 0.00f, 0.02f, 0.18f },
      { 0.24f, 0.08f, 0.55f, 0.02f, 0.08f, 0.26f },
      { 0.32f, 0.12f, 0.72f, 0.05f, 0.14f, 0.34f },
      { 0.40f, 0.06f, 0.35f, 0.01f, 0.20f, 0.28f },
      { 0.46f, 0.16f, 0.60f, 0.08f, 0.28f, 0.42f },
      { 0.54f, 0.10f, 0.85f, 0.03f, 0.36f, 0.38f },
      { 0.60f, 0.20f, 0.50f, 0.11f, 0.43f, 0.48f },
      { 0.66f, 0.10f, 0.40f, 0.04f, 0.49f, 0.35f },
      { 0.72f, 0.16f, 0.75f, 0.13f, 0.55f, 0.52f },
      { 0.78f, 0.24f, 0.65f, 0.09f, 0.61f, 0.56f },
      { 0.84f, 0.10f, 0.45f, 0.16f, 0.67f, 0.46f },
      { 0.88f, 0.18f, 0.80f, 0.12f, 0.73f, 0.58f },
      { 0.92f, 0.08f, 0.30f, 0.18f, 0.79f, 0.44f },
      { 0.95f, 0.28f, 0.90f, 0.15f, 0.85f, 0.64f },
      { 0.62f, 0.30f, 0.50f, 0.07f, 0.91f, 0.50f },
      { 0.44f, 0.12f, 0.95f, 0.19f, 0.97f, 0.40f }
    };

    for (int i = 0; i < 16; ++i)
    {
      const auto& sp = kSpecs[i];
      Fragment f;
      f.id = i;
      f.brightness = sp.bright;
      f.noisiness = sp.noise;
      f.energy = 0.78f;
      f.sourcePos01 = (float) i / 15.0f;
      f.cloudX = 0.07f + 0.86f * f.sourcePos01;
      f.cloudY = 0.15f + 0.70f * (1.0f - sp.bright);
      f.cloudZ = 0.18f + 0.64f * std::fmod ((float) i * 0.381966f, 1.0f);
      f.colour = juce::Colour::fromHSV (sp.hue, 0.80f, 0.92f, 1.0f);
      f.refFreqHz = kC4Hz;
      f.sampleRate = 44100.0f;
      f.hasStereo = true;

      const float roll = 0.78f + (1.0f - sp.bright) * 1.75f;
      constexpr int kFactoryPartials = 28;
      f.partials.reserve (kFactoryPartials);
      double eSum = 0.0;

      for (int h = 1; h <= kFactoryPartials; ++h)
      {
        const bool isOdd = (h % 2) == 1;
        const float oddW = isOdd ? 1.0f : (1.0f - 0.58f * sp.oddMix);
        const float det = (h == 1) ? 0.0f : (std::sin ((float) h * 2.13f + (float) i * 1.7f) * sp.inharm * 0.22f);
        const float ratio = std::max (1.0f, (float) h + det);
        const float mag = std::pow ((float) h, -roll) * oddW
                * (0.68f + 0.32f * std::cos ((float) h * (0.45f + sp.bright * 1.1f) + (float) i));

        const float panSide = (h == 1) ? 0.0f
          : (std::sin ((float) h * 1.91f + (float) i * 0.73f) * sp.stereoSpread * 0.42f);
        const float aL = mag * std::sqrt (std::clamp (1.0f - panSide, 0.25f, 1.75f));
        const float aR = mag * std::sqrt (std::clamp (1.0f + panSide, 0.25f, 1.75f));
        const float stPh = (h == 1) ? 0.0f
          : (std::cos ((float) h * 1.37f + (float) i * 0.89f) * sp.stereoSpread * 1.15f);

        RawPartial rp;
        rp.freqRatio = ratio;
        rp.ampL = aL;
        rp.ampR = aR;
        rp.stereoPhase = stPh;
        rp.initPhase = (float) std::fmod ((double) h * 0.61803398875 + (double) i * 0.1371, 1.0) * kTwoPiF;
        eSum += 0.5 * ((double) aL * (double) aL + (double) aR * (double) aR);
        f.partials.push_back (rp);
      }

      // Ordenar 1..N-1 por importancia para barrido suave de DETAIL
      if (f.partials.size() > 2)
      {
        std::sort (f.partials.begin() + 1, f.partials.end(), [] (const RawPartial& a, const RawPartial& b)
        {
          const float ma = 0.5f * (a.ampL + a.ampR) / std::pow (std::max (1.0f, a.freqRatio), 0.28f);
          const float mb = 0.5f * (b.ampL + b.ampR) / std::pow (std::max (1.0f, b.freqRatio), 0.28f);
          return ma > mb;
        });
      }

      const float normScale = (eSum > 1.0e-12) ? (1.0f / (float) std::sqrt (eSum)) : 1.0f;
      for (auto& rp : f.partials)
      {
        rp.ampL *= normScale;
        rp.ampR *= normScale;
      }

      // Sintetizar rawAudio compatible por si algun componente lo inspecciona
      f.rawAudio.assign (2048, 0.0f);
      f.rawAudioL.assign (2048, 0.0f);
      f.rawAudioR.assign (2048, 0.0f);
      const double wBase = kTwoPiD * (double) kC4Hz / 44100.0;
      for (const auto& rp : f.partials)
      {
        const double w = wBase * (double) rp.freqRatio;
        for (int s = 0; s < 2048; ++s)
        {
          const double ang = w * (double) s + (double) rp.initPhase;
          f.rawAudioL[(size_t) s] += rp.ampL * 0.35f * (float) std::sin (ang);
          f.rawAudioR[(size_t) s] += rp.ampR * 0.35f * (float) std::sin (ang + (double) rp.stereoPhase);
        }
      }
      for (int s = 0; s < 2048; ++s)
        f.rawAudio[(size_t) s] = 0.5f * (f.rawAudioL[(size_t) s] + f.rawAudioR[(size_t) s]);

      for (int b = 0; b < kNumNoiseBands; ++b)
      {
        const float bn = (float) b / (float) (kNumNoiseBands - 1);
        const float d = bn - sp.bright;
        f.noiseEnv[(size_t) b] = std::exp (-d * d * 4.5f) * (0.35f + 0.65f * sp.noise);
      }
      cloud.push_back (std::move (f));
    }

    separateCloudOrbs (cloud);
    return cloud;
  }

  // Analiza el sample completo en estereo real y extrae parciales por cada zona de la nube
  inline std::vector<Fragment> analyzeSampleToCloud (const SamplerData& data)
  {
    if (data.numSamples < 64 || data.ch0.empty())
      return {};

    const int totalSamples = data.numSamples;
    const double sr = data.sampleRate > 0.0 ? data.sampleRate : 44100.0;
    const bool hasStereoData = (data.numChannels > 1 && (int) data.ch1.size() >= totalSamples);

    auto readMonoSafe = [&] (int idx, bool useLeftOnly) noexcept -> float
    {
      const int ci = std::clamp (idx, 0, totalSamples - 1);
      const float s0 = data.ch0[(size_t) ci];
      if (hasStereoData && ! useLeftOnly)
        return 0.5f * (s0 + data.ch1[(size_t) ci]);
      return s0;
    };

    // 1. Escaneo completo del 0% al 100% de la muestra
    constexpr int kScanSteps = 160;
    struct WinInfo { int center; float rms; };
    std::vector<WinInfo> wins;
    wins.reserve (kScanSteps);
    float maxRms = 0.0f;

    const int rmsSpan = std::min (totalSamples, 2048);
    for (int c = 0; c < kScanSteps; ++c)
    {
      const int center = (totalSamples <= 1) ? 0
        : (int) std::round ((double) c / (double) (kScanSteps - 1) * (double) (totalSamples - 1));
      const int st = std::clamp (center - rmsSpan / 2, 0, std::max (0, totalSamples - rmsSpan));
      double e = 0.0;
      int cnt = 0;
      const int step = std::max (1, std::min (4, rmsSpan / 16));
      for (int i = 0; i < rmsSpan; i += step)
      {
        const float s0 = data.ch0[(size_t) (st + i)];
        if (hasStereoData)
        {
          const float s1 = data.ch1[(size_t) (st + i)];
          e += 0.5 * ((double) s0 * (double) s0 + (double) s1 * (double) s1);
        }
        else
        {
          e += (double) s0 * (double) s0;
        }
        ++cnt;
      }
      const float rms = (float) std::sqrt (e / (double) std::max (1, cnt));
      maxRms = std::max (maxRms, rms);
      wins.push_back ({ center, rms });
    }

    if (maxRms < 1.0e-7f)
      return {};

    const float thresh = maxRms * 0.012f;
    std::vector<int> candidateCenters;
    candidateCenters.reserve (kScanSteps);
    for (const auto& w : wins)
    {
      if (w.rms >= thresh)
        candidateCenters.push_back (w.center);
    }
    if (candidateCenters.empty())
      candidateCenters.push_back (totalSamples / 2);

    std::vector<int> selectedCenters;
    const int targetCount = std::min (kMaxCloudFrags, (int) candidateCenters.size());
    selectedCenters.reserve ((size_t) targetCount);
    for (int i = 0; i < targetCount; ++i)
    {
      const int idx = (targetCount == 1) ? 0
        : (int) std::round ((double) i / (double) (targetCount - 1) * (double) (candidateCenters.size() - 1));
      selectedCenters.push_back (candidateCenters[(size_t) idx]);
    }

    juce::dsp::FFT fft (kAnalysisFftOrder);
    std::vector<float> fftBuf ((size_t) (kAnalysisFftSize * 2), 0.0f);
    const int numBins = kAnalysisFftSize / 2;
    const float binHz = (float) (sr / (double) kAnalysisFftSize);

    struct PitchSample { float hz; float weight; };
    std::vector<PitchSample> pitchCandidates;
    pitchCandidates.reserve (selectedCenters.size());

    std::vector<Fragment> cloud;
    cloud.reserve (selectedCenters.size());

    for (int fi = 0; fi < (int) selectedCenters.size(); ++fi)
    {
      const int center = selectedCenters[(size_t) fi];
      const int rawLen = std::min (kFragRawLen, totalSamples);
      const int sliceStart = std::clamp (center - rawLen / 2, 0, std::max (0, totalSamples - rawLen));

      bool useLeftOnly = false;
      bool realStereo = false;
      if (hasStereoData)
      {
        double dotLR = 0.0, diffLR = 0.0, eL = 0.0, eR = 0.0;
        for (int i = 0; i < rawLen; i += 4)
        {
          const int ci = sliceStart + i;
          const double l = (double) data.ch0[(size_t) ci];
          const double r = (double) data.ch1[(size_t) ci];
          dotLR += l * r;
          diffLR += (l - r) * (l - r);
          eL += l * l;
          eR += r * r;
        }
        const double denom = std::sqrt (std::max (1.0e-12, eL * eR));
        if (dotLR < -0.45 * denom)
          useLeftOnly = true;
        else if (diffLR > 1.0e-5 * std::max (1.0e-12, eL + eR))
          realStereo = true;
      }

      Fragment frag;
      frag.id = fi;
      frag.sampleRate = (float) sr;
      frag.sourcePos01 = (float) center / (float) std::max (1, totalSamples - 1);
      frag.hasStereo = realStereo;
      frag.rawAudio.resize ((size_t) rawLen);
      frag.rawAudioL.resize ((size_t) rawLen);
      if (realStereo)
        frag.rawAudioR.resize ((size_t) rawLen);

      double rmsAcc = 0.0;
      for (int i = 0; i < rawLen; ++i)
      {
        const int ci = sliceStart + i;
        const float sl = data.ch0[(size_t) ci];
        const float sm = readMonoSafe (ci, useLeftOnly);
        frag.rawAudio[(size_t) i] = sm;
        frag.rawAudioL[(size_t) i] = realStereo ? sl : sm;
        if (realStereo)
        {
          const float srVal = data.ch1[(size_t) ci];
          frag.rawAudioR[(size_t) i] = srVal;
          rmsAcc += 0.5 * ((double) sl * (double) sl + (double) srVal * (double) srVal);
        }
        else
        {
          rmsAcc += (double) sm * (double) sm;
        }
      }
      const float fragRms = (float) std::sqrt (rmsAcc / (double) std::max (1, rawLen));
      frag.energy = std::clamp (fragRms / std::max (1.0e-6f, maxRms), 0.18f, 1.0f);

      // Analisis de color/brillo/flatness (FFT 4096)
      std::vector<float> avgMag ((size_t) numBins, 0.0f);
      const int anaSubLen = std::min (kAnalysisFftSize, rawLen);
      const int anaFrames = (rawLen >= kAnalysisFftSize * 2) ? 3 : 1;

      for (int sub = 0; sub < anaFrames; ++sub)
      {
        const int subSt = (anaFrames > 1)
          ? (int) std::round ((double) sub / (double) (anaFrames - 1) * (double) (rawLen - anaSubLen))
          : std::max (0, (rawLen - anaSubLen) / 2);

        std::fill (fftBuf.begin(), fftBuf.end(), 0.0f);
        const int padOff = (kAnalysisFftSize - anaSubLen) / 2;
        for (int i = 0; i < anaSubLen; ++i)
        {
          const float wAna = 0.5f * (1.0f - std::cos (kTwoPiF * (float) i / (float) std::max (1, anaSubLen - 1)));
          fftBuf[(size_t) (padOff + i)] = frag.rawAudio[(size_t) (subSt + i)] * wAna;
        }
        fft.performRealOnlyForwardTransform (fftBuf.data());

        for (int b = 1; b < numBins; ++b)
        {
          const float re = fftBuf[(size_t) (2 * b)];
          const float im = fftBuf[(size_t) (2 * b + 1)];
          avgMag[(size_t) b] += std::hypot (re, im) / (float) anaFrames;
        }
      }

      double sumMag = 0.0;
      double weightedLogFreq = 0.0;
      double logMagSum = 0.0;
      double linMagSum = 0.0;
      for (int b = 2; b < numBins; ++b)
      {
        const float hz = (float) b * binHz;
        if (hz >= 40.0f && hz <= 16000.0f)
        {
          const float m = avgMag[(size_t) b];
          const double logF = std::log2 ((double) hz / 40.0) / std::log2 (16000.0 / 40.0);
          sumMag += (double) m;
          weightedLogFreq += logF * (double) m;
          linMagSum += (double) m + 1.0e-7;
          logMagSum += std::log ((double) m + 1.0e-7);
        }
      }

      frag.brightness = (sumMag > 1.0e-8)
        ? std::clamp ((float) (weightedLogFreq / sumMag), 0.0f, 1.0f)
        : 0.5f;

      const int flatCount = std::max (1, numBins - 4);
      const float geoMean = (float) std::exp (logMagSum / (double) flatCount);
      const float ariMean = (float) (linMagSum / (double) flatCount);
      const float flatness = (ariMean > 1.0e-8f) ? std::clamp (geoMean / ariMean, 0.0f, 1.0f) : 0.2f;
      frag.noisiness = std::clamp (flatness * 1.75f, 0.04f, 0.92f);

      float maxBand = 1.0e-6f;
      for (int band = 0; band < kNumNoiseBands; ++band)
      {
        const float t0 = (float) band / (float) kNumNoiseBands;
        const float t1 = (float) (band + 1) / (float) kNumNoiseBands;
        const int b0 = std::clamp ((int) std::floor (2.0f * std::pow ((float) (numBins / 2), t0)), 2, numBins - 1);
        const int b1 = std::clamp ((int) std::ceil  (2.0f * std::pow ((float) (numBins / 2), t1)), b0 + 1, numBins);
        double sumB = 0.0;
        for (int b = b0; b < b1; ++b)
          sumB += (double) avgMag[(size_t) b];
        frag.noiseEnv[(size_t) band] = (float) (sumB / (double) std::max (1, b1 - b0));
        maxBand = std::max (maxBand, frag.noiseEnv[(size_t) band]);
      }
      for (int band = 0; band < kNumNoiseBands; ++band)
        frag.noiseEnv[(size_t) band] /= maxBand;

      // Estimar afinacion si este fragmento es monofonico claro (con energia real en la fundamental, no acordes/batidos)
      float estHz = kC4Hz, estClarity = 0.0f;
      const int pitchWin = std::min (4096, rawLen);
      const int pitchOff = std::max (0, (rawLen - pitchWin) / 2);
      estimatePitchCmndf (frag.rawAudio.data() + pitchOff, pitchWin, sr, estHz, estClarity);
      if (estClarity >= 0.78f && frag.energy >= 0.16f)
      {
        float maxSpecMag = 0.0f;
        for (int b = 2; b < numBins; ++b)
          maxSpecMag = std::max (maxSpecMag, avgMag[(size_t) b]);

        const int bEstLo = std::clamp ((int) std::floor (estHz * 0.88f / binHz), 2, numBins - 1);
        const int bEstHi = std::clamp ((int) std::ceil  (estHz * 1.12f / binHz), bEstLo, numBins - 1);
        float estFundMag = 0.0f;
        for (int b = bEstLo; b <= bEstHi; ++b)
          estFundMag = std::max (estFundMag, avgMag[(size_t) b]);

        // Detectar si hay intervalos de acorde (3a, 4a, 5a, etc.) entre 1.12*f y 1.88*f
        const int bChLo = std::clamp ((int) std::floor (estHz * 1.12f / binHz), 2, numBins - 1);
        const int bChHi = std::clamp ((int) std::ceil  (estHz * 1.88f / binHz), bChLo, numBins - 1);
        float chordMag = 0.0f;
        for (int b = bChLo; b <= bChHi; ++b)
          chordMag = std::max (chordMag, avgMag[(size_t) b]);

        if (maxSpecMag > 1.0e-7f && estFundMag >= maxSpecMag * 0.25f && chordMag < estFundMag * 0.35f)
          pitchCandidates.push_back ({ estHz, estClarity * frag.energy });
      }

      cloud.push_back (std::move (frag));
    }

    // Consenso global de afinacion (solo si es monofonico estable; si son acordes/texturas mantiene kC4Hz)
    float globalRootHz = kC4Hz;
    if ((int) pitchCandidates.size() >= std::max (2, (int) cloud.size() / 4))
    {
      std::sort (pitchCandidates.begin(), pitchCandidates.end(),
           [] (const PitchSample& a, const PitchSample& b) { return a.hz < b.hz; });

      double totalW = 0.0;
      for (const auto& p : pitchCandidates)
        totalW += (double) p.weight;

      double accW = 0.0;
      float medHz = kC4Hz;
      for (const auto& p : pitchCandidates)
      {
        accW += (double) p.weight;
        if (accW >= 0.5 * totalW)
        {
          medHz = p.hz;
          break;
        }
      }

      double clusterW = 0.0;
      for (const auto& p : pitchCandidates)
      {
        if (std::abs (12.0f * std::log2 (p.hz / std::max (1.0f, medHz))) <= 1.5f)
          clusterW += (double) p.weight;
      }

      if (clusterW >= 0.62 * totalW && medHz >= 55.0f && medHz <= 750.0f)
        globalRootHz = medHz;
    }

    float minB = 1.0f, maxB = 0.0f;
    for (const auto& f : cloud)
    {
      minB = std::min (minB, f.brightness);
      maxB = std::max (maxB, f.brightness);
    }
    const float bSpan = std::max (0.04f, maxB - minB);

    // Asignar color, posicion y extraer banco de parciales estereo para cada fragmento
    for (int i = 0; i < (int) cloud.size(); ++i)
    {
      auto& f = cloud[(size_t) i];
      f.refFreqHz = globalRootHz;

      const float normB = std::clamp ((f.brightness - minB) / bSpan, 0.0f, 1.0f);
      const float hue = std::fmod (0.02f + normB * 0.52f + f.sourcePos01 * 0.34f
                    + std::fmod ((float) i * 0.6180339f, 1.0f) * 0.14f, 1.0f);
      const float sat = std::clamp (0.94f - f.noisiness * 0.24f, 0.68f, 0.98f);
      const float val = std::clamp (0.72f + f.energy * 0.28f, 0.68f, 1.0f);
      f.colour = juce::Colour::fromHSV (hue, sat, val, 1.0f);

      const float jitterY = 0.055f * std::sin ((float) i * 2.39996f);
      const float jitterX = 0.030f * std::cos ((float) i * 1.73205f);
      f.cloudX = std::clamp (0.07f + 0.86f * f.sourcePos01 + jitterX, 0.06f, 0.94f);
      f.cloudY = std::clamp (0.14f + 0.72f * (1.0f - normB) + jitterY, 0.12f, 0.88f);
      f.cloudZ = std::clamp (0.15f + 0.70f * std::fmod ((float) i * 0.381966f + f.noisiness * 0.2f, 1.0f), 0.10f, 0.95f);

      extractStereoPartials (f, i);
    }

    // Descartar fragmentos que no hayan producido parciales validos para evitar nodos mudos
    cloud.erase (std::remove_if (cloud.begin(), cloud.end(),
                  [] (const Fragment& f) { return f.partials.empty(); }),
          cloud.end());
    for (int i = 0; i < (int) cloud.size(); ++i)
      cloud[(size_t) i].id = i;

    separateCloudOrbs (cloud);
    return cloud;
  }

  // Hornea instantaneamente los parciales del nodo aplicando STRAIGHTEN y DETAIL (0 FFTs, 0 fugas de audio)
  inline std::shared_ptr<const BakedAudio> bakeAudio (const Fragment& frag, int cloudIdx,
                            float straighten, float detail,
                            uint64_t generation = 0)
  {
    auto audio = std::make_shared<BakedAudio>();
    audio->generation = generation;
    audio->cloudIndex = cloudIdx;
    audio->straighten = straighten;
    audio->detail = detail;
    audio->refFreqHz = frag.refFreqHz;
    audio->bakedSampleRate = frag.sampleRate > 0.0f ? frag.sampleRate : 44100.0f;
    audio->isStereo = frag.hasStereo;

    double lowN = 0.0, highN = 0.0;
    for (int b = 0; b < kNumNoiseBands; ++b)
    {
      if (b < kNumNoiseBands / 2) lowN  += (double) frag.noiseEnv[(size_t) b];
      else                        highN += (double) frag.noiseEnv[(size_t) b];
    }
    const double totN = std::max (1.0e-5, lowN + highN);
    audio->noiseBright = std::clamp ((float) (highN / totN) * (0.45f + 0.75f * detail), 0.05f, 0.98f);
    audio->noiseWarmth = std::clamp ((float) (lowN  / totN), 0.1f, 0.95f);

    const int totalP = std::min (kMaxPartials, (int) frag.partials.size());
    if (totalP <= 0)
    {
      // Respaldo senoidal seguro si el fragmento no tuviera parciales
      BakedPartial bp;
      bp.freqRatio = 1.0f;
      bp.ampL = 0.36f;
      bp.ampR = 0.36f;
      audio->partials.push_back (bp);
      audio->resRatio[0] = 1.0f;
      audio->resGainL[0] = 1.0f;
      audio->resGainR[0] = 1.0f;
      audio->activeResonators = 1;
      return audio;
    }

    const float st = std::clamp (straighten, 0.0f, 1.0f);
    const float dt = std::clamp (detail, 0.0f, 1.0f);

    // 1. Preparar parciales con STRAIGHTEN (cuantizacion musical preservando acordes + aplanamiento tipo wavetable)
    std::vector<BakedPartial> work ((size_t) totalP);
    std::vector<float> avgAmp ((size_t) totalP, 0.0f);

    for (int k = 0; k < totalP; ++k)
    {
      const auto& rp = frag.partials[(size_t) k];
      float ratioOut = rp.freqRatio;

      if (st > 0.002f)
      {
        const float semi = 12.0f * std::log2 (std::max (0.05f, rp.freqRatio));
        const float qSemiRatio = std::exp2 (std::round (semi) / 12.0f);
        const float qHarmRatio = std::max (1.0f, std::round (rp.freqRatio));
        const float targetRatio = (rp.freqRatio < 4.2f)
          ? qSemiRatio
          : ((std::abs (rp.freqRatio - qHarmRatio) < std::abs (rp.freqRatio - qSemiRatio) * 1.15f)
            ? qHarmRatio : qSemiRatio);
        const float pull = st * (1.35f - 0.35f * st);
        ratioOut = rp.freqRatio + (targetRatio - rp.freqRatio) * pull;
      }

      // Aplanamiento progresivo del espectro sin borrar el caracter/acordes
      const float meanA = 0.5f * (rp.ampL + rp.ampR);
      const float flatRatio = (meanA > 1.0e-6f && st > 0.002f)
        ? std::pow (meanA, -0.36f * st)
        : 1.0f;

      float aL = rp.ampL * flatRatio;
      float aR = rp.ampR * flatRatio;

      // Suavizar contraste extremo L/R y dispersion de fase hacia wavetable enfocada cuando STRAIGHTEN -> 1
      if (st > 0.002f)
      {
        const float midA = 0.5f * (aL + aR);
        const float panKeep = 1.0f - 0.35f * st;
        aL = midA + (aL - midA) * panKeep;
        aR = midA + (aR - midA) * panKeep;
      }

      // DETAIL por parciales: Indice 0 = senoidal pura fundamental; 1..N-1 desaparecen progresivamente
      float detW = 0.0f;
      if (k == 0)
      {
        detW = 1.0f;
      }
      else if (dt > 0.004f)
      {
        if (totalP <= 1)
        {
          detW = 1.0f;
        }
        else
        {
          const float cut = dt * (float) (totalP - 1);
          const float rawW = std::clamp (cut - (float) (k - 1), 0.0f, 1.0f);
          detW = rawW * rawW * (3.0f - 2.0f * rawW);
        }
      }

      aL *= detW;
      aR *= detW;

      const float phDiff = rp.stereoPhase * (1.0f - 0.72f * st);
      const float initPh = rp.initPhase * (1.0f - 0.35f * st);
      work[(size_t) k].freqRatio   = ratioOut;
      work[(size_t) k].ampL        = aL;
      work[(size_t) k].ampR        = aR;
      work[(size_t) k].cosDPhi     = std::cos (phDiff);
      work[(size_t) k].sinDPhi     = std::sin (phDiff);
      work[(size_t) k].initPhase   = initPh;
      work[(size_t) k].initPhase32 = (uint32_t) ((double) initPh * (4294967296.0 / kTwoPiD));
      avgAmp[(size_t) k] = 0.5f * (aL + aR);
    }

    // Fusionar duplicados muy cercanos que puedan haber convergido al subir STRAIGHTEN (0 batidos)
    for (int a = 0; a < totalP; ++a)
    {
      if (avgAmp[(size_t) a] <= 1.0e-6f)
        continue;
      for (int b = a + 1; b < totalP; ++b)
      {
        if (avgAmp[(size_t) b] <= 1.0e-6f)
          continue;
        const float rA = work[(size_t) a].freqRatio;
        const float rB = work[(size_t) b].freqRatio;
        if (std::abs (rA - rB) < std::max (0.045f, 0.025f * std::min (rA, rB)))
        {
          work[(size_t) a].ampL = std::hypot (work[(size_t) a].ampL, work[(size_t) b].ampL);
          work[(size_t) a].ampR = std::hypot (work[(size_t) a].ampR, work[(size_t) b].ampR);
          work[(size_t) b].ampL = 0.0f;
          work[(size_t) b].ampR = 0.0f;
          avgAmp[(size_t) b] = 0.0f;
        }
      }
    }

    // Recortar solo la cola apagada al final para mantener intactos los indices de fase durante barridos en vivo
    int activeEnd = 1;
    for (int k = totalP - 1; k >= 1; --k)
    {
      if (work[(size_t) k].ampL > 1.0e-5f || work[(size_t) k].ampR > 1.0e-5f)
      {
        activeEnd = k + 1;
        break;
      }
    }
    work.resize ((size_t) activeEnd);

    // Normalizar energia RMS de salida (0.36 RMS con detalle maximo, 0.27 RMS senoidal pura limpia)
    double sumSq = 0.0;
    for (const auto& bp : work)
      sumSq += 0.5 * ((double) bp.ampL * (double) bp.ampL + (double) bp.ampR * (double) bp.ampR);
    const float targetRms = 0.36f * (0.72f + 0.28f * frag.energy) * (0.75f + 0.25f * dt);
    const float normGain = (sumSq > 1.0e-12) ? (targetRms / (float) std::sqrt (sumSq)) : 0.0f;

    for (auto& bp : work)
    {
      bp.ampL *= normGain;
      bp.ampR *= normGain;
    }

    // Elegir hasta kNoiseResonators parciales principales para la sintesis NOISE afinada por teclado
    std::array<int, kNoiseResonators> topIdx {};
    topIdx.fill (-1);
    int resCount = 0;

    // Indice 0 (fundamental) siempre entra como primer resonador afinado
    topIdx[0] = 0;
    resCount = 1;

    std::vector<int> order ((size_t) activeEnd);
    for (int k = 0; k < activeEnd; ++k)
      order[(size_t) k] = k;
    if (activeEnd > 2)
    {
      std::sort (order.begin() + 1, order.end(), [&] (int a, int b)
      {
        const float ma = work[(size_t) a].ampL * work[(size_t) a].ampL + work[(size_t) a].ampR * work[(size_t) a].ampR;
        const float mb = work[(size_t) b].ampL * work[(size_t) b].ampL + work[(size_t) b].ampR * work[(size_t) b].ampR;
        return ma > mb;
      });
    }
    for (int idxPos = 1; idxPos < activeEnd && resCount < kNoiseResonators; ++idxPos)
    {
      const int pk = order[(size_t) idxPos];
      if (work[(size_t) pk].ampL > 1.0e-4f || work[(size_t) pk].ampR > 1.0e-4f)
        topIdx[(size_t) (resCount++)] = pk;
    }

    double resEnergy = 0.0;
    for (int r = 0; r < resCount; ++r)
    {
      const auto& bp = work[(size_t) topIdx[(size_t) r]];
      audio->resRatio[(size_t) r] = bp.freqRatio;
      audio->resGainL[(size_t) r] = bp.ampL;
      audio->resGainR[(size_t) r] = bp.ampR;
      resEnergy += 0.5 * ((double) bp.ampL * (double) bp.ampL + (double) bp.ampR * (double) bp.ampR);
    }
    const float resNorm = (resEnergy > 1.0e-12) ? (1.0f / (float) std::sqrt (resEnergy)) : 1.0f;
    for (int r = 0; r < resCount; ++r)
    {
      audio->resGainL[(size_t) r] *= resNorm;
      audio->resGainR[(size_t) r] *= resNorm;
    }
    audio->activeResonators = resCount;
    audio->partials = std::move (work);
    return audio;
  }

  inline BakedNode bakeNode (const Fragment& frag, const TimelineNode& node, uint64_t generation = 0)
  {
    BakedNode out;
    out.timelinePos = node.timelinePos;
    out.level       = node.level;
    out.pitchSemis  = node.pitchSemis;
    out.pitchRatio  = std::exp2 (node.pitchSemis / 12.0f);
    out.noiseAmt    = node.noise;
    out.organicAmt  = node.organic;
    out.pan         = node.pan;
    out.audio       = bakeAudio (frag, node.cloudIndex, node.straighten, node.detail, generation);
    return out;
  }

  // Almacen de la nube + linea temporal por capa (A y B)
  class FrakmentsStore
  {
  public:
    std::function<void (std::shared_ptr<const Snapshot>)> onSnapshotReady;
    std::function<void (const Fragment&)> onPreviewStart;
    std::function<void()> onPreviewStop;

    FrakmentsStore()
    {
      resetToDefault();
    }

    void resetToDefault()
    {
      ++cloudGeneration;
      cloud = createDefaultCloud();
      sampleName = "ABYSSAL DEFAULT";
      samplePath.clear();
      autoPopulateFour();
    }

    bool loadFromSamplerData (const SamplerData& data, const juce::String& fullPath)
    {
      auto analyzed = analyzeSampleToCloud (data);
      if (analyzed.empty())
        return false;

      ++cloudGeneration;
      cloud = std::move (analyzed);
      sampleName = data.name;
      samplePath = fullPath;
      autoPopulateFour();
      return true;
    }

    // Guarda un fragmento/grano como texto compacto .frkgrain (independiente de la muestra original)
    static juce::String serialiseFragment (const Fragment& f, const juce::String& grainName = {})
    {
      std::string safeName = grainName.isNotEmpty() ? grainName.toStdString() : std::string ("GRAIN");
      for (char& ch : safeName)
        if (ch == '|' || ch == '\n' || ch == '\r') ch = '_';

      juce::String s;
      s << "FRKGRAIN_V1|" << juce::String (safeName) << "\n";
      s << f.refFreqHz << "," << f.sampleRate << "," << f.brightness << "," << f.noisiness << ","
       << f.energy << "," << (f.hasStereo ? 1 : 0) << ","
       << juce::String (std::to_string ((uint32_t) f.colour.getARGB())) << "\n";
      for (int b = 0; b < kNumNoiseBands; ++b)
        s << (b > 0 ? "," : "") << f.noiseEnv[(size_t) b];
      s << "\n";
      const int np = std::min (kMaxPartials, (int) f.partials.size());
      s << np << "\n";
      for (int i = 0; i < np; ++i)
      {
        const auto& p = f.partials[(size_t) i];
        s << p.freqRatio << "," << p.ampL << "," << p.ampR << "," << p.stereoPhase << "," << p.initPhase << "\n";
      }
      return s;
    }

    static bool deserialiseFragment (const juce::String& text, Fragment& outFrag, juce::String* outName = nullptr)
    {
      const auto lines = juce::StringArray::fromTokens (text, "\r\n", "");
      if (lines.size() < 4)
        return false;

      const std::string headerLine = lines[0].toStdString();
      if (headerLine.rfind ("FRKGRAIN_V1|", 0) != 0)
        return false;

      if (outName != nullptr)
        *outName = juce::String (headerLine.substr (12));

      const auto hdr = juce::StringArray::fromTokens (lines[1], ",", "");
      if (hdr.size() < 7)
        return false;

      Fragment f;
      f.refFreqHz  = std::clamp (hdr[0].getFloatValue(), 20.0f, 2000.0f);
      f.sampleRate = std::clamp (hdr[1].getFloatValue(), 8000.0f, 384000.0f);
      f.brightness = std::clamp (hdr[2].getFloatValue(), 0.0f, 1.0f);
      f.noisiness  = std::clamp (hdr[3].getFloatValue(), 0.0f, 1.0f);
      f.energy     = std::clamp (hdr[4].getFloatValue(), 0.05f, 1.0f);
      f.hasStereo  = (hdr[5].getIntValue() != 0);
      f.colour     = juce::Colour ((uint32_t) std::strtoul (hdr[6].toRawUTF8(), nullptr, 10));

      const auto nEnv = juce::StringArray::fromTokens (lines[2], ",", "");
      for (int b = 0; b < kNumNoiseBands && b < nEnv.size(); ++b)
        f.noiseEnv[(size_t) b] = std::clamp (nEnv[b].getFloatValue(), 0.0f, 1.0f);

      const int np = std::clamp (lines[3].getIntValue(), 0, kMaxPartials);
      f.partials.reserve ((size_t) np);
      for (int i = 0; i < np && (4 + i) < lines.size(); ++i)
      {
        const auto cols = juce::StringArray::fromTokens (lines[4 + i], ",", "");
        if (cols.size() < 5)
          continue;
        RawPartial rp;
        rp.freqRatio   = std::clamp (cols[0].getFloatValue(), 0.1f, 64.0f);
        rp.ampL        = std::max (0.0f, cols[1].getFloatValue());
        rp.ampR        = std::max (0.0f, cols[2].getFloatValue());
        rp.stereoPhase = cols[3].getFloatValue();
        rp.initPhase   = cols[4].getFloatValue();
        f.partials.push_back (rp);
      }
      if (f.partials.empty())
        return false;

      outFrag = std::move (f);
      return true;
    }

    // Inserta un grano .frkgrain en la nube y en la linea temporal (manteniendo la nube existente)
    int importCustomGrain (Fragment frag, float timelinePos01 = -1.0f)
    {
      if (frag.partials.empty())
        return selectedNode;

      ++cloudGeneration;
      const int newCid = (int) cloud.size();
      frag.id = newCid;
      const float golden = std::fmod ((float) newCid * 0.6180339f, 1.0f);
      frag.cloudX = std::clamp (0.12f + 0.76f * golden, 0.08f, 0.92f);
      frag.cloudY = std::clamp (0.16f + 0.68f * (1.0f - frag.brightness), 0.12f, 0.88f);
      frag.cloudZ = 0.75f;
      cloud.push_back (std::move (frag));
      separateCloudOrbs (cloud);

      const float pos = (timelinePos01 >= 0.0f && timelinePos01 <= 1.0f)
        ? timelinePos01
        : ((selectedNode >= 0 && selectedNode < (int) nodes.size()) ? nodes[(size_t) selectedNode].timelinePos : 0.5f);

      if ((int) nodes.size() < kMaxTimelineNodes)
        return addNode (newCid, pos);

      if (selectedNode >= 0 && selectedNode < (int) nodes.size())
      {
        nodes[(size_t) selectedNode].cloudIndex = newCid;
        nodes[(size_t) selectedNode].colour = cloud[(size_t) newCid].colour;
        rebake();
      }
      return selectedNode;
    }

    void startOrbPreview (int cloudIdx)
    {
      if (cloud.empty() || ! onPreviewStart)
        return;

      const int ci = juce::jlimit (0, (int) cloud.size() - 1, cloudIdx);
      onPreviewStart (cloud[(size_t) ci]);
    }

    void stopOrbPreview()
    {
      if (onPreviewStop)
        onPreviewStop();
    }

    void autoPopulateFour()
    {
      nodes.clear();
      if (cloud.empty())
      {
        rebake();
        return;
      }

      static constexpr float kPos[4] = { 0.04f, 0.35f, 0.67f, 0.96f };
      for (int i = 0; i < 4; ++i)
      {
        const int idx = ((int) cloud.size() == 1) ? 0
          : (int) std::round ((double) i / 3.0 * (double) (cloud.size() - 1));
        TimelineNode n;
        n.cloudIndex  = idx;
        n.timelinePos = kPos[i];
        n.level       = 1.0f;
        n.pitchSemis  = 0.0f;
        n.straighten  = 0.0f;
        n.detail      = 1.0f;
        n.noise       = 0.0f;
        n.organic     = 0.0f;
        n.pan         = 0.0f;
        n.colour      = cloud[(size_t) idx].colour;
        nodes.push_back (n);
      }
      selectedNode = 0;
      rebake();
    }

    void randomizeTimeline (uint32_t seed)
    {
      if (cloud.empty())
        return;

      juce::Random rng ((juce::int64) seed);
      nodes.clear();
      const int count = 3 + rng.nextInt (4);
      for (int i = 0; i < count; ++i)
      {
        const int idx = rng.nextInt ((int) cloud.size());
        TimelineNode n;
        n.cloudIndex  = idx;
        n.timelinePos = (count == 1) ? 0.5f : std::clamp ((float) i / (float) (count - 1) + (rng.nextFloat() - 0.5f) * 0.08f, 0.02f, 0.98f);
        n.level       = 0.82f + rng.nextFloat() * 0.25f;
        static constexpr float kMusicalPitches[5] = { -12.0f, 0.0f, 0.0f, 0.0f, 12.0f };
        n.pitchSemis  = kMusicalPitches[rng.nextInt (5)];
        n.straighten  = rng.nextFloat() * 0.35f;
        n.detail      = 0.72f + rng.nextFloat() * 0.28f;
        n.noise       = rng.nextFloat() * 0.12f;
        n.organic     = rng.nextFloat() * 0.35f;
        n.pan         = (rng.nextFloat() - 0.5f) * 0.70f;
        n.colour      = cloud[(size_t) idx].colour;
        nodes.push_back (n);
      }
      sortAndTrack (0);
      rebake();
    }

    int addNode (int cloudIdx, float pos01)
    {
      if (cloud.empty() || (int) nodes.size() >= kMaxTimelineNodes)
        return selectedNode;

      const int ci = juce::jlimit (0, (int) cloud.size() - 1, cloudIdx);
      TimelineNode n;
      n.cloudIndex  = ci;
      n.timelinePos = juce::jlimit (0.0f, 1.0f, pos01);
      n.colour      = cloud[(size_t) ci].colour;
      nodes.push_back (n);
      const int newIdx = (int) nodes.size() - 1;
      sortAndTrack (newIdx);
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

    void updateSelectedNode (float level, float pitchSemis, float straighten,
                float detail, float noise, float organic)
    {
      if (selectedNode < 0 || selectedNode >= (int) nodes.size())
        return;
      auto& n = nodes[(size_t) selectedNode];
      n.level      = juce::jlimit (0.0f, 1.5f, level);
      n.pitchSemis = juce::jlimit (-24.0f, 24.0f, pitchSemis);
      n.straighten = juce::jlimit (0.0f, 1.0f, straighten);
      n.detail     = juce::jlimit (0.0f, 1.0f, detail);
      n.noise      = juce::jlimit (0.0f, 1.0f, noise);
      n.organic    = juce::jlimit (0.0f, 1.0f, organic);
      rebake();
    }

    void updateSelectedNode (float level, float pitchSemis, float straighten,
                float detail, float noise, float organic, float pan)
    {
      if (selectedNode < 0 || selectedNode >= (int) nodes.size())
        return;
      auto& n = nodes[(size_t) selectedNode];
      n.level      = juce::jlimit (0.0f, 1.5f, level);
      n.pitchSemis = juce::jlimit (-24.0f, 24.0f, pitchSemis);
      n.straighten = juce::jlimit (0.0f, 1.0f, straighten);
      n.detail     = juce::jlimit (0.0f, 1.0f, detail);
      n.noise      = juce::jlimit (0.0f, 1.0f, noise);
      n.organic    = juce::jlimit (0.0f, 1.0f, organic);
      n.pan        = juce::jlimit (-1.0f, 1.0f, pan);
      rebake();
    }

    void updateSelectedNodePan (float pan)
    {
      if (selectedNode < 0 || selectedNode >= (int) nodes.size())
        return;
      nodes[(size_t) selectedNode].pan = juce::jlimit (-1.0f, 1.0f, pan);
      rebake();
    }

    void selectNode (int idx)
    {
      if (nodes.empty()) { selectedNode = -1; return; }
      selectedNode = juce::jlimit (0, (int) nodes.size() - 1, idx);
      uiRev.fetch_add (1, std::memory_order_relaxed);
    }

    int getSelectedNodeIndex() const { return selectedNode; }
    const TimelineNode* getSelectedNode() const
    {
      if (selectedNode >= 0 && selectedNode < (int) nodes.size())
        return &nodes[(size_t) selectedNode];
      return nullptr;
    }

    const std::vector<Fragment>& getCloud() const { return cloud; }
    const std::vector<TimelineNode>& getNodes() const { return nodes; }
    const juce::String& getSampleName() const { return sampleName; }
    const juce::String& getSamplePath() const { return samplePath; }
    std::shared_ptr<const Snapshot> getSnapshot() const { return snapshot; }
    uint32_t getUiRevision() const { return uiRev.load (std::memory_order_relaxed); }
    uint64_t getCloudGeneration() const { return cloudGeneration; }

    juce::String serialiseNodes() const
    {
      juce::String s;
      for (size_t i = 0; i < nodes.size(); ++i)
      {
        const auto& n = nodes[i];
        if (i > 0) s << ";";
        s << n.cloudIndex << "," << n.timelinePos << "," << n.level << ","
         << n.pitchSemis << "," << n.straighten << "," << n.detail << ","
         << n.noise << "," << n.organic << "," << n.pan;
      }
      return s;
    }

    void deserialiseNodes (const juce::String& text)
    {
      if (text.isEmpty() || cloud.empty())
        return;

      std::vector<TimelineNode> parsed;
      const auto rows = juce::StringArray::fromTokens (text, ";", "");
      for (const auto& row : rows)
      {
        const auto cols = juce::StringArray::fromTokens (row, ",", "");
        if (cols.size() < 8)
          continue;
        TimelineNode n;
        n.cloudIndex  = juce::jlimit (0, (int) cloud.size() - 1, cols[0].getIntValue());
        n.timelinePos = juce::jlimit (0.0f, 1.0f, cols[1].getFloatValue());
        n.level       = juce::jlimit (0.0f, 1.5f, cols[2].getFloatValue());
        n.pitchSemis  = juce::jlimit (-24.0f, 24.0f, cols[3].getFloatValue());
        n.straighten  = juce::jlimit (0.0f, 1.0f, cols[4].getFloatValue());
        n.detail      = juce::jlimit (0.0f, 1.0f, cols[5].getFloatValue());
        n.noise       = juce::jlimit (0.0f, 1.0f, cols[6].getFloatValue());
        n.organic     = juce::jlimit (0.0f, 1.0f, cols[7].getFloatValue());
        n.pan         = (cols.size() >= 9) ? juce::jlimit (-1.0f, 1.0f, cols[8].getFloatValue()) : 0.0f;
        n.colour      = cloud[(size_t) n.cloudIndex].colour;
        parsed.push_back (n);
      }
      if (! parsed.empty())
      {
        nodes = std::move (parsed);
        sortAndTrack (0);
        rebake();
      }
    }

    DisplayState display;

  private:
    void sortAndTrack (int trackIdx)
    {
      if (nodes.empty()) { selectedNode = -1; return; }
      for (size_t i = 0; i < nodes.size(); ++i)
        nodes[i].colour = cloud[(size_t) juce::jlimit (0, (int) cloud.size() - 1, nodes[i].cloudIndex)].colour;

      const auto targetPos = nodes[(size_t) juce::jlimit (0, (int) nodes.size() - 1, trackIdx)].timelinePos;
      const int targetCid  = nodes[(size_t) juce::jlimit (0, (int) nodes.size() - 1, trackIdx)].cloudIndex;

      std::sort (nodes.begin(), nodes.end(), [] (const TimelineNode& a, const TimelineNode& b)
      {
        return a.timelinePos < b.timelinePos;
      });

      selectedNode = 0;
      for (int i = 0; i < (int) nodes.size(); ++i)
      {
        if (std::abs (nodes[(size_t) i].timelinePos - targetPos) < 1.0e-5f
          && nodes[(size_t) i].cloudIndex == targetCid)
        {
          selectedNode = i;
          break;
        }
      }
    }

    void rebake()
    {
      auto next = std::make_shared<Snapshot>();
      next->cloudGeneration = cloudGeneration;
      next->nodes.reserve (nodes.size());

      const auto prevSnap = snapshot;
      const bool canReusePrev = (prevSnap != nullptr && prevSnap->cloudGeneration == cloudGeneration);

      for (const auto& n : nodes)
      {
        if (cloud.empty()) break;
        const int ci = juce::jlimit (0, (int) cloud.size() - 1, n.cloudIndex);

        std::shared_ptr<const BakedAudio> reusedAudio;
        if (canReusePrev)
        {
          for (const auto& prevNode : prevSnap->nodes)
          {
            if (prevNode.audio != nullptr
              && prevNode.audio->generation == cloudGeneration
              && prevNode.audio->cloudIndex == ci
              && std::abs (prevNode.audio->straighten - n.straighten) < 1.0e-4f
              && std::abs (prevNode.audio->detail - n.detail) < 1.0e-4f)
            {
              reusedAudio = prevNode.audio;
              break;
            }
          }
        }

        BakedNode bn;
        bn.timelinePos = n.timelinePos;
        bn.level       = n.level;
        bn.pitchSemis  = n.pitchSemis;
        bn.pitchRatio  = std::exp2 (n.pitchSemis / 12.0f);
        bn.noiseAmt    = n.noise;
        bn.organicAmt  = n.organic;
        bn.pan         = n.pan;
        bn.audio       = (reusedAudio != nullptr)
                  ? reusedAudio
                  : bakeAudio (cloud[(size_t) ci], ci, n.straighten, n.detail, cloudGeneration);

        next->nodes.push_back (std::move (bn));
      }

      snapshot = next;
      uiRev.fetch_add (1, std::memory_order_relaxed);
      if (onSnapshotReady)
        onSnapshotReady (next);
    }

    std::vector<Fragment> cloud;
    std::vector<TimelineNode> nodes;
    int selectedNode = 0;
    uint64_t cloudGeneration = 0;
    juce::String sampleName;
    juce::String samplePath;
    std::shared_ptr<const Snapshot> snapshot;
    std::atomic<uint32_t> uiRev { 1 };
  };

  // Oscilador de parciales estereo de ultra bajo consumo (estilo Abyss) sin efecto woble/wha-wha
  class FrakmentsOscillator
  {
  public:
    void prepare (double sr)
    {
      sampleRate = sr > 0.0 ? sr : 44100.0;
      dlyBaseA = std::clamp ((float) (sampleRate * 0.0087), 32.0f, (float) (kOrgDelayLen - 256));
      dlyBaseB = std::clamp ((float) (sampleRate * 0.0151), 48.0f, (float) (kOrgDelayLen - 256));
      dlyDepth = std::clamp ((float) (sampleRate * 0.00048), 3.0f, 64.0f);
      orgLfoIncA = 0.36 / sampleRate;
      orgLfoIncB = 0.53 / sampleRate;
      reset (0.0f);
    }

    void reset (float startPhase01)
    {
      const uint32_t basePh32 = (uint32_t) (std::fmod (std::max (0.0f, startPhase01), 1.0f) * 4294967296.0);
      for (int ni = 0; ni < kMaxTimelineNodes; ++ni)
      {
        const uint32_t nodeOff = (uint32_t) ((uint64_t) ni * 734003317ULL);
        for (int pk = 0; pk < kMaxPartials; ++pk)
        {
          const uint32_t pOff = (uint32_t) ((uint64_t) pk * 2654435761ULL);
          nodePhases[(size_t) ni][(size_t) pk] = basePh32 + nodeOff + pOff;
        }
      }
      nodeGains.fill (0.0f);
      hasInitGains = false;
      blockPos = kSubBlock;
      blockLen = kSubBlock;
      blockL.fill (0.0f);
      blockR.fill (0.0f);

      orgPhaseA = (double) startPhase01;
      orgPhaseB = std::fmod ((double) startPhase01 + 0.37, 1.0);
      shimmerPh = (double) startPhase01 * 0.5;
      orgSideLp = 0.0f;
      dlyWrite = 0;
      dlyBufL.fill (0.0f);
      dlyBufR.fill (0.0f);

      rngState = 0x9e3779b9u ^ (uint32_t) (startPhase01 * 65535.0f + 1.0f);
      for (auto& st : svfState)
      {
        st.ic1L = st.ic2L = 0.0f;
        st.ic1R = st.ic2R = 0.0f;
      }
    }

    void processStereoSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
                 float& outL, float& outR, float decaySec = 0.45f) noexcept
    {
      if (snap == nullptr || snap->nodes.empty() || baseDt <= 0.0)
      {
        outL = 0.0f;
        outR = 0.0f;
        return;
      }

      if (blockPos >= blockLen)
      {
        renderSubBlock (snap, pos01, baseDt, voiceSeed, decaySec, kSubBlock);
        blockPos = 0;
        blockLen = kSubBlock;
      }

      outL = blockL[(size_t) blockPos];
      outR = blockR[(size_t) blockPos];
      ++blockPos;
    }

    void processStereoSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
                 double& outL, double& outR, float decaySec = 0.45f) noexcept
    {
      float fL = 0.0f, fR = 0.0f;
      processStereoSample (snap, pos01, baseDt, voiceSeed, fL, fR, decaySec);
      outL = (double) fL;
      outR = (double) fR;
    }

    float processSample (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
              float decaySec = 0.45f) noexcept
    {
      float sL = 0.0f, sR = 0.0f;
      processStereoSample (snap, pos01, baseDt, voiceSeed, sL, sR, decaySec);
      return 0.5f * (sL + sR);
    }

    void processChunk (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
             float* outL, float* outR, int numSamples, float decaySec = 0.45f) noexcept
    {
      if (numSamples <= 0)
        return;
      if (snap == nullptr || snap->nodes.empty() || baseDt <= 0.0)
      {
        std::fill (outL, outL + numSamples, 0.0f);
        if (outR != nullptr)
          std::fill (outR, outR + numSamples, 0.0f);
        return;
      }

      int pos = 0;
      while (pos < numSamples)
      {
        if (blockPos >= blockLen)
        {
          renderSubBlock (snap, pos01, baseDt, voiceSeed, decaySec, kSubBlock);
          blockPos = 0;
          blockLen = kSubBlock;
        }
        const int take = std::min (numSamples - pos, blockLen - blockPos);
        for (int s = 0; s < take; ++s)
        {
          const float l = blockL[(size_t) (blockPos + s)];
          const float r = blockR[(size_t) (blockPos + s)];
          if (outR != nullptr)
          {
            outL[pos + s] = l;
            outR[pos + s] = r;
          }
          else
          {
            outL[pos + s] = 0.5f * (l + r);
          }
        }
        blockPos += take;
        pos += take;
      }
    }

  private:
    struct SvFState
    {
      float ic1L = 0.0f, ic2L = 0.0f;
      float ic1R = 0.0f, ic2R = 0.0f;
    };

    void renderSubBlock (const Snapshot* snap, float pos01, double baseDt, double voiceSeed,
              float decaySec, int nSamp) noexcept
    {
      const auto& nodes = snap->nodes;
      const int count = std::min (kMaxTimelineNodes, (int) nodes.size());

      int idxA = 0, idxB = 0;
      float interpT = 0.0f;

      if (count == 1 || pos01 <= nodes[0].timelinePos)
      {
        idxA = idxB = 0;
      }
      else if (pos01 >= nodes[(size_t) (count - 1)].timelinePos)
      {
        idxA = idxB = count - 1;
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
            interpT = std::clamp ((pos01 - nodes[(size_t) idxA].timelinePos) / span, 0.0f, 1.0f);
            break;
          }
        }
      }

      const float wA = (idxA == idxB) ? 1.0f : std::cos (interpT * 1.5707963f);
      const float wB = (idxA == idxB) ? 0.0f : std::sin (interpT * 1.5707963f);

      std::array<float, kMaxTimelineNodes> targetW {};
      targetW[(size_t) idxA] = wA;
      if (idxB != idxA)
        targetW[(size_t) idxB] = wB;

      std::array<float, kMaxTimelineNodes> startGains = nodeGains;
      if (! hasInitGains)
      {
        for (int i = 0; i < count; ++i)
          nodeGains[(size_t) i] = targetW[(size_t) i];
        for (int i = count; i < kMaxTimelineNodes; ++i)
          nodeGains[(size_t) i] = 0.0f;
        startGains = nodeGains;
        hasInitGains = true;
      }
      else
      {
        const double clampedDec = std::max (0.008, (double) decaySec);
        const double tauIn  = std::clamp (clampedDec * 0.25, 0.008, 0.22);
        const double tauOut = clampedDec * 0.42;
        const float cIn  = (float) (1.0 - std::exp (-(double) nSamp / (tauIn  * sampleRate)));
        const float cOut = (float) (1.0 - std::exp (-(double) nSamp / (tauOut * sampleRate)));

        for (int i = 0; i < count; ++i)
        {
          const float tg = targetW[(size_t) i];
          float& g = nodeGains[(size_t) i];
          const float coef = (tg >= g) ? cIn : cOut;
          g += (tg - g) * coef;
        }
        for (int i = count; i < kMaxTimelineNodes; ++i)
          nodeGains[(size_t) i] *= (1.0f - cOut);
      }

      double sumSqStart = 0.0, sumSqEnd = 0.0;
      for (int i = 0; i < count; ++i)
      {
        sumSqStart += (double) startGains[(size_t) i] * (double) startGains[(size_t) i];
        sumSqEnd   += (double) nodeGains[(size_t) i]  * (double) nodeGains[(size_t) i];
      }
      const float normStart = (sumSqStart > 1.0) ? (1.0f / (float) std::sqrt (sumSqStart)) : 1.0f;
      const float normEnd   = (sumSqEnd   > 1.0) ? (1.0f / (float) std::sqrt (sumSqEnd))   : 1.0f;

      // Compactar nodos activos (normalmente solo 1 o 2 en toda la linea temporal)
      constexpr int kMaxAct = 8;
      std::array<int, kMaxAct> actIdx {};
      std::array<float, kMaxAct> actG0 {};
      std::array<float, kMaxAct> actG1 {};
      int numAct = 0;

      for (int i = 0; i < count; ++i)
      {
        const float g0 = startGains[(size_t) i] * normStart;
        const float g1 = nodeGains[(size_t) i]  * normEnd;
        if (g0 > 0.0005f || g1 > 0.0005f)
        {
          if (numAct < kMaxAct)
          {
            actIdx[(size_t) numAct] = i;
            actG0[(size_t) numAct]  = g0;
            actG1[(size_t) numAct]  = g1;
            ++numAct;
          }
        }
      }

      blockL.fill (0.0f);
      blockR.fill (0.0f);
      if (numAct == 0)
        return;

      const auto& nA = nodes[(size_t) idxA];
      const auto& nB = nodes[(size_t) idxB];
      const float noiseAmtEff = std::clamp (nA.noiseAmt + (nB.noiseAmt - nA.noiseAmt) * interpT, 0.0f, 1.0f);
      const float orgAmtEff   = std::clamp (nA.organicAmt + (nB.organicAmt - nA.organicAmt) * interpT, 0.0f, 1.0f);

      const float tonalMix = std::cos (noiseAmtEff * 1.5707963f);
      const float noiseMix = std::sin (noiseAmtEff * 1.5707963f);

      // Actualizar fase de shimmer estereo constante en potencia cuando ORGANIC > 0
      shimmerPh += (0.28 + 0.11 * voiceSeed) * (double) nSamp / sampleRate;
      if (shimmerPh >= 1.0)
        shimmerPh -= 1.0;

      const float* lut = getSineLut().data();

      // Arreglos SIMD-amigables (alineados 16/32 bytes) para banco vectorial de 4 parciales en paralelo
      alignas (32) float cArr[kMaxPartials];
      alignas (32) float sArr[kMaxPartials];
      alignas (32) float cosWArr[kMaxPartials];
      alignas (32) float sinWArr[kMaxPartials];
      alignas (32) float pGainLs[kMaxPartials];
      alignas (32) float pGainLc[kMaxPartials];
      alignas (32) float pGainRs[kMaxPartials];
      alignas (32) float pGainRc[kMaxPartials];

      const float invBlock = 1.0f / (float) nSamp;
      const double invTwoPiToU32 = 4294967296.0 / kTwoPiD;

      // 1. Sintesis de parciales estereo (se omite por completo si NOISE == 100%)
      if (tonalMix > 0.001f)
      {
        for (int ai = 0; ai < numAct; ++ai)
        {
          const int ni = actIdx[(size_t) ai];
          const auto& bn = nodes[(size_t) ni];
          if (bn.audio == nullptr)
            continue;

          const auto& ba = *bn.audio;
          const int nP = std::min (kMaxPartials, (int) ba.partials.size());
          if (nP <= 0)
            continue;

          // Matriz de panorama estereo verdadero (pan=0 -> L=L, R=R exacto; pan=-1/+1 aisla canal)
          const float panVal = std::clamp (bn.pan, -1.0f, 1.0f);
          const float pAngle = (panVal + 1.0f) * 0.7853981633974483f;
          constexpr float kSqrt2 = 1.4142135623730951f;
          const float cL = std::cos (pAngle) * kSqrt2;
          const float cR = std::sin (pAngle) * kSqrt2;
          float gLL = 1.0f, gLR = 0.0f, gRL = 0.0f, gRR = 1.0f;
          if (panVal <= 0.0f)
          {
            gRR = cR;
            gRL = 0.0f;
            gLR = 0.70710678f * (1.0f - cR);
            gLL = cL - gLR;
          }
          else
          {
            gLL = cL;
            gLR = 0.0f;
            gRL = 0.70710678f * (1.0f - cL);
            gRR = cR - gRL;
          }

          const float nodeW0 = actG0[(size_t) ai] * bn.level * tonalMix;
          const float nodeW1 = actG1[(size_t) ai] * bn.level * tonalMix;
          const float shimAmt = bn.organicAmt * 0.28f;

          int actP = 0;
          const double dtBaseNode = baseDt * (double) bn.pitchRatio;
          uint32_t* phArr = nodePhases[(size_t) ni].data();

          for (int pk = 0; pk < nP; ++pk)
          {
            const auto& bp = ba.partials[(size_t) pk];
            if (bp.ampL <= 1.0e-5f && bp.ampR <= 1.0e-5f)
              continue;

            const double pDt = dtBaseNode * (double) bp.freqRatio;
            if (pDt <= 1.0e-6 || pDt >= 0.48)
              continue;

            float nyqFade = 1.0f;
            if (pDt > 0.40)
              nyqFade = (float) ((0.48 - pDt) / 0.08);

            // Shimmer estereo de potencia constante y fases alternadas (0 wobbling de amplitud/tono)
            float shimL = 1.0f, shimR = 1.0f;
            if (shimAmt > 0.005f && pk >= 2)
            {
              const float ang = (float) (kTwoPiD * shimmerPh) + (float) pk * 3.14159265f * 0.618f;
              const float pShift = lookupSin32 ((uint32_t) (ang * invTwoPiToU32), lut) * shimAmt;
              shimL = std::sqrt (1.0f - pShift);
              shimR = std::sqrt (1.0f + pShift);
            }

            const float aL  = bp.ampL * nyqFade * shimL;
            const float aR  = bp.ampR * nyqFade * shimR;
            const float gRc = aR * bp.cosDPhi;
            const float gRs = aR * bp.sinDPhi;

            const float effLs = aL * gLL + gRc * gLR;
            const float effLc = gRs * gLR;
            const float effRs = aL * gRL + gRc * gRR;
            const float effRc = gRs * gRR;

            const uint32_t phStart = phArr[pk];
            const uint32_t phOff = phStart + bp.initPhase32;
            const uint32_t inc = (uint32_t) (pDt * 4294967296.0);

            cArr[actP]    = lookupSin32 (phOff + 0x40000000u, lut);
            sArr[actP]    = lookupSin32 (phOff, lut);
            cosWArr[actP] = lookupSin32 (inc + 0x40000000u, lut);
            sinWArr[actP] = lookupSin32 (inc, lut);
            pGainLs[actP] = effLs;
            pGainLc[actP] = effLc;
            pGainRs[actP] = effRs;
            pGainRc[actP] = effRc;
            phArr[pk]     = phStart + inc * (uint32_t) nSamp;
            ++actP;
          }

          if (actP <= 0)
            continue;

          const int padP = (actP + 3) & ~3;
          for (int k = actP; k < padP; ++k)
          {
            cArr[k] = 1.0f; sArr[k] = 0.0f;
            cosWArr[k] = 1.0f; sinWArr[k] = 0.0f;
            pGainLs[k] = 0.0f; pGainLc[k] = 0.0f;
            pGainRs[k] = 0.0f; pGainRc[k] = 0.0f;
          }

          alignas (32) float rawL[kSubBlock];
          alignas (32) float rawR[kSubBlock];

        #if defined(FRAKMENTS_USE_SSE2)
          alignas (16) float accVecL[kSubBlock * 4] {};
          alignas (16) float accVecR[kSubBlock * 4] {};

          for (int k = 0; k < padP; k += 4)
          {
            __m128 c   = _mm_load_ps (cArr + k);
            __m128 s   = _mm_load_ps (sArr + k);
            const __m128 cw  = _mm_load_ps (cosWArr + k);
            const __m128 sw  = _mm_load_ps (sinWArr + k);
            const __m128 gls = _mm_load_ps (pGainLs + k);
            const __m128 glc = _mm_load_ps (pGainLc + k);
            const __m128 grs = _mm_load_ps (pGainRs + k);
            const __m128 grc = _mm_load_ps (pGainRc + k);

            for (int i = 0; i < nSamp; ++i)
            {
              float* pL = accVecL + i * 4;
              float* pR = accVecR + i * 4;
              const __m128 yL = _mm_add_ps (_mm_mul_ps (s, gls), _mm_mul_ps (c, glc));
              const __m128 yR = _mm_add_ps (_mm_mul_ps (s, grs), _mm_mul_ps (c, grc));
              _mm_store_ps (pL, _mm_add_ps (_mm_load_ps (pL), yL));
              _mm_store_ps (pR, _mm_add_ps (_mm_load_ps (pR), yR));
              const __m128 nc = _mm_sub_ps (_mm_mul_ps (c, cw), _mm_mul_ps (s, sw));
              s = _mm_add_ps (_mm_mul_ps (s, cw), _mm_mul_ps (c, sw));
              c = nc;
            }
          }

          for (int i = 0; i < nSamp; i += 4)
          {
            __m128 l0 = _mm_load_ps (accVecL + (i + 0) * 4);
            __m128 l1 = _mm_load_ps (accVecL + (i + 1) * 4);
            __m128 l2 = _mm_load_ps (accVecL + (i + 2) * 4);
            __m128 l3 = _mm_load_ps (accVecL + (i + 3) * 4);
            _MM_TRANSPOSE4_PS (l0, l1, l2, l3);
            _mm_store_ps (rawL + i, _mm_add_ps (_mm_add_ps (l0, l1), _mm_add_ps (l2, l3)));

            __m128 r0 = _mm_load_ps (accVecR + (i + 0) * 4);
            __m128 r1 = _mm_load_ps (accVecR + (i + 1) * 4);
            __m128 r2 = _mm_load_ps (accVecR + (i + 2) * 4);
            __m128 r3 = _mm_load_ps (accVecR + (i + 3) * 4);
            _MM_TRANSPOSE4_PS (r0, r1, r2, r3);
            _mm_store_ps (rawR + i, _mm_add_ps (_mm_add_ps (r0, r1), _mm_add_ps (r2, r3)));
          }

        #elif defined(FRAKMENTS_USE_NEON)
          alignas (16) float accVecL[kSubBlock * 4] {};
          alignas (16) float accVecR[kSubBlock * 4] {};

          for (int k = 0; k < padP; k += 4)
          {
            float32x4_t c = vld1q_f32 (cArr + k);
            float32x4_t s = vld1q_f32 (sArr + k);
            const float32x4_t cw  = vld1q_f32 (cosWArr + k);
            const float32x4_t sw  = vld1q_f32 (sinWArr + k);
            const float32x4_t gls = vld1q_f32 (pGainLs + k);
            const float32x4_t glc = vld1q_f32 (pGainLc + k);
            const float32x4_t grs = vld1q_f32 (pGainRs + k);
            const float32x4_t grc = vld1q_f32 (pGainRc + k);

            for (int i = 0; i < nSamp; ++i)
            {
              float* pL = accVecL + i * 4;
              float* pR = accVecR + i * 4;
              vst1q_f32 (pL, vaddq_f32 (vld1q_f32 (pL), vmlaq_f32 (vmulq_f32 (s, gls), c, glc)));
              vst1q_f32 (pR, vaddq_f32 (vld1q_f32 (pR), vmlaq_f32 (vmulq_f32 (s, grs), c, grc)));
              const float32x4_t nc = vmlsq_f32 (vmulq_f32 (c, cw), s, sw);
              s = vmlaq_f32 (vmulq_f32 (s, cw), c, sw);
              c = nc;
            }
          }

          for (int i = 0; i < nSamp; ++i)
          {
            rawL[i] = vaddvq_f32 (vld1q_f32 (accVecL + i * 4));
            rawR[i] = vaddvq_f32 (vld1q_f32 (accVecR + i * 4));
          }

        #else
          std::fill (rawL, rawL + nSamp, 0.0f);
          std::fill (rawR, rawR + nSamp, 0.0f);

          for (int k = 0; k < padP; k += 4)
          {
            float c0 = cArr[k + 0], c1 = cArr[k + 1], c2 = cArr[k + 2], c3 = cArr[k + 3];
            float s0 = sArr[k + 0], s1 = sArr[k + 1], s2 = sArr[k + 2], s3 = sArr[k + 3];
            const float cw0 = cosWArr[k + 0], cw1 = cosWArr[k + 1], cw2 = cosWArr[k + 2], cw3 = cosWArr[k + 3];
            const float sw0 = sinWArr[k + 0], sw1 = sinWArr[k + 1], sw2 = sinWArr[k + 2], sw3 = sinWArr[k + 3];
            const float ls0 = pGainLs[k + 0], ls1 = pGainLs[k + 1], ls2 = pGainLs[k + 2], ls3 = pGainLs[k + 3];
            const float lc0 = pGainLc[k + 0], lc1 = pGainLc[k + 1], lc2 = pGainLc[k + 2], lc3 = pGainLc[k + 3];
            const float rs0 = pGainRs[k + 0], rs1 = pGainRs[k + 1], rs2 = pGainRs[k + 2], rs3 = pGainRs[k + 3];
            const float rc0 = pGainRc[k + 0], rc1 = pGainRc[k + 1], rc2 = pGainRc[k + 2], rc3 = pGainRc[k + 3];

            for (int s = 0; s < nSamp; ++s)
            {
              rawL[s] += ((s0 * ls0 + c0 * lc0) + (s1 * ls1 + c1 * lc1))
                  + ((s2 * ls2 + c2 * lc2) + (s3 * ls3 + c3 * lc3));
              rawR[s] += ((s0 * rs0 + c0 * rc0) + (s1 * rs1 + c1 * rc1))
                  + ((s2 * rs2 + c2 * rc2) + (s3 * rs3 + c3 * rc3));

              const float nc0 = c0 * cw0 - s0 * sw0;  s0 = s0 * cw0 + c0 * sw0;  c0 = nc0;
              const float nc1 = c1 * cw1 - s1 * sw1;  s1 = s1 * cw1 + c1 * sw1;  c1 = nc1;
              const float nc2 = c2 * cw2 - s2 * sw2;  s2 = s2 * cw2 + c2 * sw2;  c2 = nc2;
              const float nc3 = c3 * cw3 - s3 * sw3;  s3 = s3 * cw3 + c3 * sw3;  c3 = nc3;
            }
          }
        #endif

          // Aplicar rampa de ganancia del nodo (sin ramas dentro del bucle)
          const float wStep = (std::abs (nodeW1 - nodeW0) >= 1.0e-5f) ? ((nodeW1 - nodeW0) * invBlock) : 0.0f;
          float curW = (wStep == 0.0f) ? (0.5f * (nodeW0 + nodeW1)) : nodeW0;
          for (int s = 0; s < nSamp; ++s)
          {
            blockL[(size_t) s] += rawL[s] * curW;
            blockR[(size_t) s] += rawR[s] * curW;
            curW += wStep;
          }
        }
      }

      // 2. Conversion a ruido afinado por teclado (NOISE 0..1) con Cytomic SVF multi-parcial
      if (noiseMix > 0.001f && nA.audio != nullptr)
      {
        const auto& refBa = *nA.audio;
        const int numRes = std::min (kNoiseResonators, refBa.activeResonators);
        const float pitchMul = nA.pitchRatio * (1.0f - interpT) + nB.pitchRatio * interpT;
        const float nodeLvl  = nA.level * (1.0f - interpT) + nB.level * interpT;
        const float panVal   = std::clamp (nA.pan + (nB.pan - nA.pan) * interpT, -1.0f, 1.0f);
        const float pAngle   = (panVal + 1.0f) * 0.7853981633974483f;
        constexpr float kSqrt2 = 1.4142135623730951f;
        const float nPanL = std::cos (pAngle) * kSqrt2;
        const float nPanR = std::sin (pAngle) * kSqrt2;
        const float outScale = noiseMix * nodeLvl * 0.42f * (0.76f + 0.24f * refBa.noiseBright);

        struct ResCoeff { float a1, a2, a3, k, wL, wR; };
        std::array<ResCoeff, kNoiseResonators> rCoef {};
        int activeR = 0;

        for (int r = 0; r < numRes; ++r)
        {
          const double fc = baseDt * sampleRate * (double) pitchMul * (double) refBa.resRatio[(size_t) r];
          if (fc < 24.0 || fc > sampleRate * 0.42)
            continue;

          const float fadeHi = (fc > sampleRate * 0.35)
            ? (float) ((sampleRate * 0.42 - fc) / (sampleRate * 0.07))
            : 1.0f;
          const double g = std::tan (3.1415926535897932 * std::clamp (fc / sampleRate, 0.0004, 0.42));
          const double kQ = 1.0 / 26.0;
          const double a1 = 1.0 / (1.0 + g * (g + kQ));
          const double a2 = g * a1;
          const double a3 = g * a2;

          rCoef[(size_t) activeR].a1 = (float) a1;
          rCoef[(size_t) activeR].a2 = (float) a2;
          rCoef[(size_t) activeR].a3 = (float) a3;
          rCoef[(size_t) activeR].k  = (float) (kQ * 4.4);
          rCoef[(size_t) activeR].wL = refBa.resGainL[(size_t) r] * fadeHi * outScale * nPanL;
          rCoef[(size_t) activeR].wR = refBa.resGainR[(size_t) r] * fadeHi * outScale * nPanR;
          ++activeR;
        }

        for (int s = 0; s < nSamp; ++s)
        {
          rngState ^= rngState << 13;
          rngState ^= rngState >> 17;
          rngState ^= rngState << 5;
          const float w0 = (float) (int32_t) rngState * (1.0f / 2147483648.0f);

          rngState ^= rngState << 13;
          rngState ^= rngState >> 17;
          rngState ^= rngState << 5;
          const float w1 = (float) (int32_t) rngState * (1.0f / 2147483648.0f);

          const float inL = w0 * 0.85f + w1 * 0.35f;
          const float inR = w1 * 0.85f + w0 * 0.35f;

          float nsL = 0.0f, nsR = 0.0f;
          for (int r = 0; r < activeR; ++r)
          {
            const auto& rc = rCoef[(size_t) r];
            auto& st = svfState[(size_t) r];

            const float v3L = inL - st.ic2L;
            const float v1L = rc.a1 * st.ic1L + rc.a2 * v3L;
            const float v2L = st.ic2L + rc.a2 * st.ic1L + rc.a3 * v3L;
            st.ic1L = 2.0f * v1L - st.ic1L;
            st.ic2L = 2.0f * v2L - st.ic2L;

            const float v3R = inR - st.ic2R;
            const float v1R = rc.a1 * st.ic1R + rc.a2 * v3R;
            const float v2R = st.ic2R + rc.a2 * st.ic1R + rc.a3 * v3R;
            st.ic1R = 2.0f * v1R - st.ic1R;
            st.ic2R = 2.0f * v2R - st.ic2R;

            nsL += (v1L * rc.k) * rc.wL;
            nsR += (v1R * rc.k) * rc.wR;
          }

          blockL[(size_t) s] += nsL;
          blockR[(size_t) s] += nsR;
        }
      }

      // 3. Chorus dimensional estereo Dimension-D (taps en contrafase en Side -> cero vibrato y ancho 3D)
      if (orgAmtEff > 0.002f)
      {
        const float wet = 0.42f * orgAmtEff;
        const float dry = 1.0f / std::sqrt (1.0f + 0.35f * wet * wet);
        const float dDepth = dlyDepth * orgAmtEff;
        const uint32_t phA0 = (uint32_t) (orgPhaseA * 4294967296.0);
        const uint32_t phB0 = (uint32_t) (orgPhaseB * 4294967296.0);
        orgPhaseA += orgLfoIncA * (double) nSamp;
        orgPhaseA -= std::floor (orgPhaseA);
        orgPhaseB += orgLfoIncB * (double) nSamp;
        orgPhaseB -= std::floor (orgPhaseB);
        const uint32_t phA1 = (uint32_t) (orgPhaseA * 4294967296.0);
        const uint32_t phB1 = (uint32_t) (orgPhaseB * 4294967296.0);

        const float mA0 = lookupSin32 (phA0, lut);
        const float mA1 = lookupSin32 (phA1, lut);
        const float mB0 = lookupSin32 (phB0 + 0x40000000u, lut);
        const float mB1 = lookupSin32 (phB1 + 0x40000000u, lut);

        float tapLA = dlyBaseA + dDepth * mA0;
        float tapLB = dlyBaseB - dDepth * mA0;
        float tapRA = (dlyBaseA * 1.17f) + dDepth * mB0;
        float tapRB = (dlyBaseB * 1.11f) - dDepth * mB0;
        const float stepA = dDepth * (mA1 - mA0) * invBlock;
        const float stepB = dDepth * (mB1 - mB0) * invBlock;
        const float sideMul = wet * 0.35f;

        auto readTap = [&] (const std::array<float, kOrgDelayLen>& buf, float tap) noexcept -> float
        {
          const float rPos = (float) (dlyWrite + kOrgDelayLen) - tap;
          const int i0 = (int) rPos;
          const float fr = rPos - (float) i0;
          const float y0 = buf[(size_t) (i0 & kOrgDelayMask)];
          return y0 + (buf[(size_t) ((i0 + 1) & kOrgDelayMask)] - y0) * fr;
        };

        for (int s = 0; s < nSamp; ++s)
        {
          const float inL = blockL[(size_t) s];
          const float inR = blockR[(size_t) s];
          dlyBufL[(size_t) dlyWrite] = inL;
          dlyBufR[(size_t) dlyWrite] = inR;

          const float chDiff = (readTap (dlyBufR, tapLA) - readTap (dlyBufL, tapLB))
                             - (readTap (dlyBufL, tapRA) - readTap (dlyBufR, tapRB));
          orgSideLp += (chDiff - orgSideLp) * 0.045f;
          const float sideCh = (chDiff - orgSideLp * 0.45f) * sideMul;

          blockL[(size_t) s] = inL * dry + sideCh;
          blockR[(size_t) s] = inR * dry - sideCh;
          dlyWrite = (dlyWrite + 1) & kOrgDelayMask;
          tapLA += stepA;
          tapLB -= stepA;
          tapRA += stepB;
          tapRB -= stepB;
        }
      }
    }

    double sampleRate = 44100.0;
    std::array<std::array<uint32_t, kMaxPartials>, kMaxTimelineNodes> nodePhases {};
    std::array<float, kMaxTimelineNodes> nodeGains {};
    bool hasInitGains = false;

    int blockPos = kSubBlock;
    int blockLen = kSubBlock;
    std::array<float, kSubBlock> blockL {};
    std::array<float, kSubBlock> blockR {};

    double orgPhaseA = 0.0, orgPhaseB = 0.37, shimmerPh = 0.0;
    double orgLfoIncA = 0.36 / 44100.0, orgLfoIncB = 0.53 / 44100.0;
    float dlyBaseA = 366.0f, dlyBaseB = 604.0f, dlyDepth = 92.0f;
    float orgSideLp = 0.0f;
    int dlyWrite = 0;
    std::array<float, kOrgDelayLen> dlyBufL {};
    std::array<float, kOrgDelayLen> dlyBufR {};

    uint32_t rngState = 0x12345678u;
    std::array<SvFState, kNoiseResonators> svfState {};
  };

  // Reproductor de escucha previa al pulsar sobre los circulos de la nube
  class FrakmentsPreviewPlayer
  {
  public:
    void prepare (double sr)
    {
      sampleRate = sr > 0.0 ? sr : 44100.0;
      osc.prepare (sampleRate);
      gain = 0.0f;
      wantActive = false;
    }

    void trigger (const Fragment& frag)
    {
      TimelineNode temp;
      temp.cloudIndex  = frag.id;
      temp.timelinePos = 0.5f;
      temp.level       = 1.0f;
      temp.pitchSemis  = 0.0f;
      temp.straighten  = 0.0f;
      temp.detail      = 1.0f;
      temp.noise       = 0.0f;
      temp.organic     = 0.0f;
      temp.pan         = 0.0f;
      temp.colour      = frag.colour;

      auto prevSnap = std::make_shared<Snapshot>();
      prevSnap->nodes.push_back (bakeNode (frag, temp, 0));
      start (std::move (prevSnap));
    }

    void trigger (std::shared_ptr<const Snapshot> snap)
    {
      start (std::move (snap));
    }

    void release()
    {
      stop();
    }

    void start (std::shared_ptr<const Snapshot> snap)
    {
      const juce::SpinLock::ScopedLockType sl (lock);
      pendingSnap = std::move (snap);
      hasPending = true;
      wantActive = true;
    }

    void stop()
    {
      const juce::SpinLock::ScopedLockType sl (lock);
      wantActive = false;
    }

    void process (juce::AudioBuffer<float>& out) noexcept
    {
      bool activeNow = false;
      {
        const juce::SpinLock::ScopedTryLockType sl (lock);
        if (sl.isLocked())
        {
          if (hasPending)
          {
            activeSnap = pendingSnap;
            pendingSnap.reset();
            hasPending = false;
            osc.reset (0.0f);
          }
          activeNow = wantActive;
        }
        else
        {
          activeNow = wantActive;
        }
      }

      if ((! activeNow && gain <= 0.0001f) || activeSnap == nullptr)
        return;

      const int numSamples = out.getNumSamples();
      if (numSamples <= 0 || out.getNumChannels() <= 0)
        return;

      float* outL = out.getWritePointer (0);
      float* outR = (out.getNumChannels() > 1) ? out.getWritePointer (1) : nullptr;

      const float attStep = (float) (1.0 / (0.012 * sampleRate));
      const float relStep = (float) (1.0 / (0.080 * sampleRate));
      const double c4Dt = (double) kC4Hz / sampleRate;
      const Snapshot* snapPtr = activeSnap.get();

      for (int i = 0; i < numSamples; ++i)
      {
        if (activeNow)
          gain = std::min (1.0f, gain + attStep);
        else
          gain = std::max (0.0f, gain - relStep);

        if (gain <= 0.0001f)
          break;

        float sL = 0.0f, sR = 0.0f;
        osc.processStereoSample (snapPtr, 0.5f, c4Dt, 0.35, sL, sR, 0.25f);
        const float g = gain * 0.38f;
        if (outR != nullptr)
        {
          outL[i] += sL * g;
          outR[i] += sR * g;
        }
        else
        {
          outL[i] += 0.5f * (sL + sR) * g;
        }
      }
    }

  private:
    juce::SpinLock lock;
    std::shared_ptr<const Snapshot> activeSnap;
    std::shared_ptr<const Snapshot> pendingSnap;
    bool hasPending = false;
    bool wantActive = false;
    float gain = 0.0f;
    double sampleRate = 44100.0;
    FrakmentsOscillator osc;
  };
}
