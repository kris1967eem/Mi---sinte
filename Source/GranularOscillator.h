#pragma once
// ============================================================================
//  GranularOscillator.h  -  Oscilador granular de MiSinte (DSP puro, solo cabecera)
//
//  - Pool estatico de 32 granos por motor (std::array, sin memoria dinamica en audio).
//  - Ventanas pre-calculadas (Hann / Triangle / Trapezoid) en tablas de 1024 + 1 muestras.
//  - Paneo de potencia constante pre-calculado en tabla (sin sin/cos en el bucle de audio).
//  - Lectura del sample con interpolacion lineal; sample mono o estereo (SamplerData).
//  - Nada de new/malloc/locks/trigonometria dentro de process(): todo se reserva y calcula
//    en el constructor, en prepare() o en setData() (hilo de mensajes).
//  - Un motor por voz y por capa (el granular no usa unison).
// ============================================================================
#include <juce_audio_basics/juce_audio_basics.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>
#include "NoiseSamplerEngine.h"   // SamplerData (el granular reutiliza el mismo contenedor de audio)

namespace granular
{
    inline constexpr int kMaxGrains   = 32;
    inline constexpr int kWindowSize  = 1024;
    inline constexpr int kPanSteps    = 256;
    inline constexpr int kNumShapes   = 3;
    inline constexpr int kNumDivs     = 11;
    inline constexpr int kNumQuants   = 15;
    inline constexpr int kNumModes    = 5;
    inline constexpr int kNumLinks    = 3;
    inline constexpr int kMaxQuantNotes = 49;     // -24..+24 semitonos
    inline constexpr double kMakeup   = 1.8;     // ganancia de compensacion (las nubes de granos suenan mas bajas que un oscilador)

    // Divisiones ritmicas en pulsos (negra = 1): 1/1, 1/2, 1/4, 1/8, 1/16, 1/32 y tresillos 1/2T..1/32T
    inline constexpr double kDivBeats[kNumDivs] =
    {
        4.0, 2.0, 1.0, 0.5, 0.25, 0.125,
        4.0 / 3.0, 2.0 / 3.0, 1.0 / 3.0, 1.0 / 6.0, 1.0 / 12.0
    };

    // Modos de reproduccion del cabezal
    enum PlayMode { kForward = 0, kBackward, kOneShot, kCycle, kPingPong };

    // Enlace de la velocidad de SCAN: libre / sigue el tono de la nota / sigue el tempo del host
    enum ScanLink { kLinkFree = 0, kLinkPitch, kLinkTempo };

    // Patrones de notas (semitonos dentro de una octava) para cuantizar el Pitch Spray.
    // Indice 0 = Off (sin cuantizar), 1 = Octaves, 2 = Oct+5th, 3 = Pentatonic (los 4 primeros
    // mantienen el orden de la version anterior para no romper proyectos guardados).
    inline constexpr int kQuantPatternSize[kNumQuants] = { 0, 1, 2, 5, 5, 7, 7, 7, 7, 6, 12, 3, 3, 4, 4 };
    inline constexpr int kQuantPattern[kNumQuants][12] =
    {
        { 0 },                                       // Off
        { 0 },                                       // Octaves
        { 0, 7 },                                    // Oct+5th
        { 0, 2, 4, 7, 9 },                           // Pentatonic (mayor)
        { 0, 3, 5, 7, 10 },                          // Pent Minor
        { 0, 2, 4, 5, 7, 9, 11 },                    // Major
        { 0, 2, 3, 5, 7, 8, 10 },                    // Minor (natural)
        { 0, 2, 3, 5, 7, 9, 10 },                    // Dorian
        { 0, 1, 3, 5, 7, 8, 10 },                    // Phrygian
        { 0, 2, 4, 6, 8, 10 },                       // Whole Tone
        { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 },    // Chromatic
        { 0, 4, 7 },                                 // Maj Chord
        { 0, 3, 7 },                                 // Min Chord
        { 0, 4, 7, 11 },                             // Maj7 Chord
        { 0, 3, 7, 10 }                              // Min7 Chord
    };

    // ------------------------------------------------------------------------
    //  Valores de parametros (se leen de los atomics del APVTS una vez por chunk)
    // ------------------------------------------------------------------------
    struct GranularParamValues
    {
        float pos      = 0.3f;     // 0..1  punto base de lectura
        float scan     = 0.0f;     // -2..+2 (x velocidad real), 0 = freeze
        float sizeMs   = 120.0f;   // 5..500 ms
        float densHz   = 20.0f;    // 1..100 Hz (modo libre)
        bool  sync     = false;    // false = Free Hz, true = Tempo Sync
        int   div      = 4;        // indice en kDivBeats
        int   shape    = 0;        // 0 Hann, 1 Triangle, 2 Trapezoid
        float spray    = 0.1f;     // 0..1 dispersion de posicion
        float pspray   = 0.0f;     // 0..1 dispersion de tono (x24 semitonos)
        int   quant    = 0;        // 0 Off, 1.. = indice en kQuantPattern
        float reverse  = 0.0f;     // 0..1 probabilidad de grano invertido
        float spread   = 0.5f;     // 0..1 dispersion estereo
        bool  keyTrack = true;     // true: el tono sigue la nota MIDI (C4 = tono original)
        float jitter   = 0.0f;     // 0..1 aleatoriedad del tiempo de nacimiento de cada grano
        float gainDb   = 0.0f;     // -36..+36 dB ganancia del sample
        int   mode     = kForward; // modo de reproduccion del cabezal (PlayMode)
        int   link     = kLinkFree;// enlace de la velocidad de scan (ScanLink)
    };

    // En modo Tempo Sync, DENSITY pasa a ser "granos por paso" (1..8, escala logaritmica)
    inline int grainsPerStep (float densHz)
    {
        const double d = std::max (1.0, std::min (100.0, (double) densHz));
        const double t = std::log (d) / std::log (100.0);
        return std::max (1, std::min (8, 1 + (int) (t * 7.999)));
    }

    // ------------------------------------------------------------------------
    //  Resultado del analisis del sample (lo escribe el hilo de mensajes al cargar, lo lee el audio)
    // ------------------------------------------------------------------------
    struct GranularSampleInfo
    {
        std::atomic<float> bpm { 0.0f };        // 0 = sin tempo detectado
        std::atomic<int>   beats { 0 };         // pulsos que dura el sample (0 = desconocido)
    };

    // ------------------------------------------------------------------------
    //  Estado visual lock-free (lo escribe el hilo de audio, lo lee el visor a 30 FPS)
    // ------------------------------------------------------------------------
    struct GranularDisplayState
    {
        std::atomic<float> head { 0.0f };          // posicion real del cabezal (0..1)
        std::atomic<int>   writes { 0 };           // contador: si no cambia, no hay voz granular sonando
        std::array<std::atomic<float>, kMaxGrains> gPos {};    // posicion de lectura del grano (0..1)
        std::array<std::atomic<float>, kMaxGrains> gPan {};    // panorama (-1..+1)
        std::array<std::atomic<float>, kMaxGrains> gAlpha {};  // envolvente actual (0 = grano inactivo)
        std::array<std::atomic<float>, kMaxGrains> gRev {};    // 1 = grano invertido

        GranularDisplayState()
        {
            for (int i = 0; i < kMaxGrains; ++i)
            {
                gPos[(size_t) i].store (0.0f);
                gPan[(size_t) i].store (0.0f);
                gAlpha[(size_t) i].store (0.0f);
                gRev[(size_t) i].store (0.0f);
            }
        }
    };

    // ------------------------------------------------------------------------
    //  Tablas estaticas (ventanas y paneo). Se construyen al crear el primer motor.
    // ------------------------------------------------------------------------
    struct Tables
    {
        float win[kNumShapes][kWindowSize + 1] {};
        float panL[kPanSteps] {};
        float panR[kPanSteps] {};
        int   quantCount[kNumQuants] {};
        int   quantVals[kNumQuants][kMaxQuantNotes] {};

        Tables()
        {
            const double pi = std::acos (-1.0);

            // Conjuntos de transposicion de cada modo: todas las notas del patron entre -24 y +24,
            // ordenadas de la mas cercana a la raiz a la mas lejana (asi un Pitch Spray pequeno solo
            // alcanza las notas proximas y al subirlo se abren las demas).
            for (int q = 1; q < kNumQuants; ++q)
            {
                int n = 0;
                for (int v = -24; v <= 24; ++v)
                {
                    const int pc = ((v % 12) + 12) % 12;
                    for (int k = 0; k < kQuantPatternSize[q]; ++k)
                        if (kQuantPattern[q][k] == pc)
                            quantVals[q][n++] = v;
                }
                // orden por distancia a 0 (a igual distancia, primero la positiva)
                for (int i = 1; i < n; ++i)
                {
                    const int key = quantVals[q][i];
                    int j = i - 1;
                    while (j >= 0 && (std::abs (quantVals[q][j]) > std::abs (key)
                                      || (std::abs (quantVals[q][j]) == std::abs (key) && quantVals[q][j] < key)))
                    {
                        quantVals[q][j + 1] = quantVals[q][j];
                        --j;
                    }
                    quantVals[q][j + 1] = key;
                }
                quantCount[q] = n;
            }

            for (int i = 0; i <= kWindowSize; ++i)
            {
                const double x = (double) i / (double) kWindowSize;

                // Hann (suave, pads)
                win[0][i] = (float) (0.5 * (1.0 - std::cos (2.0 * pi * x)));

                // Triangular (equilibrada)
                win[1][i] = (float) (1.0 - std::abs (2.0 * x - 1.0));

                // Trapezoidal / Tukey (percusiva): rampas cosenoidales del 20 % en cada extremo
                constexpr double r = 0.20;
                double t;
                if (x < r)             t = 0.5 * (1.0 - std::cos (pi * x / r));
                else if (x > 1.0 - r)  t = 0.5 * (1.0 - std::cos (pi * (1.0 - x) / r));
                else                   t = 1.0;
                win[2][i] = (float) t;
            }

            // Los extremos de las ventanas valen exactamente 0
            for (int s = 0; s < kNumShapes; ++s)
            {
                win[s][0] = 0.0f;
                win[s][kWindowSize] = 0.0f;
            }

            // Paneo de potencia constante; x1.4142 para que el centro valga 1.0 en cada canal
            for (int i = 0; i < kPanSteps; ++i)
            {
                const double pan = (double) i / (double) (kPanSteps - 1);      // 0..1
                const double ang = pan * pi * 0.5;
                panL[i] = (float) (std::cos (ang) * 1.41421356);
                panR[i] = (float) (std::sin (ang) * 1.41421356);
            }
        }

        static const Tables& get()
        {
            static const Tables t;
            return t;
        }
    };

    // ------------------------------------------------------------------------
    //  Sample por defecto: acorde sintetizado de 2 s con barrido de brillo (sin trigonometria
    //  por muestra: osciladores por fasor rotatorio). Se genera una sola vez, fuera del audio.
    // ------------------------------------------------------------------------
    inline void computePeaks (SamplerData& d)
    {
        const int len = d.numSamples;
        for (int b = 0; b < SamplerData::kPeakBuckets; ++b)
        {
            const int iStart = (b * len) / SamplerData::kPeakBuckets;
            const int iEnd   = std::max (iStart + 1, ((b + 1) * len) / SamplerData::kPeakBuckets);
            float mn = 1.0f, mx = -1.0f;
            for (int i = iStart; i < iEnd && i < len; ++i)
            {
                float s = d.ch0[(size_t) i];
                if (d.numChannels > 1)
                    s = 0.5f * (s + d.ch1[(size_t) i]);
                mn = std::min (mn, s);
                mx = std::max (mx, s);
            }
            d.peaksMin[(size_t) b] = mn;
            d.peaksMax[(size_t) b] = mx;
        }
    }

    inline std::shared_ptr<SamplerData> makeDefaultSample()
    {
        // Acorde Cmaj9 "pulsado" en arpegio rapido: ataque rapido y caida lenta. Al ser asimetrico
        // (no estacionario) se aprecian Position, Scan y sobre todo Reverse (la caida pasa a crescendo).
        constexpr double sr = 44100.0;
        constexpr int len = 88200;                       // 2 segundos
        constexpr int numNotes = 5;
        constexpr int numHarm = 6;
        const double freqs[numNotes] = { 130.81, 164.81, 196.00, 246.94, 293.66 };
        const double onset[numNotes] = { 0.00, 0.09, 0.18, 0.27, 0.36 };     // segundos
        const double pi = std::acos (-1.0);

        auto data = std::make_shared<SamplerData>();
        data->name = "Default Pluck Chord";
        data->sampleRate = sr;
        data->numChannels = 2;
        data->numSamples = len;
        data->ch0.assign ((size_t) len, 0.0f);
        data->ch1.assign ((size_t) len, 0.0f);

        for (int ch = 0; ch < 2; ++ch)
        {
            auto& out = (ch == 0) ? data->ch0 : data->ch1;

            for (int n = 0; n < numNotes; ++n)
            {
                const int i0 = (int) (onset[n] * sr);
                const double detune = (ch == 0 ? -1.0 : 1.0) * (0.25 + 0.07 * (double) n);

                for (int h = 1; h <= numHarm; ++h)
                {
                    const double w = 2.0 * pi * (freqs[n] * (double) h + detune) / sr;
                    const double cw = std::cos (w), sw = std::sin (w);
                    double c = 1.0, sn = 0.0;                                   // fasor rotatorio
                    const double amp = 1.0 / std::pow ((double) h, 1.2) / (double) numNotes;

                    // Los armonicos agudos se apagan antes (sonido de cuerda pulsada)
                    const double tau = 1.1 / std::pow ((double) h, 0.6);
                    const double decay = std::exp (-1.0 / (tau * sr));
                    const double attackK = std::exp (-1.0 / (0.004 * sr));
                    double dEnv = 1.0, aEnv = 1.0;

                    for (int i = i0; i < len; ++i)
                    {
                        out[(size_t) i] += (float) (sn * amp * dEnv * (1.0 - aEnv));

                        const double cn = c * cw - sn * sw;
                        sn = sn * cw + c * sw;
                        c = cn;
                        dEnv *= decay;
                        aEnv *= attackK;
                    }
                }
            }
        }

        float peak = 0.0f;
        for (int i = 0; i < len; ++i)
            peak = std::max ({ peak, std::abs (data->ch0[(size_t) i]), std::abs (data->ch1[(size_t) i]) });
        if (peak > 1.0e-6f)
        {
            const float g = 0.8f / peak;
            for (int i = 0; i < len; ++i)
            {
                data->ch0[(size_t) i] *= g;
                data->ch1[(size_t) i] *= g;
            }
        }

        computePeaks (*data);
        return data;
    }

    // ------------------------------------------------------------------------
    //  Motor granular (una instancia por voz y capa)
    // ------------------------------------------------------------------------
    class GranularEngine
    {
    public:
        GranularEngine()
        {
            tables = &Tables::get();                       // se construye aqui, fuera del hilo de audio
            static uint32_t seedCounter = 0x1234567u;
            seedCounter += 0x9E3779B9u;
            rng = seedCounter | 1u;
        }

        void prepare (double sampleRate)
        {
            if (sampleRate > 0.0)
                sr = sampleRate;
            fadeStep = (float) (1.0 / std::max (1.0, 0.005 * sr));
            smoothNorm.reset (sr, 0.03);
            smoothNorm.setCurrentAndTargetValue (1.0f);
            killAll();
        }

        void setData (std::shared_ptr<const SamplerData> d)
        {
            data = std::move (d);
            killAll();
            cacheData();
        }

        // Se llama al empezar la nota
        void startNote()
        {
            killAll();
            scanAccum = 0.0;
            finished = false;
            headCache = (double) effPos;
            gridCounter = 0.0;        // el primer grano nace en la primera muestra
            pendingActive = false;
        }

        void reset() { killAll(); }

        bool hasData() const { return nSamples > 8; }

        // Una vez por chunk de control (16 muestras). pitchRatio = velocidad de lectura relativa
        // (1.0 = tono original). posMod = modulacion LFO de la posicion.
        void updateControl (const GranularParamValues& p, double pitchRatio, double bpm, float posMod, double sampleBpm = 0.0)
        {
            if (! hasData())
                return;

            cur = p;
            cur.shape = juce::jlimit (0, kNumShapes - 1, p.shape);
            cur.div   = juce::jlimit (0, kNumDivs - 1, p.div);
            cur.quant = juce::jlimit (0, kNumQuants - 1, p.quant);
            cur.mode  = juce::jlimit (0, kNumModes - 1, p.mode);
            cur.link  = juce::jlimit (0, kNumLinks - 1, p.link);
            if (cur.mode != kOneShot)
                finished = false;

            effPos = juce::jlimit (0.0f, 1.0f, p.pos + posMod);

            cur.jitter = juce::jlimit (0.0f, 1.0f, p.jitter);

            double dens = (double) juce::jlimit (1.0f, 100.0f, p.densHz);
            if (p.sync)
            {
                // Division = pulso base; DENSITY = granos por pulso (repartidos a partes iguales)
                dens = (juce::jmax (20.0, bpm) / 60.0) / kDivBeats[cur.div] * (double) grainsPerStep (p.densHz);
            }
            dens = juce::jlimit (0.25, 400.0, dens);

            if (p.gainDb != lastGainDb)
            {
                lastGainDb = p.gainDb;
                gainLin = std::pow (10.0, (double) juce::jlimit (-60.0f, 48.0f, p.gainDb) / 20.0);
            }

            spawnInterval = sr / dens;
            sizeSamples = juce::jmax (16.0, (double) juce::jlimit (5.0f, 500.0f, p.sizeMs) * 0.001 * sr);

            baseRatio = juce::jlimit (1.0 / 64.0, 32.0, pitchRatio);

            // Velocidad del cabezal (en "veces la velocidad original del archivo"):
            //  Free  = el valor de SCAN tal cual
            //  Pitch = SCAN x tono de la nota -> los granos solapados leen el mismo material y no
            //          hay efecto flanger/phasing (se comporta como un sampler)
            //  Tempo = SCAN x (BPM del host / BPM del sample) -> el loop sigue al tempo del proyecto
            double speed = (double) juce::jlimit (-2.0f, 2.0f, p.scan);
            if (cur.link == kLinkPitch)
                speed *= baseRatio;
            else if (cur.link == kLinkTempo && sampleBpm > 20.0 && bpm > 20.0)
                speed *= bpm / sampleBpm;
            speed = juce::jlimit (-16.0, 16.0, speed);
            if (cur.mode == kBackward)
                speed = -speed;

            const double lenSeconds = (double) nSamples / srcRate;
            headInc = speed / (lenSeconds * sr);

            // Normalizacion segun el solapamiento medio de granos (limitado por el pool)
            const double overlap = juce::jmin ((double) kMaxGrains, dens * sizeSamples / sr);
            smoothNorm.setTargetValue ((float) (kMakeup * gainLin / std::sqrt (juce::jmax (1.0, overlap))));
        }

        void process (float& outL, float& outR)
        {
            outL = 0.0f;
            outR = 0.0f;
            if (! hasData())
                return;

            // Cabezal de recorrido (Scan Speed) segun el modo de reproduccion
            advanceHead();

            // Disparo de granos sobre una rejilla regular. JITTER retrasa aleatoriamente cada grano
            // dentro de su celda: 0 = perfectamente regular, 1 = nube totalmente aleatoria
            // (la densidad media no cambia y el error no se acumula).
            gridCounter -= 1.0;
            if (gridCounter <= 0.0)
            {
                if (pendingActive && ! (cur.mode == kOneShot && finished))
                    spawnGrain();
                gridCounter += spawnInterval;
                if (gridCounter < 1.0)
                    gridCounter = 1.0;
                pendingDelay = (double) cur.jitter * (double) rand01() * spawnInterval;
                pendingActive = true;
            }
            if (pendingActive)
            {
                pendingDelay -= 1.0;
                if (pendingDelay <= 0.0)
                {
                    // One Shot: al llegar al final del archivo ya no nacen granos nuevos
                    if (! (cur.mode == kOneShot && finished))
                        spawnGrain();
                    pendingActive = false;
                }
            }

            const float* c0 = ch0;
            const float* c1 = ch1;
            const int n = nSamples;
            const double maxPos = (double) (n - 1) - 1.0e-4;
            float sumL = 0.0f, sumR = 0.0f;

            for (int i = 0; i < kMaxGrains; ++i)
            {
                Grain& g = grains[(size_t) i];
                if (! g.active)
                    continue;

                const int i0 = (int) g.pos;
                const float fr = (float) (g.pos - (double) i0);
                const int i1 = i0 + 1;               // pos < n-1 siempre: i1 es valido

                const float aL = c0[i0];
                const float sL = aL + (c0[i1] - aL) * fr;
                float sR = sL;
                if (c1 != nullptr)
                {
                    const float aR = c1[i0];
                    sR = aR + (c1[i1] - aR) * fr;
                }

                const float wp = g.phase * (float) kWindowSize;
                const int wi = (int) wp;
                const float* w = tables->win[g.shape];
                const float win = (w[wi] + (w[wi + 1] - w[wi]) * (wp - (float) wi)) * g.fade;

                sumL += sL * win * g.gl;
                sumR += sR * win * g.gr;

                if (g.stopping)
                {
                    g.fade -= fadeStep;
                    if (g.fade <= 0.0f)
                    {
                        g.active = false;
                        --activeCount;
                        continue;
                    }
                }
                else
                {
                    // En One Shot el grano se detiene en el borde y se desvanece suavemente sin rebotar
                    // hacia atras. En los demas modos rebota para evitar clics.
                    g.pos += g.inc;
                    if (g.pos >= maxPos)
                    {
                        if (cur.mode == kOneShot)
                        {
                            g.pos = maxPos;
                            g.inc = 0.0;
                            g.stopping = true;
                        }
                        else
                        {
                            g.pos = std::max (0.0, 2.0 * maxPos - g.pos);
                            g.inc = -g.inc;
                        }
                    }
                    else if (g.pos < 0.0)
                    {
                        if (cur.mode == kOneShot)
                        {
                            g.pos = 0.0;
                            g.inc = 0.0;
                            g.stopping = true;
                        }
                        else
                        {
                            g.pos = std::min (maxPos, -g.pos);
                            g.inc = -g.inc;
                        }
                    }
                }

                g.phase += g.phaseInc;
                if (g.phase >= 1.0f)
                {
                    g.active = false;
                    --activeCount;
                }
            }

            const float norm = smoothNorm.getNextValue();
            outL = sumL * norm;
            outR = sumR * norm;
        }

        // Publica el estado visual (solo la voz mas reciente). Llamar como mucho una vez por bloque.
        void publish (GranularDisplayState& d) const
        {
            d.head.store ((float) headNow(), std::memory_order_relaxed);
            const double inv = (nSamples > 0) ? 1.0 / (double) nSamples : 0.0;

            for (int i = 0; i < kMaxGrains; ++i)
            {
                const Grain& g = grains[(size_t) i];
                if (g.active)
                {
                    const float wp = g.phase * (float) kWindowSize;
                    const int wi = juce::jlimit (0, kWindowSize - 1, (int) wp);
                    d.gPos[(size_t) i].store ((float) (g.pos * inv), std::memory_order_relaxed);
                    d.gPan[(size_t) i].store (g.pan, std::memory_order_relaxed);
                    d.gAlpha[(size_t) i].store (tables->win[g.shape][wi] * g.fade, std::memory_order_relaxed);
                    d.gRev[(size_t) i].store (g.reversed ? 1.0f : 0.0f, std::memory_order_relaxed);
                }
                else
                {
                    d.gAlpha[(size_t) i].store (0.0f, std::memory_order_relaxed);
                }
            }
            d.writes.fetch_add (1, std::memory_order_relaxed);
        }

        int getActiveGrains() const { return activeCount; }
        double headNow() const { return headCache; }

    private:
        struct Grain
        {
            bool   active = false;
            bool   stopping = false;
            int    shape = 0;
            double pos = 0.0;          // posicion de lectura en muestras (fraccionaria)
            double inc = 1.0;          // muestras de origen por muestra de salida (negativo = invertido)
            float  phase = 0.0f;       // fase de la ventana 0..1
            float  phaseInc = 0.0f;
            float  fade = 1.0f;        // atenuacion al detenerse en el borde en modo One Shot
            float  gl = 0.0f, gr = 0.0f;
            float  pan = 0.0f;
            bool   reversed = false;   // solo para el visor (el rebote en bordes invierte inc)
        };

        // Mueve el cabezal una muestra. scanAccum = desplazamiento respecto a Position
        // (en fraccion del archivo); headCache = posicion absoluta resultante (0..1).
        void advanceHead()
        {
            const double pos = (double) effPos;

            switch (cur.mode)
            {
                case kOneShot:
                {
                    if (finished)
                        break;
                    scanAccum += headInc;
                    double h = pos + scanAccum;
                    if (h >= 1.0)      { h = 1.0; if (headInc > 0.0) { finished = true; scanAccum = 1.0 - pos; } }
                    else if (h <= 0.0) { h = 0.0; if (headInc < 0.0) { finished = true; scanAccum = -pos; } }
                    headCache = h;
                    break;
                }
                case kCycle:
                {
                    // Repite el tramo entre Position y el final (o el principio, si va hacia atras)
                    scanAccum += headInc;
                    if (headInc >= 0.0)
                    {
                        const double len = std::max (1.0e-3, 1.0 - pos);
                        if (scanAccum < 0.0) scanAccum = 0.0;
                        else if (scanAccum >= len) scanAccum = std::fmod (scanAccum, len);
                    }
                    else
                    {
                        const double len = std::max (1.0e-3, pos);
                        if (scanAccum > 0.0) scanAccum = 0.0;
                        else if (-scanAccum >= len) scanAccum = -std::fmod (-scanAccum, len);
                    }
                    headCache = std::min (1.0, std::max (0.0, pos + scanAccum));
                    break;
                }
                case kPingPong:
                {
                    // Rebota entre el principio y el final del archivo (onda triangular)
                    scanAccum += headInc;
                    scanAccum = std::fmod (scanAccum, 2.0);
                    double u = std::fmod (pos + scanAccum, 2.0);
                    if (u < 0.0) u += 2.0;
                    headCache = (u <= 1.0) ? u : 2.0 - u;
                    break;
                }
                case kForward:
                case kBackward:
                default:
                {
                    // Bucle continuo: al llegar a un extremo continua por el otro
                    scanAccum += headInc;
                    scanAccum -= std::floor (scanAccum);
                    double h = pos + scanAccum;
                    h -= std::floor (h);
                    headCache = h;
                    break;
                }
            }
        }

        void killAll()
        {
            for (auto& g : grains)
                g.active = false;
            activeCount = 0;
        }

        void cacheData()
        {
            ch0 = nullptr;
            ch1 = nullptr;
            nSamples = 0;
            srcRate = 44100.0;

            if (data != nullptr && data->numSamples > 8 && data->ch0.size() >= (size_t) data->numSamples)
            {
                nSamples = data->numSamples;
                ch0 = data->ch0.data();
                if (data->numChannels > 1 && data->ch1.size() >= (size_t) data->numSamples)
                    ch1 = data->ch1.data();
                srcRate = data->sampleRate > 0.0 ? data->sampleRate : 44100.0;
            }
        }

        float rand01()
        {
            rng ^= rng << 13;
            rng ^= rng >> 17;
            rng ^= rng << 5;
            return (float) (rng >> 8) * (1.0f / 16777216.0f);
        }

        float pitchOffsetSemitones()
        {
            if (cur.pspray <= 0.0005f)
                return 0.0f;

            const float maxSt = juce::jlimit (0.0f, 1.0f, cur.pspray) * 24.0f;

            if (cur.quant == 0)
                return (rand01() * 2.0f - 1.0f) * maxSt;

            const int* set = tables->quantVals[cur.quant];
            const int count = tables->quantCount[cur.quant];

            int valid = 1;                       // la raiz (0) siempre esta primera
            while (valid < count && (float) std::abs (set[valid]) <= maxSt + 0.001f)
                ++valid;

            const int idx = juce::jmin (valid - 1, (int) (rand01() * (float) valid));
            return (float) set[idx];
        }

        void spawnGrain()
        {
            if (activeCount >= kMaxGrains || (cur.mode == kOneShot && finished))
                return;

            int slot = -1;
            for (int k = 0; k < kMaxGrains; ++k)
            {
                const int idx = (nextSlot + k) & (kMaxGrains - 1);
                if (! grains[(size_t) idx].active)
                {
                    slot = idx;
                    break;
                }
            }
            if (slot < 0)
                return;
            nextSlot = (slot + 1) & (kMaxGrains - 1);

            Grain& g = grains[(size_t) slot];

            // Posicion de nacimiento: cabezal + dispersion (Spray) alrededor de el
            double p01 = headNow() + (double) (rand01() * 2.0f - 1.0f) * (double) cur.spray * 0.5;
            if (cur.mode == kOneShot)
                p01 = juce::jlimit (0.0, 1.0, p01);
            else
                p01 -= std::floor (p01);
            g.pos = juce::jlimit (0.0, (double) (nSamples - 1) - 1.0e-4, p01 * (double) nSamples);

            // Tono: tono base * dispersion de tono (opcionalmente cuantizada)
            const float st = pitchOffsetSemitones();
            double ratio = baseRatio * (st == 0.0f ? 1.0 : std::exp2 ((double) st / 12.0));
            ratio = juce::jlimit (1.0 / 64.0, 32.0, ratio);

            double inc = ratio * srcRate / sr;
            inc = juce::jmin (inc, (double) nSamples * 0.5);

            g.reversed = (rand01() < cur.reverse);
            if (g.reversed)
                inc = -inc;
            g.inc = inc;

            // Panorama aleatorio (Stereo Spread), ganancias de la tabla
            const float pan = (rand01() * 2.0f - 1.0f) * juce::jlimit (0.0f, 1.0f, cur.spread);
            const int pi = juce::jlimit (0, kPanSteps - 1, (int) ((pan * 0.5f + 0.5f) * (float) (kPanSteps - 1) + 0.5f));
            g.pan = pan;
            g.gl = tables->panL[pi];
            g.gr = tables->panR[pi];

            g.shape = cur.shape;
            g.phase = 0.0f;
            g.phaseInc = (float) (1.0 / sizeSamples);
            g.stopping = false;
            g.fade = 1.0f;
            g.active = true;
            ++activeCount;
        }

        const Tables* tables = nullptr;
        std::shared_ptr<const SamplerData> data;
        const float* ch0 = nullptr;
        const float* ch1 = nullptr;
        int nSamples = 0;
        double srcRate = 44100.0;
        double sr = 44100.0;

        std::array<Grain, kMaxGrains> grains {};
        int activeCount = 0;
        int nextSlot = 0;

        GranularParamValues cur;
        float effPos = 0.3f;
        double scanAccum = 0.0;
        double headCache = 0.3;
        bool   finished = false;       // One Shot: el cabezal ya llego al extremo
        double headInc = 0.0;
        double gridCounter = 0.0;
        double pendingDelay = 0.0;
        bool   pendingActive = false;
        double spawnInterval = 2205.0;
        double gainLin = 1.0;
        float  lastGainDb = 0.0f;
        double sizeSamples = 5292.0;
        double baseRatio = 1.0;
        float  fadeStep = (float) (1.0 / (0.005 * 44100.0));

        juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothNorm;
        uint32_t rng = 1u;
    };
}
