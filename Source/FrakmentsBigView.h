#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include "DiffraktParams.h"
#include "FrakmentsCore.h"
#include "FrakmentsDisplay.h"
#include <functional>
#include <memory>

class FrakmentsBigView final : public juce::Component,
                               public juce::FileDragAndDropTarget
{
public:
    FrakmentsBigView (juce::AudioProcessorValueTreeState& state,
                      std::function<int()> layerFn,
                      std::function<int()> slotFn,
                      std::function<frakments::FrakmentsStore* (int, int)> storeFn,
                      std::function<void()> loadFileFn,
                      std::function<void()> closeFn)
        : apvts (state),
          getLayer (std::move (layerFn)),
          getSlot (std::move (slotFn)),
          getStore (std::move (storeFn)),
          onLoadFile (std::move (loadFileFn)),
          onClose (std::move (closeFn)),
          display (state)
    {
        setWantsKeyboardFocus (true);
        display.onSelectionChanged = [this]
        {
            syncNodeKnobsFromStore();
            if (onNodeEditedFromBig)
                onNodeEditedFromBig();
        };
        if (auto* s = activeStore())
            s->onPreviewSnapshot = [this] (std::shared_ptr<const frakments::Snapshot> snap) { if (onPreviewSnapshot) onPreviewSnapshot (std::move (snap)); };
        addAndMakeVisible (display);

        const juce::Colour accent = diffrakt::oscAccent (diffrakt::OscFRK);
        const juce::Colour warm   (0xfff59e0b);
        const juce::Colour danger (0xfff43f5e);
        const juce::Colour dark   (0xff081814);

        auto setupBtn = [&] (FlatPillButton& b, const juce::String& text, juce::Colour col, std::function<void()> fn)
        {
            b.setButtonText (text);
            b.setOnColour (col, dark);
            b.onClick = std::move (fn);
            addAndMakeVisible (b);
        };
        setupBtn (loadBtn,       "LOAD",       accent, [this] { if (onLoadFile) onLoadFile(); });
        setupBtn (saveGrainBtn,  "SAVE GRAIN", warm,   [this] { saveSelectedGrainPreset(); });
        setupBtn (grainsDirBtn,  "GRAINS DIR", warm,   [this] { frakments::FrakmentsStore::getGrainsDirectory().revealToUser(); });
        setupBtn (sliceMinusBtn, "SL -",       accent, [this] { changeSliceCount (-2); });
        setupBtn (slicePlusBtn,  "SL +",       accent, [this] { changeSliceCount (+2); });
        setupBtn (autoPitchBtn,  "AUTO PITCH", accent, [this]
        {
            if (auto* s = activeStore())
            {
                s->setAutoPitch (! s->isAutoPitch());
                autoPitchBtn.setToggleState (s->isAutoPitch(), juce::dontSendNotification);
            }
        });
        setupBtn (autoBtn,       "AUTO",       accent, [this] { if (auto* s = activeStore()) { s->autoPopulateTwelve(); syncNodeKnobsFromStore(); } });
        setupBtn (randomBtn,     "RANDOM",     accent, [this] { if (auto* s = activeStore()) { s->randomizeTimeline (static_cast<uint32_t> (juce::Time::getMillisecondCounter())); syncNodeKnobsFromStore(); } });
        setupBtn (delBtn,        "DEL",        accent, [this] { if (auto* s = activeStore()) { s->removeNode (s->getSelectedNodeIndex()); syncNodeKnobsFromStore(); } });
        setupBtn (resetBtn,      "RESET",      danger, [this] { if (auto* s = activeStore()) { s->clearAll(); syncNodeKnobsFromStore(); if (onNodeEditedFromBig) onNodeEditedFromBig(); } });
        setupBtn (closeBtn,      "CLOSE",      accent, [this] { if (onClose) onClose(); });

        auto setupNodeKnob = [&] (NodeKnob& k, const juce::String& name, double minV, double maxV, double defV,
                                  bool bipolar, bool isPitch, juce::Colour col, bool isRatio = false)
        {
            k.label.setText (name, juce::dontSendNotification);
            k.label.setJustificationType (juce::Justification::centred);
            k.label.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.78f));
            k.label.setFont (juce::Font (juce::FontOptions (10.5f, juce::Font::bold)));
            addAndMakeVisible (k.label);

            k.slider.setSliderStyle (juce::Slider::RotaryVerticalDrag);
            k.slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 60, 16);
            k.slider.setRange (minV, maxV, isPitch ? 1.0 : 0.005);
            if (isRatio) k.slider.setSkewFactorFromMidPoint (2.0);
            k.slider.setValue (defV, juce::dontSendNotification);
            k.slider.setDoubleClickReturnValue (true, defV);
            k.slider.setColour (juce::Slider::rotarySliderFillColourId, col);
            k.slider.setColour (juce::Slider::rotarySliderOutlineColourId, juce::Colour (0xff23293a));
            k.slider.setColour (juce::Slider::thumbColourId, col.brighter (0.5f));
            k.slider.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
            k.slider.setColour (juce::Slider::textBoxTextColourId, juce::Colours::white.withAlpha (0.88f));
            if (bipolar) k.slider.getProperties().set ("bipolarArc", true);
            k.slider.onValueChange = [this] { pushNodeKnobsToStore(); };
            addAndMakeVisible (k.slider);
        };
        setupNodeKnob (kSize,     "SIZE",      40.0, 1100.0, 550.0, false, false, juce::Colour (0xff2ee6a6));
        kSize.slider.setRange (40.0, 1100.0, 5.0);
        kSize.slider.textFromValueFunction = [] (double v) { return juce::String (juce::roundToInt (v)) + " ms"; };

        setupNodeKnob (kStraight, "STRAIGHTEN", 0.0,  1.0, 0.0,  false, false, juce::Colour (0xff36d8e6));
        setupNodeKnob (kDetail,   "DETAIL",     0.0,  1.0, 1.0,  false, false, juce::Colour (0xff8be04e));
        setupNodeKnob (kNoise,    "NOISE",      0.0,  1.0, 0.0,  false, false, juce::Colour (0xffe85ca8));
        setupNodeKnob (kOrganic,  "ORGANIC",    0.0,  1.0, 0.25, false, false, juce::Colour (0xffb48cff));
        setupNodeKnob (kSpread,   "SPREAD",     0.0,  1.0, 0.45, false, false, juce::Colour (0xff56b4ff));
        setupNodeKnob (kFmAmt,    "FM AMT",     0.0,  1.0, 0.0,  false, false, juce::Colour (0xfff5842a));
        setupNodeKnob (kFmRatio,  "FM RATIO",   0.25, 12.0, 1.0, false, false, juce::Colour (0xfff2ba49), true);
        setupNodeKnob (kLevel,    "LEVEL",      0.0,  1.5, 1.0,  false, false, accent);
        setupNodeKnob (kPitch,    "PITCH",     -24.0, 24.0, 0.0, true,  true,  juce::Colour (0xfff2ba49));
        setupNodeKnob (kPan,      "PAN",       -1.0,  1.0, 0.0,  true,  false, juce::Colour (0xff56b4ff));
        setupNodeKnob (kGain,     "GAIN",       0.1,  6.0, 1.0,  false, false, juce::Colour (0xfff59e0b));
        kGain.slider.setRange (0.1, 6.0, 0.01);
        kGain.slider.textFromValueFunction = [] (double v) { return juce::String (v, 2) + "x"; };
        kGain.slider.onValueChange = [this]
        {
            if (updatingFromStore) return;
            if (auto* s = activeStore())
            {
                s->setMasterGain (static_cast<float> (kGain.slider.getValue()));
                display.repaint();
                if (onNodeEditedFromBig) onNodeEditedFromBig();
            }
        };

        kPitch.slider.textFromValueFunction = [] (double v)
        {
            const int st = juce::roundToInt (v);
            return (st > 0 ? "+" : "") + juce::String (st) + " st";
        };
        kPan.slider.textFromValueFunction = [] (double v)
        {
            if (std::abs (v) < 0.015) return juce::String ("C");
            return (v < 0.0 ? "L" : "R") + juce::String (juce::roundToInt (std::abs (v) * 100.0));
        };
        kLevel.slider.textFromValueFunction = [&s = kLevel.slider] (double v)
        {
            return juce::String (juce::roundToInt (s.valueToProportionOfLength (v) * 100.0)) + "%";
        };
        kFmRatio.slider.textFromValueFunction = [] (double v) { return juce::String (v, 2) + "x"; };
        kFmRatio.slider.valueFromTextFunction = [] (const juce::String& t) { return static_cast<double> (juce::jlimit (0.25f, 12.0f, t.getFloatValue())); };
        auto setupPctText = [] (NodeKnob& k)
        {
            k.slider.textFromValueFunction = [&s = k.slider] (double v)
            {
                return juce::String (juce::roundToInt (s.valueToProportionOfLength (v) * 100.0)) + "%";
            };
        };
        setupPctText (kStraight);
        setupPctText (kDetail);
        setupPctText (kNoise);
        setupPctText (kOrganic);
        setupPctText (kSpread);
        setupPctText (kFmAmt);

        kPos.label.setText ("POS", juce::dontSendNotification);
        kPos.label.setJustificationType (juce::Justification::centred);
        kPos.label.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.85f));
        kPos.label.setFont (juce::Font (juce::FontOptions (10.5f, juce::Font::bold)));
        addAndMakeVisible (kPos.label);

        kPos.slider.setSliderStyle (juce::Slider::RotaryVerticalDrag);
        kPos.slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 60, 16);
        kPos.slider.setColour (juce::Slider::rotarySliderFillColourId, accent);
        kPos.slider.setColour (juce::Slider::rotarySliderOutlineColourId, juce::Colour (0xff23293a));
        kPos.slider.setColour (juce::Slider::thumbColourId, accent.brighter (0.5f));
        kPos.slider.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        kPos.slider.setColour (juce::Slider::textBoxTextColourId, juce::Colours::white.withAlpha (0.88f));
        setupPctText (kPos);
        addAndMakeVisible (kPos.slider);

        grainInfoLabel.setJustificationType (juce::Justification::centredLeft);
        grainInfoLabel.setColour (juce::Label::textColourId, accent);
        grainInfoLabel.setFont (juce::Font (juce::FontOptions (12.0f, juce::Font::bold)));
        addAndMakeVisible (grainInfoLabel);
    }

    std::function<void()> onNodeEditedFromBig;
    std::function<void (std::shared_ptr<const frakments::Snapshot>)> onPreviewSnapshot;

    void setAudioDropCallback (std::function<void (const juce::File&)> fn)
    {
        dropAudioFn = std::move (fn);
        display.onAudioFile = dropAudioFn;
    }
    bool isInterestedInFileDrag (const juce::StringArray& files) override
    {
        for (const auto& f : files)
            if (FrakmentsDisplay::isSupportedAudioFile (f) || FrakmentsDisplay::isSupportedGrainFile (f))
                return true;
        return false;
    }

    void filesDropped (const juce::StringArray& files, int x, int) override
    {
        for (const auto& f : files)
        {
            const juce::File file (f);
            if (FrakmentsDisplay::isSupportedGrainFile (f))
            {
                if (auto* s = activeStore())
                {
                    const float localX = static_cast<float> (x - display.getX()) - 19.0f;
                    const float lineW  = std::max (8.0f, static_cast<float> (display.getWidth()) - 38.0f);
                    const float normX  = juce::jlimit (0.0f, 1.0f, localX / lineW);
                    if (s->loadGrainFile (file, normX))
                    {
                        const auto p = diffrakt::unitPrefix (getLayer(), getSlot());
                        if (auto* param = apvts.getParameter (p + "on"))
                        {
                            if (param->getValue() < 0.5f)
                            {
                                param->beginChangeGesture();
                                param->setValueNotifyingHost (1.0f);
                                param->endChangeGesture();
                            }
                        }
                        syncNodeKnobsFromStore();
                        if (onNodeEditedFromBig)
                            onNodeEditedFromBig();
                    }
                }
                break;
            }
            if (FrakmentsDisplay::isSupportedAudioFile (f))
            {
                if (dropAudioFn)
                    dropAudioFn (file);
                break;
            }
        }
    }
    void refresh()
    {
        const int layer = getLayer();
        const int slot  = getSlot();
        const auto p = diffrakt::unitPrefix (layer, slot);
        if (auto* s = activeStore())
            s->onPreviewSnapshot = [this] (std::shared_ptr<const frakments::Snapshot> snap) { if (onPreviewSnapshot) onPreviewSnapshot (std::move (snap)); };
        display.setStore (activeStore(), p, true);

        if (boundPrefix != p)
        {
            boundPrefix = p;
            posA = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, p + "frk_pos", kPos.slider);
        }

        syncNodeKnobsFromStore();
        repaint();
    }

    void syncNodeKnobsFromStore()
    {
        auto* s = activeStore();
        if (s == nullptr) return;
        autoPitchBtn.setToggleState (s->isAutoPitch(), juce::dontSendNotification);
        kGain.slider.setValue (s->getMasterGain(), juce::dontSendNotification);
        if (const auto* n = s->getSelectedNode())
        {
            updatingFromStore = true;
            kSize.slider.setValue     (n->sizeMs,     juce::dontSendNotification);
            kStraight.slider.setValue (n->straighten, juce::dontSendNotification);
            kDetail.slider.setValue   (n->detail,     juce::dontSendNotification);
            kNoise.slider.setValue    (n->noise,      juce::dontSendNotification);
            kOrganic.slider.setValue  (n->organic,    juce::dontSendNotification);
            kSpread.slider.setValue   (n->spread,     juce::dontSendNotification);
            kFmAmt.slider.setValue    (n->fmAmt,      juce::dontSendNotification);
            kFmRatio.slider.setValue  (n->fmRatio,    juce::dontSendNotification);
            kLevel.slider.setValue    (n->level,      juce::dontSendNotification);
            kPitch.slider.setValue    (n->pitchSemis, juce::dontSendNotification);
            kPan.slider.setValue      (n->pan,        juce::dontSendNotification);
            updatingFromStore = false;

            const int inPct  = juce::roundToInt ((n->timelinePos - n->regionStart01) * 100.0f);
            const int outPct = juce::roundToInt ((n->regionEnd01 - n->timelinePos) * 100.0f);
            grainInfoLabel.setText ("SELECTED NODE #" + juce::String (s->getSelectedNodeIndex() + 1)
                                    + "  (" + n->name + " / " + juce::String (s->getSliceCount()) + " slices)  @  "
                                    + juce::String (juce::roundToInt (n->timelinePos * 100.0f))
                                    + "%  |  IN " + juce::String (inPct) + "%  /  OUT " + juce::String (outPct) + "%",
                                    juce::dontSendNotification);
            grainInfoLabel.setColour (juce::Label::textColourId, n->colour);
        }
        else
        {
            grainInfoLabel.setText ("EMPTY  -  LOAD AUDIO SAMPLE OR .FRKGRAIN", juce::dontSendNotification);
            grainInfoLabel.setColour (juce::Label::textColourId, diffrakt::oscAccent (diffrakt::OscFRK));
        }
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xf4070a11));
        g.setColour (diffrakt::oscAccent (diffrakt::OscFRK));
        g.setFont (juce::Font (juce::FontOptions (14.5f, juce::Font::bold)));
        g.drawText ("FRAKMENTS SLICER - LAYER " + juce::String (getLayer() == 0 ? "A" : "B") + " - S" + juce::String (getSlot() + 1),
                    16, 10, 260, 22, juce::Justification::left);

        g.setColour (juce::Colours::white.withAlpha (0.45f));
        g.setFont (juce::Font (juce::FontOptions (10.5f)));
        g.drawText ("Hold slice = preview  |  Click region bar = ADSR envelope  |  Drag handles = In/Out  |  Right-click node = delete  |  Esc = close",
                    16, getHeight() - 22, getWidth() - 32, 16, juce::Justification::left);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (14, 10);
        auto top = r.removeFromTop (24);
        top.removeFromLeft (210);

        closeBtn.setBounds      (top.removeFromRight (48));  top.removeFromRight (3);
        resetBtn.setBounds      (top.removeFromRight (48));  top.removeFromRight (3);
        delBtn.setBounds        (top.removeFromRight (38));  top.removeFromRight (3);
        randomBtn.setBounds     (top.removeFromRight (58));  top.removeFromRight (3);
        autoBtn.setBounds       (top.removeFromRight (42));  top.removeFromRight (3);
        autoPitchBtn.setBounds  (top.removeFromRight (74));  top.removeFromRight (3);
        slicePlusBtn.setBounds  (top.removeFromRight (40));  top.removeFromRight (2);
        sliceMinusBtn.setBounds (top.removeFromRight (40));  top.removeFromRight (3);
        grainsDirBtn.setBounds  (top.removeFromRight (70));  top.removeFromRight (3);
        saveGrainBtn.setBounds  (top.removeFromRight (72));  top.removeFromRight (3);
        loadBtn.setBounds       (top.removeFromRight (46));
        r.removeFromBottom (18);
        auto knobsRow = r.removeFromBottom (104);
        auto infoRow  = r.removeFromBottom (22);
        grainInfoLabel.setBounds (infoRow);

        r.removeFromTop (6);
        r.removeFromBottom (6);
        display.setBounds (r);

        NodeKnob* allKnobs[13] = { &kPos, &kSize, &kStraight, &kDetail, &kNoise, &kOrganic, &kSpread,
                                   &kFmAmt, &kFmRatio, &kLevel, &kPitch, &kPan, &kGain };
        const int colW = knobsRow.getWidth() / 13;
        for (int i = 0; i < 13; ++i)
        {
            auto cell = knobsRow.removeFromLeft (colW);
            allKnobs[i]->label.setBounds  (cell.removeFromTop (18));
            allKnobs[i]->slider.setBounds (cell);
        }
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        if (key == juce::KeyPress::escapeKey)
        {
            if (onClose) onClose();
            return true;
        }
        return false;
    }

private:
    struct NodeKnob
    {
        juce::Slider slider;
        juce::Label label;
    };

    frakments::FrakmentsStore* activeStore() const
    {
        return getStore ? getStore (getLayer(), getSlot()) : nullptr;
    }
    void saveSelectedGrainPreset()
    {
        auto* s = activeStore();
        if (s == nullptr) return;
        const int nodeIdx = s->getSelectedNodeIndex();
        const auto* node = s->getSelectedNode();
        if (nodeIdx < 0 || node == nullptr) return;

        const juce::String baseName = node->name.isNotEmpty()
                                    ? juce::File::createLegalFileName (node->name)
                                    : ("Grain_" + juce::String (nodeIdx + 1));
        const auto defaultFile = frakments::FrakmentsStore::getGrainsDirectory()
                                     .getNonexistentChildFile (baseName, ".frkgrain", false);

        saveChooser = std::make_unique<juce::FileChooser> (
            "Save FRAKMENTS Grain (.frkgrain)",
            defaultFile,
            "*.frkgrain");

        juce::Component::SafePointer<FrakmentsBigView> safe (this);
        saveChooser->launchAsync (juce::FileBrowserComponent::saveMode
                                      | juce::FileBrowserComponent::canSelectFiles
                                      | juce::FileBrowserComponent::warnAboutOverwriting,
                                  [safe, nodeIdx] (const juce::FileChooser& fc)
        {
            if (safe == nullptr) return;
            auto target = fc.getResult();
            if (target == juce::File()) return;
            if (! target.hasFileExtension (".frkgrain"))
                target = target.withFileExtension (".frkgrain");
            if (auto* st = safe->activeStore())
                st->saveNodeToGrainFile (nodeIdx, target);
        });
    }

    void changeSliceCount (int delta)
    {
        if (auto* s = activeStore())
        {
            const int next = juce::jlimit (2, frakments::kMaxSlices, s->getSliceCount() + delta);
            s->reslice (next);
            syncNodeKnobsFromStore();
            if (onNodeEditedFromBig)
                onNodeEditedFromBig();
        }
    }
    void pushNodeKnobsToStore()
    {
        if (updatingFromStore)
            return;
        if (auto* s = activeStore())
        {
            s->updateSelectedNodeFull (static_cast<float> (kLevel.slider.getValue()),
                                       static_cast<float> (kPitch.slider.getValue()),
                                       static_cast<float> (kStraight.slider.getValue()),
                                       static_cast<float> (kDetail.slider.getValue()),
                                       static_cast<float> (kNoise.slider.getValue()),
                                       static_cast<float> (kOrganic.slider.getValue()),
                                       static_cast<float> (kSpread.slider.getValue()),
                                       static_cast<float> (kFmAmt.slider.getValue()),
                                       static_cast<float> (kFmRatio.slider.getValue()),
                                       static_cast<float> (kPan.slider.getValue()),
                                       static_cast<float> (kSize.slider.getValue()));
            if (onNodeEditedFromBig)
                onNodeEditedFromBig();
        }
    }

    juce::AudioProcessorValueTreeState& apvts;
    std::function<int()> getLayer;
    std::function<int()> getSlot;
    std::function<frakments::FrakmentsStore* (int, int)> getStore;
    std::function<void()> onLoadFile;
    std::function<void()> onClose;
    std::function<void (const juce::File&)> dropAudioFn;

    FrakmentsDisplay display;
    FlatPillButton loadBtn, saveGrainBtn, grainsDirBtn, sliceMinusBtn, slicePlusBtn;
    FlatPillButton autoPitchBtn, autoBtn, randomBtn, delBtn, resetBtn, closeBtn;
    NodeKnob kLevel, kPitch, kPan, kGain;
    NodeKnob kPos, kSize, kStraight, kDetail, kNoise, kOrganic, kSpread, kFmAmt, kFmRatio;
    juce::Label grainInfoLabel;

    std::unique_ptr<juce::FileChooser> saveChooser;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> posA;
    juce::String boundPrefix;
    bool updatingFromStore = false;
};

