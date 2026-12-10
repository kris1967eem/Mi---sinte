#include "EqDsp.h"
#include <cstdio>
#include <vector>
#include <random>
#include <chrono>
using namespace eq;

// Respuesta analogica objetivo (RBJ analogico) para medir el cramping
static double analogDb (BandKind k, double f0, double G, double Q, double f)
{
    const double x = f / f0; const double A = std::pow (10.0, G / 40.0);
    double m2 = 1.0;
    if (k == BandKind::Bell) m2 = ((1-x*x)*(1-x*x) + x*x*A*A/(Q*Q)) / ((1-x*x)*(1-x*x) + x*x/(A*A*Q*Q));
    if (k == BandKind::LowShelf) m2 = A*A*((A-x*x)*(A-x*x) + x*x*A/(Q*Q)) / ((1-A*x*x)*(1-A*x*x) + x*x*A/(Q*Q));
    if (k == BandKind::HighShelf) m2 = A*A*((1-A*x*x)*(1-A*x*x) + x*x*A/(Q*Q)) / ((A-x*x)*(A-x*x) + x*x*A/(Q*Q));
    return 10.0 * std::log10 (m2);
}

int main()
{
    const double sr = 44100.0;

    // 1. Fidelidad respecto al prototipo analogico (error maximo hasta 20 kHz)
    std::printf ("Error maximo vs prototipo analogico (dB), 20 Hz - 20 kHz, fs=44.1k (peor caso G=+-18, Q=2):\n");
    for (auto kind : { BandKind::Bell, BandKind::LowShelf, BandKind::HighShelf })
    {
        std::printf ("  %-10s", kind == BandKind::Bell ? "Bell" : kind == BandKind::LowShelf ? "LowShelf" : "HighShelf");
        for (double f0 : { 100.0, 1000.0, 4000.0, 8000.0, 12000.0, 16000.0 })
        {
            double worst = 0;
            for (double G : { -18.0, -6.0, 6.0, 18.0 })
                for (double Q : { 0.5, 1.0, 2.0 })
                {
                    const auto cas = design (kind, sr, f0, G, Q, 0);
                    for (double f = 20; f <= 20000; f *= 1.02)
                        worst = std::max (worst, std::fabs (magnitudeDb (cas, f, sr) - analogDb (kind, f0, G, Q, f)));
                }
            std::printf ("  %5.0fHz:%5.2f", f0, worst);
        }
        std::printf ("\n");
    }

    // 2. Identidad a 0 dB, simetria corte/realce, pendiente de los filtros
    {
        const auto c0 = design (BandKind::Bell, sr, 1000, 0.0, 1, 0);
        const auto up = design (BandKind::Bell, sr, 3000, 12.0, 1.5, 0);
        const auto dn = design (BandKind::Bell, sr, 3000, -12.0, 1.5, 0);
        double sym = 0; for (double f = 20; f < 20000; f *= 1.05) sym = std::max (sym, std::fabs (magnitudeDb (up, f, sr) + magnitudeDb (dn, f, sr)));
        std::printf ("0 dB -> %d secciones (0 = transparente). Simetria realce/corte: %.2e dB\n", c0.n, sym);
        for (int s = 0; s < 4; ++s)
        {
            const auto hp = design (BandKind::HighPass, sr, 1000, 0, 0.7, s);
            const auto lp = design (BandKind::LowPass, sr, 1000, 0, 0.7, s);
            std::printf ("  slope %d: HP -3dB:%.2f  HP a 1 octava abajo:%.1f dB  LP a 1 octava arriba:%.1f dB  (esperado %d)\n", s,
                         magnitudeDb (hp, 1000, sr), magnitudeDb (hp, 500, sr), magnitudeDb (lp, 2000, sr), -12 * (s + 1));
        }
    }

    // 3. Procesador: estabilidad y clics con extremos y automatizacion
    std::mt19937 rng (3); std::uniform_real_distribution<float> U (-1, 1);
    {
        Processor p; p.prepare (sr); Settings s; s.on = true;
        for (int i = 0; i < kNumBands; ++i) { s.bands[(size_t) i].on = true; s.bands[(size_t) i].gainDb = (i & 1) ? 24.0f : -24.0f; s.bands[(size_t) i].q = 18.0f; s.bands[(size_t) i].slope = 3; s.bands[(size_t) i].mode = i % 3; }
        s.bands[0].freq = 20; s.bands[7].freq = 20000;
        p.setSettings (s); p.reset(); p.setSettings (s);
        std::vector<float> L (88200), R (88200); int bad = 0; double pk = 0;
        for (int i = 0; i < 88200; ++i) { L[i] = U (rng); R[i] = U (rng); }
        for (int pos = 0; pos < 88200; pos += 311)
        {
            if ((pos / 311) % 5 == 0) { for (int b = 0; b < kNumBands; ++b) { s.bands[(size_t) b].freq = 20.0f + U (rng) * U (rng) * 20000.0f * 0.5f + 2000.0f * (1 + U (rng)); s.bands[(size_t) b].gainDb = 24 * U (rng); } p.setSettings (s); }
            p.process (L.data() + pos, R.data() + pos, std::min (311, 88200 - pos));
        }
        for (int i = 0; i < 88200; ++i) { if (! std::isfinite (L[i]) || ! std::isfinite (R[i])) ++bad; pk = std::max (pk, (double) std::fabs (L[i])); }
        std::printf ("Estabilidad extrema: no finitos=%d pico=%.1f\n", bad, pk);
    }
    auto maxJump = [] (const std::vector<float>& v, int a, int b) { double m = 0; for (int i = a + 1; i < b; ++i) m = std::max (m, (double) std::fabs (v[i] - v[i - 1])); return m; };
    auto runAuto = [&] (const char* label, auto&& action)
    {
        Processor p; p.prepare (sr); Settings s; s.on = true; s.bands[3].gainDb = 6.0f; s.bands[5].gainDb = -4.0f;
        p.setSettings (s); p.reset(); p.setSettings (s);
        const int n = 44100; std::vector<float> L (n), R (n);
        for (int i = 0; i < n; ++i) L[i] = R[i] = 0.5f * (float) std::sin (2 * kPiD * 220.0 * i / sr);
        for (int pos = 0; pos < n; pos += 256) { if (pos == 22016) action (s); p.setSettings (s); p.process (L.data() + pos, R.data() + pos, std::min (256, n - pos)); }
        std::printf ("  %-34s salto max antes %.4f despues %.4f\n", label, maxJump (L, 12000, 22000), maxJump (L, 22016, 30000));
    };
    std::printf ("Clics (seno 220 Hz; el salto normal es ~0.016):\n");
    runAuto ("ON -> OFF", [] (Settings& s) { s.on = false; });
    runAuto ("Bell 1k: freq 1k -> 200 Hz", [] (Settings& s) { s.bands[3].freq = 200; });
    runAuto ("Bell 1k: gain +6 -> +24", [] (Settings& s) { s.bands[3].gainDb = 24; });
    runAuto ("Bell Q 1 -> 18", [] (Settings& s) { s.bands[3].q = 18; });
    runAuto ("Bell off", [] (Settings& s) { s.bands[3].on = false; });
    runAuto ("HP on (24 dB/oct, 150 Hz)", [] (Settings& s) { s.bands[0].on = true; s.bands[0].freq = 150; s.bands[0].slope = 1; });
    runAuto ("LP on (48 dB/oct, 300 Hz)", [] (Settings& s) { s.bands[7].on = true; s.bands[7].freq = 300; s.bands[7].slope = 3; });
    runAuto ("Bell -> Mid mode", [] (Settings& s) { s.bands[3].mode = 1; });
    runAuto ("Output 0 -> +12 dB", [] (Settings& s) { s.outputDb = 12; });

    // 4. Mid/Side: banda Side no toca una senal mono; banda Mid no toca una senal solo-side
    {
        auto run = [&] (int mode, bool monoIn)
        {
            Processor p; p.prepare (sr); Settings s; s.on = true; s.quality = 0; s.bands[3].gainDb = 12; s.bands[3].freq = 440; s.bands[3].mode = mode;
            p.setSettings (s); p.reset(); p.setSettings (s);
            std::vector<float> L (20000), R (20000);
            for (int i = 0; i < 20000; ++i) { float v = 0.3f * (float) std::sin (2 * kPiD * 440.0 * i / sr); L[i] = v; R[i] = monoIn ? v : -v; }
            auto ref = L;
            for (int pos = 0; pos < 20000; pos += 512) p.process (L.data() + pos, R.data() + pos, std::min (512, 20000 - pos));
            double d = 0, g = 0; for (int i = 10000; i < 20000; ++i) { d = std::max (d, (double) std::fabs (L[i] - ref[i])); g = std::max (g, (double) std::fabs (L[i])); }
            return std::make_pair (d, g / 0.3);
        };
        auto a = run (2, true), b = run (1, false), c = run (1, true), d = run (0, true);
        std::printf ("M/S: Side sobre mono: dif %.1e | Mid sobre side-only: dif %.1e | Mid sobre mono: ganancia %.2fx (esperado 3.98) | Stereo: %.2fx\n", a.first, b.first, c.second, d.second);
    }
    // 5. OFF transparente
    {
        Settings s; Processor p; p.prepare (sr); p.setSettings (s); p.reset();
        std::vector<float> L (1000), R (1000); for (int i = 0; i < 1000; ++i) L[i] = R[i] = U (rng);
        auto c = L; p.process (L.data(), R.data(), 1000); double d = 0; for (int i = 0; i < 1000; ++i) d = std::max (d, (double) std::fabs (L[i] - c[i]));
        std::printf ("OFF: diferencia %.1e\n", d);
    }
    // 6. CPU
    for (int nb : { 0, 3, 8 })
    {
        Processor p; p.prepare (sr); Settings s; s.on = true;
        for (int i = 0; i < kNumBands; ++i) { auto& b = s.bands[(size_t) i]; b.on = (i < nb) || (nb == 8); b.gainDb = (i + 1) * 1.5f; b.slope = 3; }
        if (nb == 8) { s.bands[0].on = s.bands[7].on = true; }
        p.setSettings (s); p.reset(); p.setSettings (s);
        std::vector<float> L (512), R (512); const int blocks = 3000;
        auto t0 = std::chrono::high_resolution_clock::now();
        for (int b = 0; b < blocks; ++b) { for (int i = 0; i < 512; ++i) L[i] = R[i] = 0.3f * (float) std::sin (0.05 * (i + b * 512)); p.process (L.data(), R.data(), 512); }
        auto t1 = std::chrono::high_resolution_clock::now();
        const double ns = std::chrono::duration<double, std::nano> (t1 - t0).count() / (blocks * 512.0);
        std::printf ("CPU %d bandas activas (8 = todas, HP/LP a 48 dB/oct): %.0f ns/muestra (%.2f%% de un nucleo a 44.1k)\n", nb, ns, ns * 44100 * 1e-7);
    }

    // 7. Respuesta MEDIDA del procesador completo vs curva analogica (bell +18 dB Q=2 a 8 kHz y 12 kHz)
    for (double f0 : { 8000.0, 12000.0 })
    {
        std::printf ("Respuesta medida hasta 18 kHz, Bell %.0f Hz +18 dB Q2 (dB): ", f0);
        for (int q = 0; q < 2; ++q)
        {
            double worst = 0;
            for (double f : { 2000.0, 5000.0, 8000.0, 10000.0, 12000.0, 14000.0, 16000.0, 18000.0 })
            {
                Processor p; p.prepare (sr); Settings s; s.on = true; s.quality = q; s.bands[3].freq = (float) f0; s.bands[3].gainDb = 18; s.bands[3].q = 2;
                p.setSettings (s); p.reset(); p.setSettings (s);
                const int n = 20000; std::vector<float> L (n), R (n);
                for (int i = 0; i < n; ++i) L[i] = R[i] = 0.2f * (float) std::sin (2 * kPiD * f * i / sr);
                for (int pos = 0; pos < n; pos += 512) p.process (L.data() + pos, R.data() + pos, std::min (512, n - pos));
                double pk = 0; for (int i = 10000; i < n; ++i) pk = std::max (pk, (double) std::fabs (L[i]));
                const double meas = 20 * std::log10 (pk / 0.2);
                worst = std::max (worst, std::fabs (meas - analogDb (BandKind::Bell, f0, 18, 2, f)));
            }
            std::printf ("%s max err %.2f   ", q ? "High(2x)" : "Standard", worst);
        }
        std::printf ("\n");
    }
    // planicidad con todo plano: pasa por el sobremuestreo?
    {
        Processor p; p.prepare (sr); Settings s; s.on = true; s.quality = 1; p.setSettings (s); p.reset(); p.setSettings (s);
        std::printf ("Planicidad con bandas a 0 dB, calidad High (dB): ");
        for (double f : { 100.0, 1000.0, 10000.0, 16000.0, 18000.0, 19000.0, 20000.0, 21000.0 })
        {
            Processor q; q.prepare (sr); q.setSettings (s); q.reset(); q.setSettings (s);
            const int n = 20000; std::vector<float> L (n), R (n);
            for (int i = 0; i < n; ++i) L[i] = R[i] = 0.2f * (float) std::sin (2 * kPiD * f * i / sr);
            for (int pos = 0; pos < n; pos += 512) q.process (L.data() + pos, R.data() + pos, std::min (512, n - pos));
            double pk = 0; for (int i = 10000; i < n; ++i) pk = std::max (pk, (double) std::fabs (L[i]));
            std::printf ("%.0fHz:%.2f ", f, 20 * std::log10 (pk / 0.2));
        }
        std::printf ("  latencia=%d muestras\n", p.getLatency());
    }
    return 0;
}
