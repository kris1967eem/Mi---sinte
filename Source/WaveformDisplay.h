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
                     std::function<const WtDisplayState& (int)> wtDispFn,
                     std::function<std::shared_ptr<const wavetable::WavetableData> (int)> wtGetterFn,
                     std::function<void (int, const juce::File&)> onFileDropFn)
        : apvts (state),
          getWtDisp (std::move (wtDispFn)),
          getWavetable (std::move (wtGetterFn)),
          onFileDrop (std::move (onFileDropFn))
    {
        setActiveUnit (0, diffrakt::OscVA);
        startTimerHz (30);
    }

    void setActiveUnit (int layer, int osc)
    {
        activeLayer = juce::jlimit (0, diffrakt::kNumLayers - 1, layer);
        activeOsc   = juce::jlimit (0, diffrakt::kNumOscKinds - 1, osc);
        const auto p = diffrakt::unitPrefix (activeLayer, activeOsc);

        onRaw         = apvts.getRawParameterValue (p + "on");
        waveParam     = apvts.getParameter (p + "wave");
        waveRaw       = apvts.getRawParameterValue (p + "wave");
        pwRaw         = apvts.getRawParameterValue (p + "pw");
        syncRaw       = apvts.getRawParameterValue (p + "oscsync");
        freqRaw       = apvts.getRawParameterValue (p + "syncfreq");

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
            onFileDrop (activeLayer, juce::File (files[0]));
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat().reduced (1.0f);

        g.setColour (juce::Colour (0xff0f1119));
        g.fillRoundedRectangle (bounds, 6.0f);
        g.setColour (dragHover ? juce::Colour (0xff3fd0d4) : juce::Colour (0xff2e3447));
        g.drawRoundedRectangle (bounds, 6.0f, dragHover ? 2.2f : 1.2f);

        const auto wt = getWavetable ? getWavetable (activeLayer) : nullptr;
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
                g.setColour (juce::Colour (0xff3fd0d4));
                g.setFont (juce::Font (juce::FontOptions (13.0f, juce::Font::bold)));
                g.drawText ("DROP WAVETABLE", bounds.toNearestInt(), juce::Justification::centred);
            }
            return;
        }

        const auto area = bounds.reduced (4.0f, 14.0f);
        const float cy = area.getCentreY();
        const float amp = area.getHeight() * 0.48f;

        g.setColour (juce::Colours::white.withAlpha (0.07f));
        g.drawHorizontalLine ((int) cy, area.getX(), area.getRight());

        if (activeOsc != diffrakt::OscVA && activeOsc != diffrakt::OscWT)
        {
            g.setColour (diffrakt::oscAccent (activeOsc).withAlpha (0.65f));
            g.setFont (juce::Font (juce::FontOptions (12.0f, juce::Font::bold)));
            g.drawText ("FASE 2: MOTOR EN DESARROLLO", bounds.toNearestInt(), juce::Justification::centred);
            return;
        }

        juce::Path p;
        const int steps = juce::jmax (8, (int) area.getWidth());

        if (isWt)
        {
            const auto& disp = getWtDisp (activeLayer);
            const bool hasVoice = disp.activeVoices.load (std::memory_order_relaxed) > 0;
            const float pos01 = hasVoice ? std::clamp (disp.pos.load (std::memory_order_relaxed), 0.0f, 1.0f)
                                         : ((wtPosRaw != nullptr) ? std::clamp (wtPosRaw->load(), 0.0f, 1.0f) : 0.0f);
            const float wAmt  = hasVoice ? std::clamp (disp.warp.load (std::memory_order_relaxed), 0.0f, 1.0f)
                                         : ((wtWarpAmtRaw != nullptr) ? wtWarpAmtRaw->load() : 0.0f);
            const float interp = (wtInterpRaw != nullptr) ? std::clamp (wtInterpRaw->load(), 0.0f, 1.0f) : 1.0f;
            const bool spectral = (wtMorphRaw != nullptr) && (wtMorphRaw->load() > 0.5f);
            const int wMode = (wtWarpModeRaw != nullptr) ? static_cast<int> (std::lround (wtWarpModeRaw->load())) : 0;

            drawWavetable3D (g, area, *wt, pos01, interp, spectral, wMode, wAmt, oscEnabled);
        }
        else if (waveRaw != nullptr && pwRaw != nullptr && syncRaw != nullptr && freqRaw != nullptr)
        {
            const int type = (int) waveRaw->load();
            const float pw = pwRaw->load();
            const bool sync = syncRaw->load() > 0.5f;
            const float ratio = std::exp2 (freqRaw->load() / 12.0f);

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

                if (i == 0) p.startNewSubPath (x, y);
                else        p.lineTo (x, y);
            }

            p.lineTo (area.getRight(), cy - shape (type, 0.0f, pw) * amp);
        }

        if (! isWt)
        {
            const juce::PathStrokeType glow (4.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
            const juce::PathStrokeType line (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
            const float dim = oscEnabled ? 1.0f : 0.25f;
            g.setColour (juce::Colours::white.withAlpha (0.18f * dim));
            g.strokePath (p, glow);
            g.setColour (juce::Colours::white.withAlpha (0.95f * dim));
            g.strokePath (p, line);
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
            g.setColour (juce::Colour (0xff3fd0d4));
            g.setFont (juce::Font (juce::FontOptions (13.0f, juce::Font::bold)));
            g.drawText ("DROP WAVETABLE", bounds.toNearestInt(), juce::Justification::centred);
        }
    }

    void mouseDown (const juce::MouseEvent&) override
    {
        if (activeOsc == diffrakt::OscVA)
            showMenu();
        else if (activeOsc == diffrakt::OscWT && getWavetable && getWavetable (activeLayer) == nullptr)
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

        chooser->launchAsync (juce::FileBrowserComponent::openMode
                                  | juce::FileBrowserComponent::canSelectFiles,
                              [safe, layer] (const juce::FileChooser& fc)
        {
            if (safe == nullptr)
                return;

            const auto file = fc.getResult();
            if (file.existsAsFile() && safe->onFileDrop)
                safe->onFileDrop (layer, file);
        });
    }

    // Serum-inspired wavetable stack. This is a display-only projection:
    // it reads the existing 256 frames and never touches the audio engine.
    static void drawWavetable3D (juce::Graphics& g,
                                 juce::Rectangle<float> area,
                                 const wavetable::WavetableData& wt,
                                 float position,
                                 float interpolation,
                                 bool spectral,
                                 int warpMode,
                                 float warpAmount,
                                 bool enabled)
    {
        constexpr int kRows = 88;       // Dense enough to read as a continuous wavetable surface.
        constexpr int kColumns = 112;   // Horizontal detail per frame.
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

        const bool isModal = (warpMode == wavetable::WTOscillator::WarpInharmonic
                              || warpMode == wavetable::WTOscillator::WarpFreqShift
                              || warpMode == wavetable::WTOscillator::WarpVocal
                              || warpMode == wavetable::WTOscillator::WarpHarmonicKey
                              || warpMode == wavetable::WTOscillator::WarpComb3x)
                             && warpAmount > 0.001f;

        // Panoramic centered perspective stack with DIFFRAKT cyan palette.
        const float depthY = area.getHeight() * 0.46f;
        const float waveHeight = area.getHeight() * 0.275f;
        const float frontBase = area.getY() + area.getHeight() * 0.70f;
        const float fullWidth = juce::jmax (1.0f, area.getWidth() - 4.0f);

        // Subtle horizontal guides share the same centered perspective as the waves.
        g.setColour (juce::Colour (0xff718091).withAlpha (0.12f));
        for (int line = 0; line < 5; ++line)
        {
            const float t = (float) line / 4.0f;
            const float scale = 1.0f - t * 0.27f;
            const float guideWidth = fullWidth * scale;
            const float guideX = area.getCentreX() - guideWidth * 0.5f;
            const float guideY = frontBase - t * depthY;
            juce::Path guide;
            guide.startNewSubPath (guideX, guideY);
            guide.lineTo (guideX + guideWidth, guideY);
            g.strokePath (guide, juce::PathStrokeType (0.55f));
        }

        std::array<float, kColumns + 1> modalOut {};
        std::array<float, 128> modalInput {};

        // Draw farthest frames first so nearer frames naturally sit in front.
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

            auto sampleFrameAt = [&] (float phase) -> float
            {
                const float ph = phase - std::floor (phase);
                if (selected)
                    return sampleSelectedAt (ph);
                const float sampleIndex = ph * (float) N;
                const int i0 = ((int) sampleIndex) & (N - 1);
                const int i1 = (i0 + 1) & (N - 1);
                const float fraction = sampleIndex - std::floor (sampleIndex);
                return data[i0] + (data[i1] - data[i0]) * fraction;
            };

            if (isModal)
            {
                if (selected)
                {
                    for (int i = 0; i < 128; ++i)
                        modalInput[static_cast<size_t>(i)] = sampleSelectedAt ((float) i / 128.0f);
                    wavetable::WTOscillator::renderModalPreview (
                        modalInput.data(), 128, warpMode, warpAmount, modalOut.data(), kColumns + 1);
                }
                else
                {
                    wavetable::WTOscillator::renderModalPreview (
                        data, N, warpMode, warpAmount, modalOut.data(), kColumns + 1);
                }
            }

            float pmPrev0 = 0.0f;
            float pmPrev1 = 0.0f;
            if (! isModal && warpMode == wavetable::WTOscillator::WarpPhasePM && warpAmount > 0.001f)
            {
                for (int column = 0; column < kColumns; ++column)
                {
                    const float phase0 = (float) column / (float) kColumns;
                    const float phase = wavetable::WTOscillator::warpPhase (
                        phase0, warpMode, warpAmount, 0.5f * (pmPrev0 + pmPrev1));
                    const float s = sampleFrameAt (phase);
                    pmPrev1 = pmPrev0;
                    pmPrev0 = s;
                }
            }

            juce::Path wave;
            float spiritAcc = 0.0f;
            for (int column = 0; column <= kColumns; ++column)
            {
                float sample = 0.0f;
                if (isModal)
                {
                    sample = modalOut[static_cast<size_t>(column)];
                }
                else if (warpMode == wavetable::WTOscillator::WarpStackOctavePlus && warpAmount > 0.001f)
                {
                    const float phase0 = (float) column / (float) kColumns;
                    const float base = sampleFrameAt (phase0);
                    const float oct = sampleFrameAt (phase0 * 2.0f + 0.25f * warpAmount);
                    const float theta = warpAmount * (0.36f * juce::MathConstants<float>::pi);
                    const float c = std::cos (theta);
                    const float sn = std::sin (theta);
                    const float norm = 1.0f / std::sqrt (c * c + sn * sn + 0.35f * c * sn);
                    sample = (base * c + oct * sn) * norm;
                }
                else if (warpMode == wavetable::WTOscillator::WarpStackHarmonicPlus && warpAmount > 0.001f)
                {
                    const float phase0 = (float) column / (float) kColumns;
                    const float base = sampleFrameAt (phase0);
                    const float u = warpAmount * 6.0f;
                    const int h0 = std::min (2 + static_cast<int> (u), 8);
                    const int h1 = std::min (h0 + 1, 8);
                    const float t = u - std::floor (u);
                    const float smoothT = t * t * (3.0f - 2.0f * t);

                    float sh = sampleFrameAt (phase0 * static_cast<float> (h0));
                    if (h1 != h0 && smoothT > 0.001f)
                    {
                        const float sh1 = sampleFrameAt (phase0 * static_cast<float> (h1));
                        sh += (sh1 - sh) * smoothT;
                    }
                    const float mixIn = std::clamp (warpAmount * 8.0f, 0.0f, 1.0f);
                    sample = base * (1.0f - 0.30f * mixIn) + sh * (0.62f * mixIn);
                }
                else if (warpMode == wavetable::WTOscillator::WarpSpirit && warpAmount > 0.001f)
                {
                    const float phase0 = (float) column / (float) kColumns;
                    uint32_t h = static_cast<uint32_t> (row * 73856093 ^ column * 19349663 ^ 0x9E3779B9u);
                    h = (h ^ (h >> 16)) * 0x85EBCA6Bu;
                    h = (h ^ (h >> 13)) * 0xC2B2AE35u;
                    h ^= (h >> 16);
                    const float rnd = (static_cast<float> (h & 0xFFFFu) * (1.0f / 32768.0f)) - 1.0f;
                    spiritAcc = spiritAcc * 0.65f + rnd * 0.35f;
                    const float jitter = (0.045f * warpAmount * warpAmount) * spiritAcc;
                    sample = sampleFrameAt (phase0 + jitter);
                }
                else
                {
                    const float phase0 = (float) column / (float) kColumns;
                    const float phase = wavetable::WTOscillator::warpPhase (
                        phase0, warpMode, warpAmount, 0.5f * (pmPrev0 + pmPrev1));

                    sample = sampleFrameAt (phase);
                    sample = wavetable::WTOscillator::applySampleWarp (sample, warpMode, warpAmount);
                    pmPrev1 = pmPrev0;
                    pmPrev0 = sample;
                }

                sample = std::clamp (sample, -1.15f, 1.15f);
                const float x = rowX + (float) column / (float) kColumns * rowWidth;
                const float y = baseline - sample * rowWaveHeight;
                if (column == 0) wave.startNewSubPath (x, y);
                else             wave.lineTo (x, y);
            }

            if (selected)
            {
                const juce::Colour selectedCyan (0xff8cefff);
                g.setColour (selectedCyan.withAlpha (0.24f * dim));
                g.strokePath (wave, juce::PathStrokeType (3.0f, juce::PathStrokeType::curved,
                                                          juce::PathStrokeType::rounded));
                g.setColour (selectedCyan.withAlpha (0.98f * dim));
                g.strokePath (wave, juce::PathStrokeType (1.35f, juce::PathStrokeType::curved,
                                                          juce::PathStrokeType::rounded));
            }
            else
            {
                const bool alreadyPlayed = depth < snappedPos;
                const float distance = std::abs (depth - snappedPos);
                const float distanceFade = 1.0f - std::clamp (distance * 0.90f, 0.0f, 0.70f);

                const float alpha = alreadyPlayed
                                  ? (0.045f + 0.025f * distanceFade) * dim
                                  : (0.018f + 0.020f * distanceFade) * dim;

                const juce::Colour frameColour = alreadyPlayed
                                               ? juce::Colour (0xff17677d)
                                               : juce::Colour (0xff104454);
                g.setColour (frameColour.withAlpha (alpha));
                g.strokePath (wave, juce::PathStrokeType (alreadyPlayed ? 0.72f : 0.58f,
                                                          juce::PathStrokeType::curved,
                                                          juce::PathStrokeType::rounded));
            }
        }

        // WT POS readout and position marker.
        const int frameNumber = juce::jlimit (1, wavetable::WavetableData::kFrames,
                                              (int) std::round (framePosition) + 1);
        g.setColour (juce::Colour (0xffaebbc4).withAlpha (0.86f * dim));
        g.setFont (juce::Font (juce::FontOptions (8.5f, juce::Font::bold)));
        g.drawText (juce::String (frameNumber).paddedLeft ('0', 3),
                    juce::Rectangle<int> ((int) area.getX() + 2, (int) area.getBottom() - 11, 28, 10),
                    juce::Justification::centredLeft, false);

        const float markerX = area.getX() + 4.0f + snappedPos * fullWidth;
        g.setColour (juce::Colour (0xff8cefff).withAlpha (0.86f * dim));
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

        const auto& disp = getWtDisp (activeLayer);
        const bool hasVoice = disp.activeVoices.load (std::memory_order_relaxed) > 0;
        const float wp = hasVoice ? disp.pos.load (std::memory_order_relaxed)
                                  : ((wtPosRaw != nullptr) ? wtPosRaw->load() : 0.0f);
        const float wa = hasVoice ? disp.warp.load (std::memory_order_relaxed)
                                  : ((wtWarpAmtRaw != nullptr) ? wtWarpAmtRaw->load() : 0.0f);
        const float wi = (wtInterpRaw != nullptr)   ? wtInterpRaw->load() : 1.0f;
        const int mm   = (wtMorphRaw != nullptr)    ? (int) wtMorphRaw->load() : 0;
        const int wm   = (wtWarpModeRaw != nullptr) ? static_cast<int> (std::lround (wtWarpModeRaw->load())) : 0;
        const auto* wtPtr = (getWavetable)          ? getWavetable (activeLayer).get() : nullptr;

        if (t != lastType || pw != lastPw || sy != lastSync || fq != lastFreq
            || activeOsc != lastOsc || activeLayer != lastLayer || on != lastOn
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
    std::function<const WtDisplayState& (int)> getWtDisp;
    std::function<std::shared_ptr<const wavetable::WavetableData> (int)> getWavetable;
    std::function<void (int, const juce::File&)> onFileDrop;

    int activeLayer = 0;
    int activeOsc = 0;

    std::atomic<float>* onRaw = nullptr;
    juce::RangedAudioParameter* waveParam = nullptr;
    std::atomic<float>* waveRaw = nullptr;
    std::atomic<float>* pwRaw = nullptr;
    std::atomic<float>* syncRaw = nullptr;
    std::atomic<float>* freqRaw = nullptr;

    std::atomic<float>* wtPosRaw = nullptr;
    std::atomic<float>* wtInterpRaw = nullptr;
    std::atomic<float>* wtMorphRaw = nullptr;
    std::atomic<float>* wtWarpModeRaw = nullptr;
    std::atomic<float>* wtWarpAmtRaw = nullptr;

    int lastType = -1, lastOsc = -1, lastLayer = -1;
    float lastPw = -1.0f, lastFreq = -1.0f;
    bool lastSync = false, lastOn = true;
    float lastWtPos = -1.0f, lastWtInterp = -1.0f, lastWtWarpAmt = -1.0f;
    int lastWtMorph = -1, lastWtWarpMode = -1;
    const wavetable::WavetableData* lastWtPtr = nullptr;
    bool dragHover = false;
    std::unique_ptr<juce::FileChooser> chooser;
};
