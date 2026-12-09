#include "DistortionDsp.h"
#include <cstdio>
#include <vector>
#include <random>
#include <chrono>
using namespace distortion;

static void testHalfBand()
{
    // impulso por up1 -> dn1 : retardo y ganancia
    Chan c;
    std::vector<float> y;
    for (int n = 0; n < 200; ++n)
    {
        float a0, a1;
        c.up1.process (n == 0 ? 1.0f : 0.0f, a0, a1);
        y.push_back (c.dn1.process (a0, a1));
    }
    int pk = 0; float m = 0;
    for (int i = 0; i < 200; ++i) if (std::fabs (y[i]) > m) { m = std::fabs (y[i]); pk = i; }
    std::printf ("HB1 up->down: peak at %d (expected %d), value %.5f\n", pk, kHb1C, y[pk]);

    // DC gain & sine gains
    for (double f : { 0.01, 0.1, 0.25, 0.35, 0.40 })
    {
        Chan d; double e = 0, ein = 0;
        for (int n = 0; n < 4000; ++n)
        {
            float x = (float) std::sin (2 * kPiD * f * n), a0, a1;
            d.up1.process (x, a0, a1);
            float o = d.dn1.process (a0, a1);
            if (n > 500) { e += o * o; ein += x * x; }
        }
        std::printf ("  1-stage gain at %.2f fs: %.4f dB\n", f, 10 * std::log10 (e / ein));
    }
    // 4x chain delay
    Chan d; std::vector<float> yy;
    for (int n = 0; n < 200; ++n)
    {
        float a0, a1, b0, b1, b2, b3;
        d.up1.process (n == 0 ? 1.0f : 0.0f, a0, a1);
        d.up2.process (a0, b0, b1); d.up2.process (a1, b2, b3);
        float d0 = d.dn2.process (b0, b1), d1 = d.dn2.process (b2, b3);
        yy.push_back (d.dn1.process (d0, d1));
    }
    pk = 0; m = 0;
    for (int i = 0; i < 200; ++i) if (std::fabs (yy[i]) > m) { m = std::fabs (yy[i]); pk = i; }
    std::printf ("4x chain peak at %d (expected ~30.5), value %.5f\n", pk, yy[pk]);
}

template <class Sh>
static void checkF1 (const char* name, const Sh& sh)
{
    double worst = 0;
    for (double u = -12; u <= 12; u += 0.0137)
    {
        const double h = 1e-5;
        const double d = (sh.F1 (u + h) - sh.F1 (u - h)) / (2 * h);
        worst = std::max (worst, std::fabs (d - sh.f (u)));
    }
    std::printf ("F1'==f  %-10s worst err %.2e   F1(0)=%.1e\n", name, worst, sh.F1 (0.0));
}

static void testPrimitives()
{
    ShaperCtx c; c.shape = 0.5f;
    checkF1 ("Tube", ShTube (c)); checkF1 ("Tape", ShTape (c)); checkF1 ("Soft", ShSoft (c));
    checkF1 ("Overdrive", ShOverdrive (c)); checkF1 ("Fuzz", ShFuzz (c)); checkF1 ("Hard", ShHard (c));
    checkF1 ("Fold.5", ShFold (c)); checkF1 ("Rect.5", ShRect (c));
    for (float s : { 0.0f, 1.0f }) { c.shape = s; checkF1 (s == 0 ? "Fold0" : "Fold1", ShFold (c)); checkF1 (s == 0 ? "Rect0" : "Rect1", ShRect (c)); }
}

static void renderTo (const char* path, Settings s, double sr, double freq, double amp, int n)
{
    Processor p; p.prepare (sr); s.on = true; p.setSettings (s); p.reset(); p.setSettings (s);
    std::vector<float> L (n), R (n);
    for (int i = 0; i < n; ++i) L[i] = R[i] = (float) (amp * std::sin (2 * kPiD * freq * i / sr));
    for (int pos = 0; pos < n; pos += 480) p.process (L.data() + pos, R.data() + pos, std::min (480, n - pos));
    FILE* f = std::fopen (path, "wb"); std::fwrite (L.data(), 4, n, f); std::fclose (f);
}

int main (int argc, char** argv)
{
    testHalfBand();
    testPrimitives();
    if (argc > 1 && std::string (argv[1]) == "render")
    {
        const char* names[] = { "tube","tape","soft","od","fuzz","hard","fold","rect","crush" };
        for (int t = 0; t < 9; ++t)
            for (int q = 0; q < 3; ++q)
            {
                Settings s; s.type = (Type) t; s.quality = (Quality) q; s.drive = 0.8f; s.mix = 1.0f; s.shape = 0.5f;
                char path[128]; std::snprintf (path, sizeof path, "/tmp/r_%s_%d.f32", names[t], q);
                renderTo (path, s, 44100.0, 5003.0, 0.5, 44100);
            }
        // referencia 16x (llamando muchas veces con sr alta): ver python
    }
    return 0;
}
