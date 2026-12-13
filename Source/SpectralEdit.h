#pragma once

// Edicion espectral del analisis de una muestra (C++ puro, sin JUCE).
//
// Una edicion es una operacion sobre un rectangulo tiempo x frecuencia del espectrograma:
//   E = borrar, G = cambiar ganancia, P = copiar/cortar y pegar en otro lugar (tambien en otra frecuencia).
// La muestra original nunca se modifica: el estado editado se obtiene aplicando la lista de
// operaciones al original. Eso permite deshacer/rehacer (se reaplican N operaciones) y guardar
// las ediciones en el proyecto como un texto corto.

#include "SpectralResynth.h"
#include <sstream>
#include <string>

namespace resynth
{
struct EditOp
{
    char type = 'E';           // 'E' borrar, 'G' ganancia, 'P' pegar
    int t0 = 0, t1 = 0;        // fotogramas (inclusive)
    int b0 = 1, b1 = 1;        // bins (inclusive)
    float gain = 1.0f;         // 'G'
    int dt = 0, db = 0;        // 'P': fotograma y bin de destino (esquina inferior-izquierda)
    bool cut = false;          // 'P': cortar (borra el origen)
};

inline std::string serialise (const std::vector<EditOp>& ops)
{
    std::ostringstream s;
    for (const auto& o : ops)
        s << o.type << ',' << o.t0 << ',' << o.t1 << ',' << o.b0 << ',' << o.b1 << ',' << o.gain << ','
          << o.dt << ',' << o.db << ',' << (o.cut ? 1 : 0) << ';';
    return s.str();
}

inline std::vector<EditOp> parse (const std::string& text)
{
    std::vector<EditOp> ops;
    std::istringstream all (text);
    std::string item;
    while (std::getline (all, item, ';'))
    {
        if (item.empty()) continue;
        std::istringstream f (item);
        std::string tok[9];
        int n = 0;
        while (n < 9 && std::getline (f, tok[n], ',')) ++n;
        if (n < 9 || tok[0].empty() || (tok[0][0] != 'E' && tok[0][0] != 'G' && tok[0][0] != 'P'))
            continue;                      // texto danado: se ignora esa operacion

        EditOp o;
        try
        {
            o.type = tok[0][0];
            o.t0 = std::stoi (tok[1]); o.t1 = std::stoi (tok[2]);
            o.b0 = std::stoi (tok[3]); o.b1 = std::stoi (tok[4]);
            o.gain = std::stof (tok[5]);
            o.dt = std::stoi (tok[6]); o.db = std::stoi (tok[7]);
            o.cut = std::stoi (tok[8]) != 0;
        }
        catch (...) { continue; }
        ops.push_back (o);
    }
    return ops;
}

namespace detail
{
// Peso 0..1 con bordes suaves (3 fotogramas / 3 bins) para que las ediciones no chasqueen
inline float edgeWeight (int f, int k, int t0, int t1, int b0, int b1) noexcept
{
    if (f < t0 || f > t1 || k < b0 || k > b1) return 0.0f;
    auto ramp = [] (int a, int lo, int hi, int w)
    {
        const int w2 = std::max (1, std::min (w, (hi - lo + 2) / 2));
        const float up = std::min (1.0f, (float) (a - lo + 1) / (float) w2);
        const float dn = std::min (1.0f, (float) (hi - a + 1) / (float) w2);
        const float x = std::min (up, dn);
        return x * x * (3.0f - 2.0f * x);
    };
    return ramp (f, t0, t1, 3) * ramp (k, b0, b1, 3);
}

inline void clampRegion (const Analysis& a, int& t0, int& t1, int& b0, int& b1) noexcept
{
    if (t0 > t1) std::swap (t0, t1);
    if (b0 > b1) std::swap (b0, b1);
    t0 = std::clamp (t0, 0, a.numFrames - 1);
    t1 = std::clamp (t1, 0, a.numFrames - 1);
    b0 = std::clamp (b0, 1, kBins - 2);
    b1 = std::clamp (b1, 1, kBins - 2);
}
} // namespace detail

inline void applyOp (Analysis& a, const EditOp& op)
{
    int t0 = op.t0, t1 = op.t1, b0 = op.b0, b1 = op.b1;
    detail::clampRegion (a, t0, t1, b0, b1);

    auto magAt = [&a] (int f, int k) -> float& { return a.mag[(size_t) f * (size_t) kBins + (size_t) k]; };
    auto phAt  = [&a] (int f, int k) -> float& { return a.phase[(size_t) f * (size_t) kBins + (size_t) k]; };

    if (op.type == 'E' || op.type == 'G')
    {
        const float g = (op.type == 'E') ? 0.0f : std::clamp (op.gain, 0.0f, 16.0f);
        for (int f = t0; f <= t1; ++f)
            for (int k = b0; k <= b1; ++k)
            {
                const float w = detail::edgeWeight (f, k, t0, t1, b0, b1);
                magAt (f, k) *= 1.0f + w * (g - 1.0f);
            }
        return;
    }

    if (op.type == 'P')
    {
        const int nf = t1 - t0 + 1, nb = b1 - b0 + 1;
        std::vector<float> srcMag ((size_t) nf * (size_t) nb), srcPh ((size_t) nf * (size_t) nb);
        for (int f = 0; f < nf; ++f)
            for (int k = 0; k < nb; ++k)
            {
                const float w = detail::edgeWeight (t0 + f, b0 + k, t0, t1, b0, b1);
                srcMag[(size_t) f * (size_t) nb + (size_t) k] = magAt (t0 + f, b0 + k) * w;
                srcPh[(size_t) f * (size_t) nb + (size_t) k]  = phAt (t0 + f, b0 + k);
            }

        if (op.cut)
            for (int f = t0; f <= t1; ++f)
                for (int k = b0; k <= b1; ++k)
                    magAt (f, k) *= 1.0f - detail::edgeWeight (f, k, t0, t1, b0, b1);

        // Al mover el contenido en frecuencia, la fase de cada fotograma avanza la diferencia de
        // frecuencia: asi el vocoder lo reproduce transpuesto y no a la frecuencia original.
        const double dOmega = 2.0 * kPi * (double) (op.db - b0) / (double) kN;
        for (int f = 0; f < nf; ++f)
        {
            const int df = op.dt + f;
            if (df < 0 || df >= a.numFrames) continue;
            const float ramp = (float) std::fmod (dOmega * (double) kHop * (double) f, 2.0 * kPi);
            for (int k = 0; k < nb; ++k)
            {
                const int dk = op.db + k;
                if (dk < 1 || dk > kBins - 2) continue;
                const float w = detail::edgeWeight (df, dk, op.dt, op.dt + nf - 1, op.db, op.db + nb - 1);
                const float m = srcMag[(size_t) f * (size_t) nb + (size_t) k];
                magAt (df, dk) = magAt (df, dk) * (1.0f - w) + m * w;
                if (w > 0.5f)
                    phAt (df, dk) = srcPh[(size_t) f * (size_t) nb + (size_t) k] + ramp;
            }
        }
    }
}

// Recalcula la forma de onda a partir del espectro (reconstruccion por solape-suma)
inline void renderWave (Analysis& a)
{
    const auto& t = tables();
    a.wave.assign ((size_t) a.numSamples, 0.0f);
    std::vector<float> xr (kBins), xi (kBins), td (kN);
    const float gain = (1.0f / (float) kN) * (1.0f / 1.5f);

    for (int f = 0; f < a.numFrames; ++f)
    {
        const int start = (f - kLead) * kHop;
        if (start >= a.numSamples || start + kN <= 0) continue;

        const float* m = a.frame (f);
        const float* p = a.phaseFrame (f);
        xr[0] = xi[0] = 0.0f; xr[kBins - 1] = xi[kBins - 1] = 0.0f;
        for (int k = 1; k < kBins - 1; ++k) { xr[(size_t) k] = m[k] * std::cos (p[k]); xi[(size_t) k] = m[k] * std::sin (p[k]); }
        t.inverseReal (xr.data(), xi.data(), td.data());

        for (int i = 0; i < kN; ++i)
        {
            const int idx = start + i;
            if (idx >= 0 && idx < a.numSamples)
                a.wave[(size_t) idx] += td[(size_t) i] * t.hann[i] * gain;
        }
    }
}

// Copia del original con las 'count' primeras operaciones aplicadas (deshacer = count menor)
inline std::shared_ptr<Analysis> applyOps (const Analysis& original, const std::vector<EditOp>& ops, size_t count)
{
    auto copy = std::make_shared<Analysis> (original);
    count = std::min (count, ops.size());
    for (size_t i = 0; i < count; ++i)
        applyOp (*copy, ops[i]);
    if (count > 0)
        renderWave (*copy);
    return copy;
}

// Extremos min/max por columna para dibujar la forma de onda (con ganancia aplicada)
inline void waveOverview (const Analysis& a, int columns, float gain, std::vector<float>& mins, std::vector<float>& maxs)
{
    mins.assign ((size_t) columns, 0.0f);
    maxs.assign ((size_t) columns, 0.0f);
    if (a.numSamples <= 0 || a.wave.empty() || columns <= 0) return;

    for (int c = 0; c < columns; ++c)
    {
        const long s0 = (long) ((double) c / columns * a.numSamples);
        const long s1 = std::max (s0 + 1, (long) ((double) (c + 1) / columns * a.numSamples));
        float lo = 0.0f, hi = 0.0f;
        for (long i = s0; i < s1 && i < (long) a.wave.size(); ++i)
        {
            lo = std::min (lo, a.wave[(size_t) i]);
            hi = std::max (hi, a.wave[(size_t) i]);
        }
        mins[(size_t) c] = lo * gain;
        maxs[(size_t) c] = hi * gain;
    }
}

// Conversion entre fraccion de la muestra y fotograma / entre frecuencia y bin
inline int frameForPosition (const Analysis& a, double pos01) noexcept
{
    return std::clamp ((int) std::lround (kLead + pos01 * std::max (2.0, (double) a.numSamples / kHop)), 0, a.numFrames - 1);
}
inline double positionForFrame (const Analysis& a, int frame) noexcept
{
    return std::clamp (((double) frame - kLead) / std::max (2.0, (double) a.numSamples / kHop), 0.0, 1.0);
}
inline int binForHz (const Analysis& a, double hz) noexcept
{
    return std::clamp ((int) std::lround (hz / (a.sampleRate / (double) kN)), 1, kBins - 2);
}
inline double hzForBin (const Analysis& a, int bin) noexcept { return (double) bin * a.sampleRate / (double) kN; }
} // namespace resynth
