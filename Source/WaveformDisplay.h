#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <functional>
#include <memory>
#include "DiffraktParams.h"
#include "Wavetable/WTData.h"
#include "Wavetable/WTOscillator.h"

class WaveformDisplay : public juce::Component,
                        public juce::FileDragAndDropTarget,
                        private juce::Timer
{
public:
    WaveformDisplay (juce::AudioProcessorValueTreeState& state,
                     std::function<const WtDisplayState& (int, int)> wtDispFn,
                     std::function<std::shared_ptr<const wavetable::WavetableData> (int, int)> wtGetterFn,
                     std::function<void (int, int, const juce::File&)> onFileDropFn)
        : apvts (state),
          getWtDisp (std::move (wtDispFn)),
          getWavetable (std::move (wtGetterFn)),
          onFileDrop (std::move (onFileDropFn))
    {
        setActiveUnit (0, 0, diffrakt::OscVA);
        startTimerHz (30);
    }

    void setActiveUnit (int layer, int slot, int osc)
    {
        activeLayer = juce::jlimit (0, diffrakt::kNumLayers - 1, layer);
        activeSlot  = juce::jlimit<int> (0, diffrakt::kNumSlots - 1, slot);
        activeOsc   = juce::jlimit<int> (diffrakt::OscEmpty, diffrakt::kNumOscKinds - 1, osc);
        const auto p = diffrakt::unitPrefix (activeLayer, activeSlot);

        onRaw         = apvts.getRawParameterValue (p + "on");
        waveParam     = apvts.getParameter (p + "wave");
        waveRaw       = apvts.getRawParameterValue (p + "wave");
        pwRaw         = apvts.getRawParameterValue (p + "pw");
        syncRaw       = apvts.getRawParameterValue (p + "oscsync");
        freqRaw       = apvts.getRawParameterValue (p + "syncfreq");
        tiltRaw       = apvts.getRawParameterValue (p + "uharm");

        wtPosRaw      = apvts.getRawParameterValue (p + "wtPos");
        wtInterpRaw   = apvts.getRawParameterValue (p + "wtInterp");
        wtMorphRaw    = apvts.getRawParameterValue (p + "wtMorphMode");
        wtWarpModeRaw = apvts.getRawParameterValue (p + "wtWarpMode");
        wtWarpAmtRaw  = apvts.getRawParameterValue (p + "wtWarpAmt");
        lastOsc = -1;
        setMouseCursor ((activeOsc == diffrakt::OscVA || activeOsc == diffrakt::OscWT)
                            ? juce::MouseCursor::PointingHandCursor
                            : juce::MouseCursor::NormalCursor);
        repaint();
    }

    bool isInterestedInFileDrag (const juce::StringArray& files) override
    {
        if (files.isEmpty())
            return false;

        const juce::File f (files[0]);
        const auto ext = f.getFileExtension().toLowerCase();
        return ext == ".wav" || ext == ".aif" || ext == ".aiff" || ext == ".flac";
    }

    void fileDragEnter (const juce::StringArray&, int, int) override { dragHover = true; repaint(); }
    void fileDragExit (const juce::StringArray&) override             { dragHover = false; repaint(); }

    void filesDropped (const juce::StringArray& files, int, int) override
    {
        dragHover = false;
        if (! files.isEmpty() && onFileDrop)
            onFileDrop (activeLayer, activeSlot, juce::File (files[0]));
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat().reduced (1.0f);
        const auto accent = diffrakt::oscAccent (activeOsc);

        diffrakt::drawRecessedScreen (g, bounds, 6.0f, dragHover ? accent : juce::Colour (0xff090a0d), dragHover ? 2.2f : 1.15f);

        const auto gridArea = bounds.reduced (10.0f, 12.0f);
        if (gridArea.getWidth() > 16.0f && gridArea.getHeight() > 16.0f)
        {
            g.setColour (juce::Colours::white.withAlpha (0.045f));
            for (int i = 1; i < 6; ++i)
            {
                const float gx = gridArea.getX() + gridArea.getWidth() * ((float) i / 6.0f);
                g.drawVerticalLine (juce::roundToInt (gx), gridArea.getY(), gridArea.getBottom());
            }
            for (int i = 1; i < 4; ++i)
            {
                const float gy = gridArea.getY() + gridArea.getHeight() * ((float) i / 4.0f);
                g.drawHorizontalLine (juce::roundToInt (gy), gridArea.getX(), gridArea.getRight());
            }
        }
        const auto wt = getWavetable ? getWavetable (activeLayer, activeSlot) : nullptr;
        const bool isWt = (activeOsc == diffrakt::OscWT) && (wt != nullptr);
        const bool oscEnabled = (onRaw != nullptr) && (onRaw->load (std::memory_order_relaxed) > 0.5f);

        if (activeOsc == diffrakt::OscWT && wt == nullptr)
        {
            g.setColour (juce::Colours::white.withAlpha (0.40f));
            g.setFont (juce::Font (juce::FontOptions (11.0f)));
            g.drawText ("Drop a .WAV / .AIFF here or click to load",
                        bounds.toNearestInt(), juce::Justification::centred);

            if (! oscEnabled)
            {
                g.setColour (juce::Colours::white.withAlpha (0.45f));
                g.setFont (juce::Font (juce::FontOptions (10.5f, juce::Font::bold)));
                g.drawText ("OFF", bounds.reduced (8.0f, 5.0f).toNearestInt(), juce::Justification::topRight);
            }

            if (dragHover)
            {
                g.setColour (juce::Colour (0xff0f1119).withAlpha (0.82f));
                g.fillRoundedRectangle (bounds.reduced (2.0f), 5.0f);
                g.setColour (accent);
                g.setFont (juce::Font (juce::FontOptions (13.0f, juce::Font::bold)));
                g.drawText ("DROP WAVETABLE", bounds.toNearestInt(), juce::Justification::centred);
            }
            return;
        }

        const auto area = bounds.reduced (10.0f, 14.0f);
        const float cy = area.getCentreY();
        const float amp = area.getHeight() * 0.46f;

        g.setColour (juce::Colours::white.withAlpha (0.09f));
        g.drawHorizontalLine (juce::roundToInt (cy), area.getX(), area.getRight());

        if (activeOsc != diffrakt::OscVA && activeOsc != diffrakt::OscWT)
        {
            g.setColour (accent.withAlpha (0.65f));
            g.setFont (juce::Font (juce::FontOptions (12.0f, juce::Font::bold)));
            g.drawText ("ACTIVE ENGINE", bounds.toNearestInt(), juce::Justification::centred);
            return;
        }

        juce::Path p;
        const int steps = juce::jmax (16, (int) area.getWidth());

        if (isWt)
        {
            const auto& disp = getWtDisp (activeLayer, activeSlot);
            const bool hasVoice = disp.activeVoices.load (std::memory_order_relaxed) > 0;
            const float pos01 = hasVoice ? std::clamp (disp.pos.load (std::memory_order_relaxed), 0.0f, 1.0f)
                                         : ((wtPosRaw != nullptr) ? std::clamp (wtPosRaw->load(), 0.0f, 1.0f) : 0.0f);
            const float wAmt  = hasVoice ? std::clamp (disp.warp.load (std::memory_order_relaxed), 0.0f, 1.0f)
                                         : ((wtWarpAmtRaw != nullptr) ? wtWarpAmtRaw->load() : 0.0f);
            const float interp = (wtInterpRaw != nullptr) ? std::clamp (wtInterpRaw->load(), 0.0f, 1.0f) : 1.0f;
            const bool spectral = (wtMorphRaw != nullptr) && (wtMorphRaw->load() > 0.5f);
            const int wMode = (wtWarpModeRaw != nullptr) ? juce::roundToInt (wtWarpModeRaw->load()) : 0;

            drawWavetable3D (g, area, *wt, pos01, interp, spectral, wMode, wAmt, oscEnabled, accent);
        }
        else if (waveRaw != nullptr && pwRaw != nullptr && syncRaw != nullptr && freqRaw != nullptr)
        {
            const int type = (int) waveRaw->load();
            const float pw = pwRaw->load();
            const bool sync = syncRaw->load() > 0.5f;
            const float ratio = std::exp2 (freqRaw->load() / 12.0f);
            float minY = cy, maxY = cy;

            for (int i = 0; i <= steps; ++i)
            {
                const float m = juce::jmin ((float) i / (float) steps, 0.99999f);
                float ph = m;
                if (sync)
                {
                    ph = m * ratio;
                    ph -= std::floor (ph);
                }

                const float x = area.getX() + area.getWidth() * ((float) i / (float) steps);
                const float y = cy - shape (type, ph, pw) * amp;
                minY = std::min (minY, y);
                maxY = std::max (maxY, y);

                if (i == 0) p.startNewSubPath (x, y);
                else        p.lineTo (x, y);
            }

            const float endY = cy - shape (type, 0.0f, pw) * amp;
            p.lineTo (area.getRight(), endY);

            const float dim = oscEnabled ? 1.0f : 0.28f;
            juce::Path fill (p);
            fill.lineTo (area.getRight(), cy);
            fill.lineTo (area.getX(), cy);
            fill.closeSubPath();

            juce::ColourGradient gradUp (accent.withAlpha (0.34f * dim), 0.0f, minY,
                                         accent.withAlpha (0.00f), 0.0f, cy, false);
            g.setGradientFill (gradUp);
            g.fillPath (fill);

            juce::ColourGradient gradDown (accent.withAlpha (0.34f * dim), 0.0f, maxY,
                                           accent.withAlpha (0.00f), 0.0f, cy, false);
            g.setGradientFill (gradDown);
            g.fillPath (fill);

            g.setColour (accent.withAlpha (0.16f * dim));
            g.strokePath (p, juce::PathStrokeType (6.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.setColour (accent.withAlpha (0.32f * dim));
            g.strokePath (p, juce::PathStrokeType (3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.setColour (accent.brighter (0.35f).withAlpha (0.98f * dim));
            g.strokePath (p, juce::PathStrokeType (1.65f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }

        if (! oscEnabled)
        {
            g.setColour (juce::Colours::white.withAlpha (0.45f));
            g.setFont (juce::Font (juce::FontOptions (10.5f, juce::Font::bold)));
            g.drawText ("OFF", bounds.reduced (8.0f, 5.0f).toNearestInt(), juce::Justification::topRight);
        }

        if (dragHover)
        {
            g.setColour (juce::Colour (0xff0f1119).withAlpha (0.82f));
            g.fillRoundedRectangle (bounds.reduced (2.0f), 5.0f);
            g.setColour (accent);
            g.setFont (juce::Font (juce::FontOptions (13.0f, juce::Font::bold)));
            g.drawText ("DROP WAVETABLE", bounds.toNearestInt(), juce::Justification::centred);
        }
    }
    void mouseDown (const juce::MouseEvent&) override
    {
        if (activeOsc == diffrakt::OscVA)
            showMenu();
        else if (activeOsc == diffrakt::OscWT && getWavetable && getWavetable (activeLayer, activeSlot) == nullptr)
            chooseWavetableFile();
    }

    void mouseDoubleClick (const juce::MouseEvent&) override
    {
        if (activeOsc == diffrakt::OscWT)
            chooseWavetableFile();
    }

private:
    void chooseWavetableFile()
    {
        chooser = std::make_unique<juce::FileChooser> (
            "Choose a wavetable audio file",
            juce::File(), "*.wav;*.aif;*.aiff;*.flac");

        juce::Component::SafePointer<WaveformDisplay> safe (this);
        const int layer = activeLayer;
        const int slot = activeSlot;

        chooser->launchAsync (juce::FileBrowserComponent::openMode
                                  | juce::FileBrowserComponent::canSelectFiles,
                              [safe, layer, slot] (const juce::FileChooser& fc)
        {
            if (safe == nullptr)
                return;

            const auto file = fc.getResult();
            if (file.existsAsFile() && safe->onFileDrop)
                safe->onFileDrop (layer, slot, file);
        });
    }

    static void drawWavetable3D (juce::Graphics& g,
                                 juce::Rectangle<float> area,
                                 const wavetable::WavetableData& wt,
                                 float position,
                                 float interpolation,
                                 bool spectral,
                                 int warpMode,
                                 float warpAmount,
                                 bool enabled,
                                 juce::Colour accent)
    {
        constexpr int kRows = 88;
        constexpr int kColumns = 112;
        constexpr int N = wavetable::WavetableData::kSamples;
        const float dim = enabled ? 1.0f : 0.30f;
        const float pos = std::clamp (position, 0.0f, 1.0f);

        const int srcFrames = (wt.sourceNumFrames > 0)
            ? std::clamp (wt.sourceNumFrames, 1, wavetable::WavetableData::kFrames)
            : wavetable::WavetableData::kFrames;
        const int minSteps = std::min (srcFrames, 16);
        int effSteps = srcFrames;
        if (interpolation < 0.35f)
        {
            const float open01 = interpolation / 0.35f;
            effSteps = std::max (1, static_cast<int> (std::lround (
                static_cast<float> (minSteps) + static_cast<float> (srcFrames - minSteps) * open01)));
        }

        const float kpos = (effSteps > 1) ? (pos * static_cast<float> (effSteps - 1)) : 0.0f;
        int k0 = 0, k1 = 0;
        float blend = 0.0f;
        float cubic = 0.0f;

        if (effSteps > 1)
        {
            if (interpolation <= 0.001f)
            {
                k0 = std::clamp (static_cast<int> (std::round (kpos)), 0, effSteps - 1);
                k1 = k0;
            }
            else if (interpolation < 0.35f)
            {
                k0 = std::clamp (static_cast<int> (kpos), 0, effSteps - 1);
                k1 = std::min (k0 + 1, effSteps - 1);
                const float rawFraction = kpos - static_cast<float> (k0);
                const float width = std::max (0.03f, interpolation / 0.35f);
                blend = std::clamp ((rawFraction - 0.5f) / width + 0.5f, 0.0f, 1.0f);
            }
            else
            {
                k0 = std::clamp (static_cast<int> (kpos), 0, effSteps - 1);
                k1 = std::min (k0 + 1, effSteps - 1);
                blend = kpos - static_cast<float> (k0);
                cubic = std::clamp ((interpolation - 0.35f) / 0.65f, 0.0f, 1.0f);
            }
        }

        auto keyToFrame = [effSteps] (int k)
        {
            if (effSteps <= 1)
                return 0;
            const int kk = std::clamp (k, 0, effSteps - 1);
            return std::clamp (static_cast<int> (std::lround (
                static_cast<double> (kk) * (wavetable::WavetableData::kFrames - 1) / static_cast<double> (effSteps - 1))),
                0, wavetable::WavetableData::kFrames - 1);
        };
        const int fm1 = keyToFrame (k0 - 1);
        const int f0  = keyToFrame (k0);
        const int f1  = keyToFrame (k1);
        const int f2  = keyToFrame (k1 + 1);

        const float* selectedM1 = spectral ? wt.spectralFrame (fm1, 0) : wt.frame (fm1, 0);
        const float* selected0  = spectral ? wt.spectralFrame (f0, 0)  : wt.frame (f0, 0);
        const float* selected1  = spectral ? wt.spectralFrame (f1, 0)  : wt.frame (f1, 0);
        const float* selected2  = spectral ? wt.spectralFrame (f2, 0)  : wt.frame (f2, 0);

        const float snappedPos = (interpolation <= 0.001f && effSteps > 1)
            ? (static_cast<float> (k0) / static_cast<float> (effSteps - 1))
            : pos;
        const float framePosition = snappedPos * static_cast<float> (wavetable::WavetableData::kFrames - 1);

        const bool usePreviewEngine = (warpMode == wavetable::WTOscillator::WarpInharmonic
                                       || warpMode == wavetable::WTOscillator::WarpFreqShift
                                       || warpMode == wavetable::WTOscillator::WarpVocal
                                       || warpMode == wavetable::WTOscillator::WarpHarmonicKey
                                       || warpMode == wavetable::WTOscillator::WarpStackOctavePlus
                                       || warpMode == wavetable::WTOscillator::WarpStackHarmonicPlus
                                       || warpMode == wavetable::WTOscillator::WarpComb3x
                                       || warpMode == wavetable::WTOscillator::WarpNoise)
                                      && warpAmount > 0.001f;

        const float depthY = area.getHeight() * 0.46f;
        const float waveHeight = area.getHeight() * 0.275f;
        const float frontBase = area.getY() + area.getHeight() * 0.70f;
        const float fullWidth = juce::jmax (1.0f, area.getWidth() - 4.0f);

        constexpr int kPreviewInputSize = 256;
        std::array<float, kColumns + 1> previewOut {};
        std::array<float, kPreviewInputSize> previewInput {};

        const int selectedRow = juce::jlimit (0, kRows - 1,
                                              (int) std::round (snappedPos * (float) (kRows - 1)));
        for (int row = kRows - 1; row >= 0; --row)
        {
            const float depth = (float) row / (float) (kRows - 1);
            const int frame = juce::jlimit (0, wavetable::WavetableData::kFrames - 1,
                                            (int) std::round (depth * (wavetable::WavetableData::kFrames - 1)));
            const bool selected = (row == selectedRow);

            const float perspectiveScale = 1.0f - depth * 0.27f;
            const float rowWidth = fullWidth * perspectiveScale;
            const float rowX = area.getCentreX() - rowWidth * 0.5f;
            const float baseline = frontBase - depth * depthY;
            const float rowWaveHeight = waveHeight * (1.0f - depth * 0.38f);
            const float* data = spectral ? wt.spectralFrame (frame, 0) : wt.frame (frame, 0);
            auto sampleSelectedAt = [&] (float phase) -> float
            {
                const float sampleIndex = phase * (float) N;
                const int i0 = ((int) sampleIndex) & (N - 1);
                const int i1 = (i0 + 1) & (N - 1);
                const float fraction = sampleIndex - std::floor (sampleIndex);
                const float a = selected0[i0] + (selected0[i1] - selected0[i0]) * fraction;
                const float b = selected1[i0] + (selected1[i1] - selected1[i0]) * fraction;
                const float sLin = a + (b - a) * blend;
                if (cubic > 0.001f && blend > 0.0005f)
                {
                    const float sm1 = selectedM1[i0] + (selectedM1[i1] - selectedM1[i0]) * fraction;
                    const float s2  = selected2[i0]  + (selected2[i1]  - selected2[i0])  * fraction;
                    const float c0 = a;
                    const float c1 = 0.5f * (b - sm1);
                    const float c2 = sm1 - 2.5f * a + 2.0f * b - 0.5f * s2;
                    const float c3 = 0.5f * (s2 - sm1) + 1.5f * (a - b);
                    const float sCub = ((c3 * blend + c2) * blend + c1) * blend + c0;
                    return sLin + (sCub - sLin) * cubic;
                }
                return sLin;
            };

            if (usePreviewEngine)
            {
                if (selected)
                {
                    for (int i = 0; i < kPreviewInputSize; ++i)
                        previewInput[static_cast<size_t>(i)] = sampleSelectedAt ((float) i / (float) kPreviewInputSize);
                    wavetable::WTOscillator::renderPreviewWave (
                        previewInput.data(), kPreviewInputSize, warpMode, warpAmount, previewOut.data(), kColumns + 1);
                }
                else
                {
                    wavetable::WTOscillator::renderPreviewWave (
                        data, N, warpMode, warpAmount, previewOut.data(), kColumns + 1);
                }
            }

            float pmPrev0 = 0.0f, pmPrev1 = 0.0f;
            if (! usePreviewEngine && warpMode == wavetable::WTOscillator::WarpPhasePM && warpAmount > 0.001f)
            {
                for (int column = 0; column < kColumns; ++column)
                {
                    const float phase0 = (float) column / (float) kColumns;
                    const float phase = wavetable::WTOscillator::warpPhase (
                        phase0, warpMode, warpAmount, 0.5f * (pmPrev0 + pmPrev1));
                    float s = selected ? sampleSelectedAt (phase) : 0.0f;
                    if (! selected)
                    {
                        const float sampleIndex = phase * (float) N;
                        const int i0 = ((int) sampleIndex) & (N - 1);
                        const int i1 = (i0 + 1) & (N - 1);
                        s = data[i0] + (data[i1] - data[i0]) * (sampleIndex - std::floor (sampleIndex));
                    }
                    pmPrev1 = pmPrev0;
                    pmPrev0 = s;
                }
            }
            juce::Path wave;
            float minRowY = baseline;
            float maxRowY = baseline;
            for (int column = 0; column <= kColumns; ++column)
            {
                float sample = 0.0f;
                if (usePreviewEngine)
                {
                    sample = previewOut[static_cast<size_t>(column)];
                }
                else
                {
                    const float phase0 = (float) column / (float) kColumns;
                    const float phase = wavetable::WTOscillator::warpPhase (
                        phase0, warpMode, warpAmount, 0.5f * (pmPrev0 + pmPrev1));

                    if (selected)
                    {
                        sample = sampleSelectedAt (phase);
                    }
                    else
                    {
                        const float sampleIndex = phase * (float) N;
                        const int i0 = ((int) sampleIndex) & (N - 1);
                        const int i1 = (i0 + 1) & (N - 1);
                        sample = data[i0] + (data[i1] - data[i0]) * (sampleIndex - std::floor (sampleIndex));
                    }

                    sample = wavetable::WTOscillator::applySampleWarp (sample, warpMode, warpAmount);
                    pmPrev1 = pmPrev0;
                    pmPrev0 = sample;
                }

                sample = std::clamp (sample, -1.15f, 1.15f);
                const float x = rowX + (float) column / (float) kColumns * rowWidth;
                const float y = baseline - sample * rowWaveHeight;
                minRowY = std::min (minRowY, y);
                maxRowY = std::max (maxRowY, y);
                if (column == 0) wave.startNewSubPath (x, y);
                else             wave.lineTo (x, y);
            }

            juce::Path fill (wave);
            fill.lineTo (rowX + rowWidth, baseline);
            fill.lineTo (rowX, baseline);
            fill.closeSubPath();

            if (selected)
            {
                if (minRowY < baseline - 0.5f)
                {
                    juce::ColourGradient gradUp (accent.withAlpha (0.34f * dim), 0.0f, minRowY,
                                                 accent.withAlpha (0.00f), 0.0f, baseline, false);
                    g.setGradientFill (gradUp);
                    g.fillPath (fill);
                }
                if (maxRowY > baseline + 0.5f)
                {
                    juce::ColourGradient gradDown (accent.withAlpha (0.34f * dim), 0.0f, maxRowY,
                                                   accent.withAlpha (0.00f), 0.0f, baseline, false);
                    g.setGradientFill (gradDown);
                    g.fillPath (fill);
                }

                const juce::Colour selectedCol = accent.brighter (0.35f);
                g.setColour (accent.withAlpha (0.18f * dim));
                g.strokePath (wave, juce::PathStrokeType (5.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
                g.setColour (accent.withAlpha (0.34f * dim));
                g.strokePath (wave, juce::PathStrokeType (3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
                g.setColour (selectedCol.withAlpha (0.98f * dim));
                g.strokePath (wave, juce::PathStrokeType (1.55f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            }
            else
            {
                const bool alreadyPlayed = depth < snappedPos;
                const float distance = std::abs (depth - snappedPos);
                const float distanceFade = 1.0f - std::clamp (distance * 0.90f, 0.0f, 0.70f);
                const float fillTopAlpha = (alreadyPlayed ? 0.085f : 0.042f) * distanceFade * dim;
                if (minRowY < baseline - 0.5f)
                {
                    juce::ColourGradient rowUp (accent.withAlpha (fillTopAlpha), 0.0f, minRowY,
                                                accent.withAlpha (0.00f), 0.0f, baseline, false);
                    g.setGradientFill (rowUp);
                    g.fillPath (fill);
                }
                if (maxRowY > baseline + 0.5f)
                {
                    juce::ColourGradient rowDown (accent.withAlpha (fillTopAlpha), 0.0f, maxRowY,
                                                  accent.withAlpha (0.00f), 0.0f, baseline, false);
                    g.setGradientFill (rowDown);
                    g.fillPath (fill);
                }

                const float alpha = (alreadyPlayed ? (0.055f + 0.030f * distanceFade)
                                                   : (0.022f + 0.022f * distanceFade)) * dim;
                g.setColour (accent.darker (alreadyPlayed ? 0.35f : 0.65f).withAlpha (alpha));
                g.strokePath (wave, juce::PathStrokeType (alreadyPlayed ? 0.72f : 0.58f,
                                                          juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            }
        }

        const int frameNumber = juce::jlimit (1, wavetable::WavetableData::kFrames,
                                              (int) std::round (framePosition) + 1);
        g.setColour (juce::Colour (0xffaebbc4).withAlpha (0.86f * dim));
        g.setFont (juce::Font (juce::FontOptions (8.5f, juce::Font::bold)));
        g.drawText (juce::String (frameNumber).paddedLeft ('0', 3),
                    juce::Rectangle<int> ((int) area.getX() + 2, (int) area.getBottom() - 11, 28, 10),
                    juce::Justification::centredLeft, false);

        const float markerX = area.getX() + 4.0f + snappedPos * fullWidth;
        g.setColour (accent.brighter (0.35f).withAlpha (0.86f * dim));
        g.drawVerticalLine ((int) markerX, area.getBottom() - 5.0f, area.getBottom() - 1.0f);
    }

    static float shape (int type, float ph, float pw)
    {
        switch (type)
        {
            case 0:  return std::sin (ph * juce::MathConstants<float>::twoPi);
            case 1:  return ph < 0.25f ? 4.0f * ph : (ph < 0.75f ? 2.0f - 4.0f * ph : 4.0f * ph - 4.0f);
            case 2:  return 2.0f * ph - 1.0f;
            default: return ph < pw ? 1.0f : -1.0f;
        }
    }

    void showMenu()
    {
        if (waveRaw == nullptr)
            return;

        const int current = (int) waveRaw->load();
        juce::PopupMenu menu;
        menu.addItem (1, "SINE",     true, current == 0);
        menu.addItem (2, "TRIANGLE", true, current == 1);
        menu.addItem (3, "SAW",      true, current == 2);
        menu.addItem (4, "SQUARE",   true, current == 3);

        juce::Component::SafePointer<WaveformDisplay> safe (this);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this),
                            [safe] (int result)
        {
            if (safe == nullptr || result == 0)
                return;

            if (auto* param = safe->waveParam)
            {
                param->beginChangeGesture();
                param->setValueNotifyingHost (param->convertTo0to1 ((float) (result - 1)));
                param->endChangeGesture();
            }
        });
    }

    void timerCallback() override
    {
        const int t    = (waveRaw != nullptr) ? (int) waveRaw->load() : 0;
        const float pw = (pwRaw != nullptr)   ? pwRaw->load() : 0.5f;
        const bool sy  = (syncRaw != nullptr) && (syncRaw->load() > 0.5f);
        const float fq = (freqRaw != nullptr) ? freqRaw->load() : 0.0f;
        const bool on  = (onRaw != nullptr)   && (onRaw->load (std::memory_order_relaxed) > 0.5f);

        const auto& disp = getWtDisp (activeLayer, activeSlot);
        const bool hasVoice = disp.activeVoices.load (std::memory_order_relaxed) > 0;
        const float wp = hasVoice ? disp.pos.load (std::memory_order_relaxed)
                                  : ((wtPosRaw != nullptr) ? wtPosRaw->load() : 0.0f);
        const float wa = hasVoice ? disp.warp.load (std::memory_order_relaxed)
                                  : ((wtWarpAmtRaw != nullptr) ? wtWarpAmtRaw->load() : 0.0f);
        const float wi = (wtInterpRaw != nullptr)   ? wtInterpRaw->load() : 1.0f;
        const int mm   = (wtMorphRaw != nullptr)    ? (int) wtMorphRaw->load() : 0;
        const int wm   = (wtWarpModeRaw != nullptr) ? juce::roundToInt (wtWarpModeRaw->load()) : 0;
        const auto* wtPtr = (getWavetable)          ? getWavetable (activeLayer, activeSlot).get() : nullptr;

        if (t != lastType || pw != lastPw || sy != lastSync || fq != lastFreq
            || activeOsc != lastOsc || activeLayer != lastLayer || activeSlot != lastSlot || on != lastOn
            || std::abs (wp - lastWtPos) > 0.001f || wi != lastWtInterp
            || mm != lastWtMorph || wm != lastWtWarpMode || std::abs (wa - lastWtWarpAmt) > 0.001f
            || wtPtr != lastWtPtr)
        {
            lastType = t;
            lastPw = pw;
            lastSync = sy;
            lastFreq = fq;
            lastOsc = activeOsc;
            lastLayer = activeLayer;
            lastSlot = activeSlot;
            lastOn = on;
            lastWtPos = wp;
            lastWtInterp = wi;
            lastWtMorph = mm;
            lastWtWarpMode = wm;
            lastWtWarpAmt = wa;
            lastWtPtr = wtPtr;
            repaint();
        }
    }

    juce::AudioProcessorValueTreeState& apvts;
    std::function<const WtDisplayState& (int, int)> getWtDisp;
    std::function<std::shared_ptr<const wavetable::WavetableData> (int, int)> getWavetable;
    std::function<void (int, int, const juce::File&)> onFileDrop;

    int activeLayer = 0;
    int activeSlot = 0;
    int activeOsc = 0;

    std::atomic<float>* onRaw = nullptr;
    juce::RangedAudioParameter* waveParam = nullptr;
    std::atomic<float>* waveRaw = nullptr;
    std::atomic<float>* pwRaw = nullptr;
    std::atomic<float>* syncRaw = nullptr;
    std::atomic<float>* freqRaw = nullptr;
    std::atomic<float>* tiltRaw = nullptr;

    std::atomic<float>* wtPosRaw = nullptr;
    std::atomic<float>* wtInterpRaw = nullptr;
    std::atomic<float>* wtMorphRaw = nullptr;
    std::atomic<float>* wtWarpModeRaw = nullptr;
    std::atomic<float>* wtWarpAmtRaw = nullptr;

    int lastType = -1, lastOsc = -1, lastLayer = -1, lastSlot = -1;
    float lastPw = -1.0f, lastFreq = -1.0f;
    bool lastSync = false, lastOn = true;
    float lastWtPos = -1.0f, lastWtInterp = -1.0f, lastWtWarpAmt = -1.0f;
    int lastWtMorph = -1, lastWtWarpMode = -1;
    const wavetable::WavetableData* lastWtPtr = nullptr;
    bool dragHover = false;
    std::unique_ptr<juce::FileChooser> chooser;
};
