#include "WTLoader.h"
#include <algorithm>
#include <cmath>
#include <complex>

namespace wavetable
{

WavetableLoader::WavetableLoader()
    : fft(11)  // 2^11 = 2048
{
    formatManager.registerBasicFormats();
}

std::shared_ptr<WavetableData> WavetableLoader::generateDefault()
{
    auto wt = std::make_shared<WavetableData>();
    wt->name = "Default Init";
    wt->sourceNumFrames = WavetableData::kFrames;
    wt->sourceSampleRate = 44100.0;

    constexpr int N = WavetableData::kSamples;
    constexpr double twoPi = juce::MathConstants<double>::twoPi;

    // 4 formas clave en 256 frames: Seno -> Tri -> Sierra -> Cuadrada
    for (int f = 0; f < WavetableData::kFrames; ++f)
    {
        float* dst = wt->frameWrite(f, 0);
        const float t = static_cast<float>(f) / static_cast<float>(WavetableData::kFrames - 1);

        for (int i = 0; i < N; ++i)
        {
            const double ph = static_cast<double>(i) / static_cast<double>(N);
            double v = 0.0;

            if (t < 1.0f / 3.0f)
            {
                const double u = static_cast<double>(t * 3.0f);
                const double a = std::sin(twoPi * ph);
                const double b = ph < 0.25 ? 4.0 * ph : (ph < 0.75 ? 2.0 - 4.0 * ph : 4.0 * ph - 4.0);
                v = a * (1.0 - u) + b * u;
            }
            else if (t < 2.0f / 3.0f)
            {
                const double u = static_cast<double>((t - 1.0f / 3.0f) * 3.0f);
                const double a = ph < 0.25 ? 4.0 * ph : (ph < 0.75 ? 2.0 - 4.0 * ph : 4.0 * ph - 4.0);
                const double b = 2.0 * ph - 1.0;
                v = a * (1.0 - u) + b * u;
            }
            else
            {
                const double u = static_cast<double>((t - 2.0f / 3.0f) * 3.0f);
                const double a = 2.0 * ph - 1.0;
                const double b = ph < 0.5 ? 1.0 : -1.0;
                v = a * (1.0 - u) + b * u;
            }

            dst[i] = static_cast<float>(v);
        }
    }

    std::vector<float> originalFrames(static_cast<size_t>(WavetableData::kFrames * WavetableData::kSamples));
    for (int f = 0; f < WavetableData::kFrames; ++f)
        std::copy(wt->frame(f, 0), wt->frame(f, 0) + WavetableData::kSamples,
                  originalFrames.data() + static_cast<size_t>(f * WavetableData::kSamples));
    generateSpectralTable(*wt, originalFrames);
    generateMipsForPlane(*wt, false);
    generateMipsForPlane(*wt, true);
    return wt;
}

std::shared_ptr<WavetableData> WavetableLoader::loadFromFile(const juce::File& file)
{
    if (!file.existsAsFile())
        return nullptr;

    std::unique_ptr<juce::AudioFormatReader> reader(formatManager.createReaderFor(file));
    if (reader == nullptr || reader->lengthInSamples < 2 || reader->numChannels < 1)
        return nullptr;

    const int len = static_cast<int>(juce::jmin<juce::int64>(reader->lengthInSamples, 1 << 22));
    const int numCh = static_cast<int>(reader->numChannels);

    juce::AudioBuffer<float> buf(numCh, len);
    if (!reader->read(&buf, 0, len, 0, true, numCh > 1))
        return nullptr;

    std::vector<float> mono(static_cast<size_t>(len), 0.0f);
    for (int c = 0; c < numCh; ++c)
    {
        const float* src = buf.getReadPointer(c);
        for (int i = 0; i < len; ++i)
            mono[static_cast<size_t>(i)] += src[i] / static_cast<float>(numCh);
    }

    auto wt = std::make_shared<WavetableData>();
    wt->name = file.getFileNameWithoutExtension();
    wt->sourceSampleRate = reader->sampleRate;

    std::vector<float> originalFrames;
    splitIntoFrames(*wt, mono.data(), len, originalFrames);
    normalize(*wt);

    // Normalizar también los frames fuente, usando la misma regla que la tabla temporal.
    constexpr int N = WavetableData::kSamples;
    for (int f = 0; f < wt->sourceNumFrames; ++f)
    {
        float* frame = originalFrames.data() + static_cast<size_t>(f * N);
        float peak = 0.0f;
        for (int i = 0; i < N; ++i)
            peak = juce::jmax(peak, std::abs(frame[i]));
        if (peak > 1.0e-6f)
        {
            const float gain = 1.0f / peak;
            for (int i = 0; i < N; ++i)
                frame[i] *= gain;
        }
    }

    generateSpectralTable(*wt, originalFrames);
    generateMipsForPlane(*wt, false);
    generateMipsForPlane(*wt, true);

    return wt;
}

void WavetableLoader::splitIntoFrames(WavetableData& wt, const float* mono, int numSamples, std::vector<float>& originalFrames)
{
    constexpr int N = WavetableData::kSamples;

    if (numSamples < N)
    {
        // Ciclo corto: remuestrear a 1 frame de 2048 muestras
        wt.sourceNumFrames = 1;
        float* dst = wt.frameWrite(0, 0);
        for (int i = 0; i < N; ++i)
        {
            const float pos = (static_cast<float>(i) / static_cast<float>(N)) * static_cast<float>(numSamples);
            const int i0 = static_cast<int>(pos) % numSamples;
            const int i1 = (i0 + 1) % numSamples;
            const float frac = pos - std::floor(pos);
            dst[i] = mono[i0] + (mono[i1] - mono[i0]) * frac;
        }
        originalFrames.assign(dst, dst + N);
        fillMissingFrames(wt, 1);
        return;
    }

    const int numFramesAvail = juce::jlimit(1, WavetableData::kFrames, numSamples / N);
    wt.sourceNumFrames = numFramesAvail;

    for (int f = 0; f < numFramesAvail; ++f)
    {
        float* dst = wt.frameWrite(f, 0);
        const int srcOffset = f * N;
        for (int i = 0; i < N; ++i)
            dst[i] = mono[srcOffset + i];
    }

    originalFrames.resize(static_cast<size_t>(numFramesAvail * N));
    for (int f = 0; f < numFramesAvail; ++f)
        std::copy(wt.frame(f, 0), wt.frame(f, 0) + N,
                  originalFrames.data() + static_cast<size_t>(f * N));

    fillMissingFrames(wt, numFramesAvail);
}

void WavetableLoader::fillMissingFrames(WavetableData& wt, int numSourceFrames)
{
    if (numSourceFrames >= WavetableData::kFrames)
        return;

    constexpr int N = WavetableData::kSamples;

    if (numSourceFrames <= 1)
    {
        const float* src = wt.frame(0, 0);
        for (int f = 1; f < WavetableData::kFrames; ++f)
            std::copy(src, src + N, wt.frameWrite(f, 0));
        return;
    }

    // Copiar los frames originales antes de repartirlos uniformemente entre 0..255
    std::vector<float> orig(static_cast<size_t>(numSourceFrames * N));
    for (int f = 0; f < numSourceFrames; ++f)
    {
        const float* src = wt.frame(f, 0);
        std::copy(src, src + N, orig.data() + static_cast<size_t>(f * N));
    }

    for (int f = 0; f < WavetableData::kFrames; ++f)
    {
        const float t = static_cast<float>(f) / static_cast<float>(WavetableData::kFrames - 1);
        const float pos = t * static_cast<float>(numSourceFrames - 1);
        const int i0 = juce::jlimit(0, numSourceFrames - 1, static_cast<int>(std::floor(pos)));
        const int i1 = juce::jlimit(0, numSourceFrames - 1, i0 + 1);
        const float frac = pos - static_cast<float>(i0);

        const float* s0 = orig.data() + static_cast<size_t>(i0 * N);
        const float* s1 = orig.data() + static_cast<size_t>(i1 * N);
        float* dst = wt.frameWrite(f, 0);

        for (int i = 0; i < N; ++i)
            dst[i] = s0[i] + (s1[i] - s0[i]) * frac;
    }
}

void WavetableLoader::normalize(WavetableData& wt)
{
    constexpr int N = WavetableData::kSamples;

    for (int f = 0; f < WavetableData::kFrames; ++f)
    {
        float* dst = wt.frameWrite(f, 0);
        float peak = 0.0f;
        for (int i = 0; i < N; ++i)
            peak = juce::jmax(peak, std::abs(dst[i]));

        if (peak > 1.0e-6f)
        {
            const float gain = 1.0f / peak;
            for (int i = 0; i < N; ++i)
                dst[i] *= gain;
        }
    }
}

void WavetableLoader::generateSpectralTable(WavetableData& wt, const std::vector<float>& originalFrames)
{
    constexpr int N = WavetableData::kSamples;
    constexpr int halfN = N / 2;
    constexpr float twoPi = juce::MathConstants<float>::twoPi;
    const int numSourceFrames = juce::jlimit(1, WavetableData::kFrames, wt.sourceNumFrames);

    // Si hay 256 frames fuente, no existen huecos que sintetizar: conservarlos
    // exactamente evita que activar Spectral cambie innecesariamente el timbre.
    if (numSourceFrames >= WavetableData::kFrames)
    {
        for (int f = 0; f < WavetableData::kFrames; ++f)
            std::copy(wt.frame(f, 0), wt.frame(f, 0) + N, wt.spectralFrameWrite(f, 0));
        return;
    }

    using Complex = std::complex<float>;
    const size_t binsPerFrame = static_cast<size_t>(halfN + 1);
    std::vector<Complex> sourceSpectra(static_cast<size_t>(numSourceFrames) * binsPerFrame);
    std::vector<float> fftBuffer(static_cast<size_t>(N * 2), 0.0f);

    // Analizar únicamente los frames originales. No analizar los 256 frames
    // ya interpolados en el dominio temporal.
    for (int f = 0; f < numSourceFrames; ++f)
    {
        const float* src = originalFrames.data() + static_cast<size_t>(f * N);
        std::fill(fftBuffer.begin(), fftBuffer.end(), 0.0f);
        std::copy(src, src + N, fftBuffer.begin());
        fft.performRealOnlyForwardTransform(fftBuffer.data(), false);

        for (int k = 0; k <= halfN; ++k)
        {
            const float re = fftBuffer[static_cast<size_t>(2 * k)];
            const float im = (k == 0 || k == halfN) ? 0.0f
                : fftBuffer[static_cast<size_t>(2 * k + 1)];
            sourceSpectra[static_cast<size_t>(f) * binsPerFrame + static_cast<size_t>(k)] = Complex(re, im);
        }
    }

    for (int f = 0; f < WavetableData::kFrames; ++f)
    {
        const float sourcePosition = static_cast<float>(f)
            * static_cast<float>(numSourceFrames - 1)
            / static_cast<float>(WavetableData::kFrames - 1);
        const int i0 = juce::jlimit(0, numSourceFrames - 1, static_cast<int>(std::floor(sourcePosition)));
        const int i1 = juce::jmin(i0 + 1, numSourceFrames - 1);
        const float t = sourcePosition - static_cast<float>(i0);
        float* dst = wt.spectralFrameWrite(f, 0);

        // Los puntos fuente se copian sin ninguna transformación. Solo se
        // sintetizan espectralmente las posiciones intermedias.
        if (i0 == i1 || t <= 1.0e-6f)
        {
            const float* src = originalFrames.data() + static_cast<size_t>(i0 * N);
            std::copy(src, src + N, dst);
            continue;
        }

        std::fill(fftBuffer.begin(), fftBuffer.end(), 0.0f);
        for (int k = 0; k <= halfN; ++k)
        {
            const Complex a = sourceSpectra[static_cast<size_t>(i0) * binsPerFrame + static_cast<size_t>(k)];
            const Complex b = sourceSpectra[static_cast<size_t>(i1) * binsPerFrame + static_cast<size_t>(k)];
            Complex value;

            if (k == 0 || k == halfN)
            {
                // DC y Nyquist son bins reales.
                value = Complex(a.real() + (b.real() - a.real()) * t, 0.0f);
            }
            else
            {
                const float magA = std::abs(a);
                const float magB = std::abs(b);
                const float mag = magA + (magB - magA) * t;

                // Cerca del silencio la fase no está bien definida; la
                // interpolación cartesiana evita saltos y ruido espurio.
                if (magA < 1.0e-7f || magB < 1.0e-7f)
                {
                    value = a + (b - a) * t;
                }
                else
                {
                    const float phaseA = std::arg(a);
                    const float phaseB = std::arg(b);
                    const float phaseDelta = std::remainder(phaseB - phaseA, twoPi);
                    const float phase = phaseA + phaseDelta * t;
                    value = std::polar(mag, phase);
                }
            }

            fftBuffer[static_cast<size_t>(2 * k)] = value.real();
            if (k > 0 && k < halfN)
            {
                fftBuffer[static_cast<size_t>(2 * k + 1)] = value.imag();
                const int mirror = N - k;
                fftBuffer[static_cast<size_t>(2 * mirror)] = value.real();
                fftBuffer[static_cast<size_t>(2 * mirror + 1)] = -value.imag();
            }
        }

        fft.performRealOnlyInverseTransform(fftBuffer.data());
        std::copy(fftBuffer.begin(), fftBuffer.begin() + N, dst);
    }
}

void WavetableLoader::generateMipsForPlane(WavetableData& wt, bool spectral)
{
    constexpr int N = WavetableData::kSamples;
    std::vector<float> fftBuffer(static_cast<size_t>(N * 2), 0.0f);

    for (int f = 0; f < WavetableData::kFrames; ++f)
    {
        const float* src = spectral ? wt.spectralFrame(f, 0) : wt.frame(f, 0);

        for (int mip = 1; mip < WavetableData::kMips; ++mip)
        {
            std::fill(fftBuffer.begin(), fftBuffer.end(), 0.0f);
            std::copy(src, src + N, fftBuffer.begin());

            // IMPORTANTE: Transformada compleja completa (conserva fase + pares Re/Im)
            fft.performRealOnlyForwardTransform(fftBuffer.data(), false);

            // Anular los bins por encima de maxHarm (y sus conjugados negativos)
            const int maxHarm = juce::jlimit(1, N / 2 - 1, 1024 >> mip);
            for (int k = maxHarm + 1; k < N - maxHarm; ++k)
            {
                fftBuffer[static_cast<size_t>(2 * k)] = 0.0f;
                fftBuffer[static_cast<size_t>(2 * k + 1)] = 0.0f;
            }

            fft.performRealOnlyInverseTransform(fftBuffer.data());

            float* dst = spectral ? wt.spectralFrameWrite(f, mip) : wt.frameWrite(f, mip);
            for (int i = 0; i < N; ++i)
                dst[i] = fftBuffer[static_cast<size_t>(i)];
        }
    }
}

} // namespace wavetable
