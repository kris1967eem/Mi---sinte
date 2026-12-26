#include "WTLoader.h"
#include <algorithm>
#include <cmath>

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

    generateSpectralTable(*wt);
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

    splitIntoFrames(*wt, mono.data(), len);
    normalize(*wt);
    generateSpectralTable(*wt);
    generateMipsForPlane(*wt, false);
    generateMipsForPlane(*wt, true);

    return wt;
}

void WavetableLoader::splitIntoFrames(WavetableData& wt, const float* mono, int numSamples)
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
    float peak = 0.0f;

    for (int f = 0; f < WavetableData::kFrames; ++f)
    {
        float* dst = wt.frameWrite(f, 0);

        // quita la componente continua de cada frame
        float mean = 0.0f;
        for (int i = 0; i < N; ++i)
            mean += dst[i];
        mean /= static_cast<float>(N);

        for (int i = 0; i < N; ++i)
        {
            dst[i] -= mean;
            peak = juce::jmax(peak, std::abs(dst[i]));
        }
    }

    // Una sola ganancia para toda la tabla: normalizar frame a frame igualaba
    // los niveles y borraba el golpe de ataque de la forma de onda original.
    if (peak <= 1.0e-6f)
        return;

    const float gain = 1.0f / peak;
    for (int f = 0; f < WavetableData::kFrames; ++f)
    {
        float* dst = wt.frameWrite(f, 0);
        for (int i = 0; i < N; ++i)
            dst[i] *= gain;
    }
}

void WavetableLoader::generateSpectralTable(WavetableData& wt)
{
    constexpr int N = WavetableData::kSamples;
    std::vector<float> fftBuffer(static_cast<size_t>(N * 2), 0.0f);

    for (int f = 0; f < WavetableData::kFrames; ++f)
    {
        const float* src = wt.frame(f, 0);
        std::fill(fftBuffer.begin(), fftBuffer.end(), 0.0f);
        std::copy(src, src + N, fftBuffer.begin());

        // FFT compleja completa (Re, Im intercalados)
        fft.performRealOnlyForwardTransform(fftBuffer.data(), false);

        // Reconstruir con fase senoidal coherente para morphing espectral limpio
        fftBuffer[0] = 0.0f;
        fftBuffer[1] = 0.0f;
        fftBuffer[static_cast<size_t>(N)] = 0.0f;
        fftBuffer[static_cast<size_t>(N + 1)] = 0.0f;

        for (int k = 1; k < N / 2; ++k)
        {
            const float re = fftBuffer[static_cast<size_t>(2 * k)];
            const float im = fftBuffer[static_cast<size_t>(2 * k + 1)];
            const float mag = std::sqrt(re * re + im * im);

            fftBuffer[static_cast<size_t>(2 * k)] = 0.0f;
            fftBuffer[static_cast<size_t>(2 * k + 1)] = -mag;

            const int conj = N - k;
            fftBuffer[static_cast<size_t>(2 * conj)] = 0.0f;
            fftBuffer[static_cast<size_t>(2 * conj + 1)] = mag;
        }

        fft.performRealOnlyInverseTransform(fftBuffer.data());

        // la version espectral conserva el nivel del frame original
        float sourcePeak = 0.0f;
        for (int i = 0; i < N; ++i)
            sourcePeak = juce::jmax(sourcePeak, std::abs(src[i]));

        float* dst = wt.spectralFrameWrite(f, 0);
        float peak = 0.0f;
        for (int i = 0; i < N; ++i)
        {
            dst[i] = fftBuffer[static_cast<size_t>(i)];
            peak = juce::jmax(peak, std::abs(dst[i]));
        }
        if (peak > 1.0e-6f)
        {
            const float g = sourcePeak / peak;
            for (int i = 0; i < N; ++i)
                dst[i] *= g;
        }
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
