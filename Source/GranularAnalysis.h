#pragma once
// ============================================================================
//  GranularAnalysis.h  -  Analisis de tempo de un sample (se ejecuta al cargarlo, fuera del audio)
//
//  Estima los BPM a partir de la regularidad de los transitorios (autocorrelacion de la curva de
//  "novedad" de energia) y, si el sample parece un loop de un numero entero de pulsos, ajusta el
//  BPM para que cuadre exactamente con la duracion del archivo (como hace el warp de un DAW).
//  Si el material no es ritmico (pads, tonos, ruido) devuelve bpm = 0: "sin tempo detectado".
// ============================================================================
#include <algorithm>
#include <cmath>
#include <vector>
#include "NoiseSamplerEngine.h"

namespace granular
{
    struct TempoInfo
    {
        double bpm = 0.0;          // 0 = no se detecto tempo
        int    beats = 0;          // pulsos de duracion (0 = no parece un loop de pulsos enteros)
        double confidence = 0.0;   // 0..1 aprox.
        double z = 0.0, rho = 0.0; // diagnostico (picos de la autocorrelacion)
    };

    inline TempoInfo analyzeTempo (const SamplerData& d)
    {
        TempoInfo out;

        const double sr = d.sampleRate > 0.0 ? d.sampleRate : 44100.0;
        const int n = d.numSamples;
        const double lengthSec = (double) n / sr;
        if (n < 1024 || lengthSec < 1.5 || lengthSec > 240.0 || d.ch0.size() < (size_t) n)
            return out;

        // 1) Energia de la senal diferenciada (resalta transitorios) en tramas de 5 ms, comprimida en log
        const int hop = std::max (1, (int) std::lround (sr * 0.005));
        const double hopSec = (double) hop / sr;
        const int frames = n / hop;
        if (frames < 200)
            return out;

        const bool stereo = (d.numChannels > 1 && d.ch1.size() >= (size_t) n);
        std::vector<double> env ((size_t) frames, 0.0);
        double prev = 0.0;
        for (int f = 0; f < frames; ++f)
        {
            double e = 0.0;
            for (int i = f * hop; i < (f + 1) * hop; ++i)
            {
                double x = (double) d.ch0[(size_t) i];
                if (stereo)
                    x = 0.5 * (x + (double) d.ch1[(size_t) i]);
                const double dx = x - prev;
                prev = x;
                e += dx * dx;
            }
            env[(size_t) f] = std::log1p (200.0 * std::sqrt (e / (double) hop));
        }

        // 2) Novedad: aumentos de energia, sin la media
        std::vector<double> nov ((size_t) frames, 0.0);
        double mean = 0.0;
        for (int f = 1; f < frames; ++f)
        {
            nov[(size_t) f] = std::max (0.0, env[(size_t) f] - env[(size_t) f - 1]);
            mean += nov[(size_t) f];
        }
        mean /= (double) frames;
        for (auto& v : nov)
            v -= mean;

        // 3) Autocorrelacion (sin sesgo) para los retardos de 55..210 BPM y sus multiplos
        const int minLag = std::max (2, (int) std::floor (60.0 / (210.0 * hopSec)));
        const int maxLag = (int) std::ceil (60.0 / (55.0 * hopSec));
        const int maxR = std::min (4 * maxLag + 2, frames / 2);
        if (maxLag + 2 >= maxR)
            return out;

        std::vector<double> r ((size_t) maxR + 1, 0.0);
        for (int lag = 0; lag <= maxR; ++lag)
        {
            double acc = 0.0;
            for (int f = 0; f + lag < frames; ++f)
                acc += nov[(size_t) f] * nov[(size_t) (f + lag)];
            r[(size_t) lag] = acc / (double) (frames - lag);
        }
        if (r[0] <= 1.0e-12)
            return out;

        // 4) Saliencia de cada tempo: el pulso y sus multiplos (2x, 4x) deben repetirse; ligera
        //    preferencia por tempos "habituales" (resuelve la ambiguedad de octava)
        auto salience = [&] (int lag)
        {
            double sv = r[(size_t) lag];
            if (2 * lag <= maxR) sv += 0.5 * r[(size_t) (2 * lag)];
            if (4 * lag <= maxR) sv += 0.25 * r[(size_t) (4 * lag)];
            const double bpm = 60.0 / ((double) lag * hopSec);
            const double o = std::log2 (bpm / 115.0) / 1.2;
            return sv * std::exp (-0.5 * o * o);
        };

        int best = minLag;
        double bestS = -1.0e30, sum = 0.0, sum2 = 0.0;
        int cnt = 0;
        for (int lag = minLag; lag <= maxLag; ++lag)
        {
            const double sv = salience (lag);
            sum += sv; sum2 += sv * sv; ++cnt;
            if (sv > bestS) { bestS = sv; best = lag; }
        }
        const double meanS = sum / (double) cnt;
        const double sd = std::sqrt (std::max (1.0e-18, sum2 / (double) cnt - meanS * meanS));
        const double z = (bestS - meanS) / sd;
        const double rho = r[(size_t) best] / r[0];

        out.z = z;
        out.rho = rho;
        if (z < 4.0 || rho < 0.15)
            return out;                                    // material no ritmico

        // Interpolacion parabolica del pico para afinar el retardo
        double lagF = (double) best;
        if (best > minLag && best < maxLag)
        {
            const double a = r[(size_t) best - 1], b = r[(size_t) best], c = r[(size_t) best + 1];
            const double den = a - 2.0 * b + c;
            if (std::abs (den) > 1.0e-15)
                lagF += std::max (-0.5, std::min (0.5, 0.5 * (a - c) / den));
        }

        double bpm = 60.0 / (lagF * hopSec);
        out.confidence = std::min (1.0, std::max (0.0, (z - 4.0) / 6.0));

        // Convencion de octava: se muestra el tempo dentro de 80..160 BPM (70 y 140 son ambiguos; si el
        // loop va al doble o a la mitad, basta con SCAN x2 o x0.5)
        while (bpm < 80.0)  bpm *= 2.0;
        while (bpm >= 160.0) bpm *= 0.5;

        // 5) Ajuste a loop: si la duracion es (casi) un numero entero de pulsos, se fija el BPM exacto
        const double beatsExact = lengthSec * bpm / 60.0;
        const int k = (int) std::lround (beatsExact);
        if (k >= 2 && std::abs ((double) k - beatsExact) / (double) k < 0.04)
        {
            out.beats = k;
            bpm = (double) k * 60.0 / lengthSec;
        }

        out.bpm = std::round (bpm * 10.0) / 10.0;
        return out;
    }
}
