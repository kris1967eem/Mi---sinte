
#pragma once

#include <memory>
#include "WTData.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_dsp/juce_dsp.h>

namespace wavetable
{

class WavetableLoader
{
public:
    WavetableLoader();
    ~WavetableLoader() = default;

    std::shared_ptr<WavetableData> loadFromFile(const juce::File& file);
    std::shared_ptr<WavetableData> generateDefault();

private:
    void splitIntoFrames(WavetableData& wt, const float* mono, int numSamples, std::vector<float>& originalFrames);
    void fillMissingFrames(WavetableData& wt, int numSourceFrames);
    void normalize(WavetableData& wt);
    void generateSpectralTable(WavetableData& wt, const std::vector<float>& originalFrames);
    void generateMipsForPlane(WavetableData& wt, bool spectral);

    juce::AudioFormatManager formatManager;
    juce::dsp::FFT fft;
};

} // namespace wavetable
