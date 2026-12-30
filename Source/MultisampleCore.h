#pragma once
// Motor multisample (C++ puro, sin JUCE): zonas, automapeo por nombre y lectura de muestras.
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace msampler
{
    constexpr int kMipLevels = 3; // original + 2 octavas filtradas

    struct Level { std::vector<float> l, r; };

    struct Sample
    {
        std::array<Level, kMipLevels> mip;
        int numLevels = 1;
        int frames = 0;
        double sampleRate = 44100.0;
        std::string path; // archivo de origen
        int detectedRoot = -1; // nota deducida del audio si el nombre no la lleva
        int loopStart = -1, loopEnd = -1; // frames; loopEnd exclusivo; -1 = sin bucle
    };

    struct Zone
    {
        int sample = 0;
        int rootKey = 60, loKey = 0, hiKey = 127;
        int loVel = 1, hiVel = 127;
        int rr = 0;
        float gainDb = 0.0f;
        float tuneCents = 0.0f;
        bool release = false;              // suena al soltar la tecla
        float loopA = 0.0f, loopB = 0.0f;  // bucle propio (0..1); B <= A = sin bucle propio
        int loopMode = 0;                  // ver LoopMode
        int loopDir = 0;                   // ver LoopDir
        bool autoRange = false;            // rango de teclas calculado solo
    };

    enum LoopMode { loopAuto = 0, loopOff, loopSustain, loopSustainRelease };
    enum LoopDir { dirForward = 0, dirBackward, dirPingPong };

    struct Pick
    {
        std::array<const Zone*, 2> zone {};
        std::array<float, 2> gain {};
        int count = 0;
    };

    struct Instrument
    {
        std::vector<std::shared_ptr<const Sample>> samples; // compartidas entre ediciones
        std::vector<Zone> zones;
        std::string name;
        bool edited = false;
        int missingFiles = 0; // zonas guardadas cuyo audio no se encontro
        int velFade = 0; // ancho del crossfade entre capas de velocity
        mutable std::array<std::atomic<uint32_t>, 128> releaseCounter {};
        mutable std::array<std::atomic<uint32_t>, 128> rrCounter {};

        bool contains (const Sample* s) const noexcept
        {
            for (const auto& p : samples)
                if (p.get() == s) return true;
            return false;
        }

        // Copia barata: las muestras no se duplican
        std::shared_ptr<Instrument> clone() const
        {
            auto c = std::make_shared<Instrument>();
            c->samples = samples;
            c->zones = zones;
            c->name = name;
            c->edited = edited;
            c->velFade = velFade;
            return c;
        }

        // Peso de una zona para nota y velocity (crossfade de potencia constante)
        float weight (const Zone& z, int note, int vel, bool release) const noexcept
        {
            if (z.release != release || note < z.loKey || note > z.hiKey)
                return 0.0f;
            const float x = (float) velFade, v = (float) vel;
            if (x <= 0.0f)
                return (vel >= z.loVel && vel <= z.hiVel) ? 1.0f : 0.0f;

            float g = 1.0f;
            if (z.loVel > 1)
            {
                const float t = (v - ((float) z.loVel - 0.5f - x)) / (2.0f * x);
                if (t <= 0.0f) return 0.0f;
                if (t < 1.0f) g *= std::sin (t * 1.5707963f);
            }
            if (z.hiVel < 127)
            {
                const float t = (v - ((float) z.hiVel + 0.5f - x)) / (2.0f * x);
                if (t >= 1.0f) return 0.0f;
                if (t > 0.0f) g *= std::cos (t * 1.5707963f);
            }
            return g;
        }

        // Hasta dos capas (rangos de velocity distintos); round robin dentro de cada una.
        // Sin reservas de memoria: se llama desde el hilo de audio.
        Pick pick (int note, int vel, bool release = false) const noexcept
        {
            Pick result;
            note = std::clamp (note, 0, 127);
            vel  = std::clamp (vel, 1, 127);
            auto sameRange = [] (const Zone& a, const Zone& b) { return a.loVel == b.loVel && a.hiVel == b.hiVel; };
            const Zone* first = nullptr;
            const Zone* second = nullptr;
            for (const auto& z : zones)
            {
                if (weight (z, note, vel, release) <= 0.0f) continue;
                if (first == nullptr) first = &z;
                else if (second == nullptr && ! sameRange (z, *first)) second = &z;
            }
            if (first == nullptr)
                return result;

            auto& counter = release ? releaseCounter : rrCounter;
            const uint32_t n = counter[(size_t) note].fetch_add (1, std::memory_order_relaxed);

            for (const Zone* layer : { first, second })
            {
                if (layer == nullptr) continue;
                int count = 0;
                for (const auto& z : zones)
                    if (sameRange (z, *layer) && weight (z, note, vel, release) > 0.0f) ++count;
                int target = (int) (n % (uint32_t) count);
                for (const auto& z : zones)
                    if (sameRange (z, *layer) && weight (z, note, vel, release) > 0.0f && target-- == 0)
                    {
                        result.zone[(size_t) result.count] = &z;
                        result.gain[(size_t) result.count] = weight (z, note, vel, release);
                        ++result.count;
                        break;
                    }
            }
            return result;
        }
    };

    // ---------------------------------------------------------------- Nombres
    struct NameInfo { int note = -1; int vel = -1; int rr = -1; bool release = false; std::string base; };

    inline bool allDigits (const std::string& s)
    {
        return ! s.empty() && s.size() <= 3
               && std::all_of (s.begin(), s.end(), [] (unsigned char c) { return std::isdigit (c) != 0; });
    }

    // "C3", "F#2", "Bb1", "C-1". middleCOctave: octava que corresponde a la nota MIDI 60.
    inline int parseNote (const std::string& t, int middleCOctave)
    {
        if (t.size() < 2) return -1;
        static const int semis[7] = { 9, 11, 0, 2, 4, 5, 7 }; // a b c d e f g
        const int letter = std::tolower ((unsigned char) t[0]) - 'a';
        if (letter < 0 || letter > 6) return -1;
        int n = semis[letter];
        size_t i = 1;
        if (t[i] == '#')                        { ++n; ++i; }
        else if (t[i] == 'b' && t.size() > 2)   { --n; ++i; }
        int sign = 1;
        if (i < t.size() && t[i] == '-')        { sign = -1; ++i; }
        const std::string oct = t.substr (i);
        if (oct.size() != 1 || ! allDigits (oct)) return -1;
        const int midi = 60 + (sign * (oct[0] - '0') - middleCOctave) * 12 + n;
        return (midi >= 0 && midi <= 127) ? midi : -1;
    }

    inline std::vector<std::string> split (const std::string& s, const std::string& seps)
    {
        std::vector<std::string> out;
        std::string cur;
        for (char c : s)
        {
            if (seps.find (c) != std::string::npos) { if (! cur.empty()) out.push_back (cur); cur.clear(); }
            else cur += c;
        }
        if (! cur.empty()) out.push_back (cur);
        return out;
    }

    inline NameInfo parseName (const std::string& stem, int middleCOctave)
    {
        NameInfo info;
        auto consume = [&] (const std::string& t) -> bool
        {
            std::string low = t;
            for (auto& c : low) c = (char) std::tolower ((unsigned char) c);
            if (low == "rel" || low == "release") { info.release = true; return true; }
            if (low.rfind ("rr", 0) == 0 && allDigits (low.substr (2)))  { info.rr  = std::stoi (low.substr (2)); return true; }
            if (low.rfind ("vel", 0) == 0 && allDigits (low.substr (3))) { info.vel = std::stoi (low.substr (3)); return true; }
            if (low.rfind ("v", 0) == 0 && allDigits (low.substr (1)))   { info.vel = std::stoi (low.substr (1)); return true; }
            const int n = parseNote (t, middleCOctave);
            if (n >= 0) { info.note = n; return true; }
            return false;
        };

        for (const auto& tok : split (stem, "_ .()[]"))
        {
            if (consume (tok)) continue;
            // "Piano-C3": probar por guiones sin romper "C-1"
            const auto parts = split (tok, "-");
            for (size_t i = 0; i < parts.size(); ++i)
            {
                // "C" + "1" procede de "C-1" (octava negativa)
                if (i + 1 < parts.size() && parts[i].size() <= 2 && parts[i + 1].size() == 1
                    && parseNote (parts[i] + "-" + parts[i + 1], middleCOctave) >= 0)
                {
                    consume (parts[i] + "-" + parts[i + 1]);
                    ++i;
                }
                else if (! consume (parts[i]))
                    info.base += parts[i] + " ";
            }
        }
        return info;
    }

    // ---------------------------------------------------------------- Automapeo
    struct MapResult { std::vector<Zone> zones; int ignored = 0; bool drumMode = false; };

    // stems[i] corresponde a samples[i]
    inline MapResult mapInfos (const std::vector<NameInfo>& infos, const std::vector<int>& indices)
    {
        MapResult res;

        res.drumMode = ! infos.empty() && std::none_of (infos.begin(), infos.end(), [] (const NameInfo& n) { return n.note >= 0; });

        // root -> velocity -> (rr, sample)
        std::map<int, std::map<int, std::vector<std::pair<int, int>>>> tree;

        if (res.drumMode)
        {
            std::map<std::string, int> keys;
            for (const auto& n : infos) keys.emplace (n.base, 0);
            int k = 36;
            for (auto& kv : keys) kv.second = k++;
            for (size_t i = 0; i < infos.size(); ++i)
            {
                const int key = keys[infos[i].base];
                if (key > 127) { ++res.ignored; continue; }
                tree[key][infos[i].vel].push_back ({ infos[i].rr, indices[i] });
            }
        }
        else
        {
            for (size_t i = 0; i < infos.size(); ++i)
            {
                if (infos[i].note < 0) { ++res.ignored; continue; }
                tree[infos[i].note][infos[i].vel].push_back ({ infos[i].rr, indices[i] });
            }
        }

        for (auto it = tree.begin(); it != tree.end(); ++it)
        {
            const int root = it->first;
            int lo = root, hi = root;
            if (! res.drumMode)
            {
                lo = (it == tree.begin()) ? 0 : (std::prev (it)->first + root) / 2 + 1;
                const auto next = std::next (it);
                hi = (next == tree.end()) ? 127 : (root + next->first) / 2;
            }

            const int layers = (int) it->second.size();
            int layer = 0;
            for (auto& [vel, list] : it->second)
            {
                (void) vel;
                std::sort (list.begin(), list.end());
                for (const auto& [rr, sample] : list)
                {
                    Zone z;
                    z.sample = sample;
                    z.rootKey = root; z.loKey = lo; z.hiKey = hi;
                    z.loVel = 1 + (127 * layer) / layers;
                    z.hiVel = (127 * (layer + 1)) / layers;
                    z.rr = std::max (0, rr);
                    z.autoRange = ! res.drumMode;
                    res.zones.push_back (z);
                }
                ++layer;
            }
        }
        return res;
    }

    inline bool looksPercussive (std::string name)
    {
        for (auto& c : name) c = (char) std::tolower ((unsigned char) c);
        for (const char* word : { "kick", "snare", "hat", "clap", "tom", "perc", "cymbal", "crash", "shaker", "bombo", "caja" })
            for (const auto& token : split (name, "_ -.()[]0123456789"))
                if (token == word || token == std::string (word) + "s" || token == std::string ("hi") + word)
                    return true;
        return false;
    }

    // detected[i]: nota deducida del audio (-1 si no hay)
    inline MapResult autoMap (const std::vector<std::string>& stems, int middleCOctave,
                              const std::vector<int>& detected = {})
    {
        std::vector<NameInfo> infos;
        for (const auto& s : stems)
            infos.push_back (parseName (s, middleCOctave));

        if (detected.size() == stems.size())
        {
            bool anyNamed = false, allDetected = true;
            for (size_t i = 0; i < infos.size(); ++i)
            {
                anyNamed = anyNamed || infos[i].note >= 0;
                allDetected = allDetected && detected[i] >= 0;
            }
            // Sin ninguna nota en los nombres, solo se trata como afinado si todas se detectan
            if (anyNamed || allDetected)
                for (size_t i = 0; i < infos.size(); ++i)
                    if (infos[i].note < 0)
                        infos[i].note = detected[i];
        }

        std::vector<NameInfo> main, rel;
        std::vector<int> mainIdx, relIdx;
        for (size_t i = 0; i < infos.size(); ++i)
        {
            (infos[i].release ? rel : main).push_back (infos[i]);
            (infos[i].release ? relIdx : mainIdx).push_back ((int) i);
        }
        auto res = mapInfos (main, mainIdx);
        auto r = mapInfos (rel, relIdx);
        for (auto& z : r.zones) { z.release = true; res.zones.push_back (z); }
        res.ignored += r.ignored;
        return res;
    }

    // Reparte el teclado de las zonas automaticas sin invadir las ajustadas a mano
    inline void distribute (std::vector<Zone>& zones)
    {
        for (auto& z : zones)
        {
            if (! z.autoRange)
                continue;
            int lo = 0, hi = 127;
            for (const auto& o : zones)
            {
                if (o.release != z.release || &o == &z)
                    continue;
                if (o.autoRange)
                {
                    if (o.rootKey < z.rootKey) lo = std::max (lo, (o.rootKey + z.rootKey) / 2 + 1);
                    if (o.rootKey > z.rootKey) hi = std::min (hi, (z.rootKey + o.rootKey) / 2);
                }
                else if (o.loVel <= z.hiVel && o.hiVel >= z.loVel)
                {
                    if (z.rootKey >= o.loKey && z.rootKey <= o.hiKey) lo = hi = z.rootKey;
                    else if (o.hiKey < z.rootKey) lo = std::max (lo, o.hiKey + 1);
                    else hi = std::min (hi, o.loKey - 1);
                }
            }
            z.loKey = std::min (lo, z.rootKey);
            z.hiKey = std::max (hi, z.rootKey);
        }
    }

    // ---------------------------------------------------------------- Deteccion de tono (YIN)
    inline int detectRoot (const std::vector<float>& x, double sr)
    {
        const int n = (int) x.size();
        float peak = 0.0f;
        for (float v : x) peak = std::max (peak, std::abs (v));
        if (peak < 1.0e-4f || sr <= 0.0)
            return -1;
        int onset = 0;
        while (onset < n && std::abs (x[(size_t) onset]) < 0.2f * peak) ++onset;

        const int tauMax = (int) (sr / 30.0), tauMin = std::max (2, (int) (sr / 4200.0));
        const int window = (int) (sr * 0.08);
        std::vector<int> notes;
        std::vector<double> d ((size_t) tauMax + 1);

        for (double offset : { 0.05, 0.2, 0.45 })
        {
            const int start = onset + (int) (offset * sr);
            const int w = std::min (window, n - start - tauMax);
            if (w < 512)
                continue;
            double running = 0.0;
            int best = -1;
            d[0] = 1.0;
            for (int tau = 1; tau <= tauMax; ++tau)
            {
                double sum = 0.0;
                for (int i = 0; i < w; ++i)
                {
                    const double diff = (double) x[(size_t) (start + i)] - (double) x[(size_t) (start + i + tau)];
                    sum += diff * diff;
                }
                running += sum;
                d[(size_t) tau] = running > 0.0 ? sum * tau / running : 1.0;
                // primer minimo claro por debajo del umbral
                if (tau > tauMin + 1 && d[(size_t) tau - 1] < 0.15 && d[(size_t) tau] >= d[(size_t) tau - 1])
                {
                    best = tau - 1;
                    break;
                }
            }
            if (best < 0)
                continue;
            double period = best;
            const double a = d[(size_t) best - 1], b = d[(size_t) best], c = d[(size_t) best + 1];
            if (std::abs (a - 2.0 * b + c) > 1.0e-12)
                period += 0.5 * (a - c) / (a - 2.0 * b + c);
            const int midi = (int) std::lround (69.0 + 12.0 * std::log2 (sr / period / 440.0));
            if (midi >= 0 && midi <= 127)
                notes.push_back (midi);
        }
        if (notes.empty())
            return -1;
        std::sort (notes.begin(), notes.end());
        const int median = notes[notes.size() / 2];
        const auto agree = std::count_if (notes.begin(), notes.end(), [median] (int v) { return std::abs (v - median) <= 1; });
        return agree * 2 > (long) notes.size() ? median : -1;
    }

    // ---------------------------------------------------------------- Edicion
    inline Zone clampZone (Zone z)
    {
        z.rootKey = std::clamp (z.rootKey, 0, 127);
        z.loKey = std::clamp (z.loKey, 0, 127);
        z.hiKey = std::clamp (z.hiKey, z.loKey, 127);
        z.loVel = std::clamp (z.loVel, 1, 127);
        z.hiVel = std::clamp (z.hiVel, z.loVel, 127);
        z.gainDb = std::clamp (z.gainDb, -48.0f, 24.0f);
        z.tuneCents = std::clamp (z.tuneCents, -100.0f, 100.0f);
        z.loopMode = std::clamp (z.loopMode, 0, 3);
        z.loopDir = std::clamp (z.loopDir, 0, 2);
        z.loopA = std::clamp (z.loopA, 0.0f, 1.0f);
        z.loopB = std::clamp (z.loopB, 0.0f, 1.0f);
        return z;
    }

    // Reparte el teclado entre las notas raiz existentes
    inline void stretchKeys (std::vector<Zone>& zones)
    {
        std::vector<int> roots;
        for (const auto& z : zones) roots.push_back (z.rootKey);
        std::sort (roots.begin(), roots.end());
        roots.erase (std::unique (roots.begin(), roots.end()), roots.end());
        for (auto& z : zones)
        {
            const auto i = (size_t) (std::lower_bound (roots.begin(), roots.end(), z.rootKey) - roots.begin());
            z.loKey = i == 0 ? 0 : (roots[i - 1] + z.rootKey) / 2 + 1;
            z.hiKey = i + 1 == roots.size() ? 127 : (z.rootKey + roots[i + 1]) / 2;
        }
    }

    // ---------------------------------------------------------------- Anti-aliasing
    inline std::vector<float> decimateByTwo (const std::vector<float>& in)
    {
        constexpr int half = 31;
        std::array<float, 2 * half + 1> h {};
        double sum = 0.0;
        const double pi = 3.14159265358979323846;
        for (int k = -half; k <= half; ++k)
        {
            const double x = 2.0 * 0.23 * k;
            const double sinc = (k == 0) ? 1.0 : std::sin (pi * x) / (pi * x);
            const double w = 0.42 + 0.5 * std::cos (pi * k / (half + 1)) + 0.08 * std::cos (2.0 * pi * k / (half + 1));
            h[(size_t) (k + half)] = (float) (sinc * w);
            sum += sinc * w;
        }
        for (auto& c : h) c = (float) (c / sum);

        const int n = (int) in.size();
        std::vector<float> out ((size_t) ((n + 1) / 2), 0.0f);
        for (int i = 0; i < (int) out.size(); ++i)
        {
            float acc = 0.0f;
            for (int k = -half; k <= half; ++k)
            {
                const int j = 2 * i + k;
                if (j >= 0 && j < n)
                    acc += in[(size_t) j] * h[(size_t) (k + half)];
            }
            out[(size_t) i] = acc;
        }
        return out;
    }

    inline void buildMips (Sample& s)
    {
        s.numLevels = 1;
        for (int i = 1; i < kMipLevels && s.mip[(size_t) i - 1].l.size() > 64; ++i)
        {
            const auto& prev = s.mip[(size_t) i - 1];
            s.mip[(size_t) i].l = decimateByTwo (prev.l);
            if (! prev.r.empty())
                s.mip[(size_t) i].r = decimateByTwo (prev.r);
            ++s.numLevels;
        }
    }

    // ---------------------------------------------------------------- Reproduccion
    struct LoopSettings
    {
        bool forceLoop = false;           // boton LOOP del sampler
        float start01 = 0.0f, end01 = 1.0f;
        bool oneShot = false;
        int mode = loopAuto;
        int dir = dirForward;
        bool released = false;            // la tecla ya se ha soltado
        float zoneA = 0.0f, zoneB = 0.0f; // bucle propio de la zona
    };

    struct Reader
    {
        const Sample* s = nullptr;
        double pos = 0.0;                 // en frames del nivel original
        double sign = 1.0;                // sentido actual dentro del bucle
        bool exited = false;              // bucle sustain ya abandonado

        void restart() noexcept { pos = 0.0; sign = 1.0; exited = false; }

        static float hermite (const float* d, int n, double p) noexcept
        {
            const int i = (int) p;
            const float t = (float) (p - i);
            auto at = [d, n] (int k) { return d[k < 0 ? 0 : (k >= n ? n - 1 : k)]; };
            const float xm1 = at (i - 1), x0 = at (i), x1 = at (i + 1), x2 = at (i + 2);
            const float c1 = 0.5f * (x1 - xm1);
            const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
            const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
            return ((c3 * t + c2) * t + c1) * t + x0;
        }

        void readAt (double p, int level, float& l, float& r) const noexcept
        {
            const auto& m = s->mip[(size_t) level];
            const double q = p / (double) (1 << level);
            const int n = (int) m.l.size();
            l = hermite (m.l.data(), n, q);
            r = m.r.empty() ? l : hermite (m.r.data(), n, q);
        }

        // Devuelve false cuando la muestra ha terminado. inc = frames originales por muestra de salida.
        bool next (double inc, const LoopSettings& ls, float& outL, float& outR) noexcept
        {
            outL = outR = 0.0f;
            if (s == nullptr || s->frames < 8)
                return false;

            int level = 0;
            for (double v = inc; v > 1.5 && level < s->numLevels - 1; v *= 0.5)
                ++level;

            double a = 0.0, b = 0.0, fade = 0.0;
            bool looping = false, equalPower = false;
            const double last = (double) (s->frames - 1);

            auto custom = [&] (float from, float to)
            {
                a = from * last;
                b = std::min (std::max (a + 64.0, to * last), (double) s->frames);
                // Con inicio en 0 se deja hueco para el material previo del crossfade
                a = std::max (a, std::min (0.25 * b, 0.25 * s->sampleRate));
                fade = std::min ({ 0.25 * s->sampleRate, 0.5 * (b - a), a });
                looping = b > a + 8.0;
                equalPower = true;
            };
            auto fromFile = [&]
            {
                a = s->loopStart;
                b = s->loopEnd;
                fade = std::min ({ 0.01 * s->sampleRate, 0.5 * (b - a), a });
                looping = true;
            };
            const bool hasFileLoop = s->loopEnd > s->loopStart && s->loopStart >= 0;
            const bool hasZoneLoop = ls.zoneB > ls.zoneA;

            if (! ls.oneShot && ls.mode != loopOff && ! exited)
            {
                const bool forced = ls.forceLoop || ls.mode != loopAuto;
                if (hasZoneLoop)
                    custom (ls.zoneA, ls.zoneB);
                else if (ls.forceLoop && (ls.start01 > 0.0005f || ls.end01 < 0.9995f))
                    custom (ls.start01, ls.end01);
                else if (hasFileLoop)
                    fromFile();
                else if (forced)
                    custom (0.0f, 1.0f);
            }

            const int direction = looping ? ls.dir : (int) dirForward;
            if (! looping)
                sign = 1.0;

            // SUSTAIN: al soltar sale del bucle, fuera de la zona de crossfade para no hacer clic
            if (looping && ls.released && ls.mode == loopSustain)
            {
                const bool inFade = direction == dirForward ? (pos > b - fade && pos < b)
                                  : direction == dirBackward && sign < 0.0 && pos < a + fade;
                if (! inFade)
                {
                    exited = true;
                    looping = false;
                    sign = 1.0;
                }
            }

            if (looping)
            {
                const double len = b - a;
                if (direction == dirForward)
                {
                    sign = 1.0;
                    if (pos >= b)
                        pos = a + std::fmod (pos - a, len);
                }
                else if (sign > 0.0 && pos >= b) // llega al final: invierte
                {
                    sign = -1.0;
                    pos = std::max (a, b - (pos - b));
                }
                else if (sign < 0.0 && pos <= a)
                {
                    if (direction == dirPingPong)
                    {
                        sign = 1.0;
                        pos = std::min (b, a + (a - pos));
                    }
                    else
                        pos = b - std::fmod (a - pos, len);
                }
            }
            else if (pos >= last)
                return false;

            readAt (pos, level, outL, outR);

            // Crossfade en el salto (forward y backward); ping-pong es continuo
            double other = 0.0, t = -1.0;
            if (looping && fade >= 1.0 && direction == dirForward && pos > b - fade)
            {
                other = pos - (b - a);
                t = (pos - (b - fade)) / fade;
            }
            else if (looping && fade >= 1.0 && direction == dirBackward && sign < 0.0 && pos < a + fade)
            {
                other = pos + (b - a);
                t = (a + fade - pos) / fade;
            }

            if (t >= 0.0)
            {
                float l2 = 0.0f, r2 = 0.0f;
                readAt (other, level, l2, r2);
                const float x = (float) std::min (t, 1.0);
                const float g1 = equalPower ? std::cos (x * 1.5707963f) : 1.0f - x;
                const float g2 = equalPower ? std::sin (x * 1.5707963f) : x;
                outL = outL * g1 + l2 * g2;
                outR = outR * g1 + r2 * g2;
            }
            else if (! looping)
            {
                const double remaining = last - pos;
                if (remaining < 64.0) // evita el clic al final
                {
                    const float g = (float) (remaining / 64.0);
                    outL *= g;
                    outR *= g;
                }
            }

            pos += inc * sign;
            return true;
        }
    };
}
