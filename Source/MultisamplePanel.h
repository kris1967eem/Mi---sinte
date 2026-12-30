#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include "PluginProcessor.h"

// Editor de zonas: eje X = teclado, eje Y = velocity.
class MultisamplePanel final : public juce::Component,
                               public juce::FileDragAndDropTarget,
                               private juce::Timer
{
public:
    explicit MultisamplePanel (MiSinteProcessor& p)
        : proc (p), loopAttach (p.apvts, "smp_loop", loopBtn)
    {
        for (auto* b : std::initializer_list<juce::Button*> { &loopBtn, &loadBtn, &addBtn, &octBtn,
                                                              &stretchBtn, &deleteBtn, &undoBtn, &closeBtn })
            addAndMakeVisible (*b);

        loadBtn.onClick = [this]
        {
            chooser = std::make_unique<juce::FileChooser> ("Select a sample folder");
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                                  [this] (const juce::FileChooser& fc)
                                  {
                                      const auto dir = fc.getResult();
                                      if (dir.isDirectory())
                                      {
                                          selected = -1;
                                          proc.loadMultisampleFolder (dir);
                                      }
                                  });
        };
        addBtn.onClick = [this]
        {
            chooser = std::make_unique<juce::FileChooser> ("Add samples", juce::File(), "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                                      | juce::FileBrowserComponent::canSelectMultipleItems,
                                  [this] (const juce::FileChooser& fc)
                                  {
                                      const auto files = fc.getResults();
                                      if (files.isEmpty())
                                          return;
                                      int key = 60;
                                      const auto inst = proc.getMultisample();
                                      if (inst != nullptr && isValid (*inst, selected))
                                          key = juce::jmin (127, inst->zones[(size_t) selected].hiKey + 1);
                                      proc.addMultisampleFiles (files, key);
                                  });
        };
        octBtn.onClick = [this] { proc.setMultisampleMiddleC (proc.getMultisampleMiddleC() == 3 ? 4 : 3); };
        stretchBtn.onClick = [this]
        {
            proc.editMultisample ([] (msampler::Instrument& i) { msampler::stretchKeys (i.zones); }, true);
        };
        deleteBtn.onClick = [this] { deleteSelected(); };
        undoBtn.onClick = [this] { proc.undoMultisample(); };
        closeBtn.onClick = [this] { setVisible (false); };

        static const char* names[kFields] = { "ROOT", "KEY LO", "KEY HI", "VEL LO", "VEL HI", "GAIN dB", "TUNE ct" };
        static const double lo[kFields] = { 0, 0, 0, 1, 1, -48, -100 };
        static const double hi[kFields] = { 127, 127, 127, 127, 127, 12, 100 };
        for (int f = 0; f < kFields; ++f)
        {
            auto& s = sliders[(size_t) f];
            auto& l = labels[(size_t) f];
            s.setSliderStyle (juce::Slider::LinearBar);
            s.setRange (lo[f], hi[f], f == 5 ? 0.1 : 1.0);
            s.onDragStart = [this] { dragPushed = false; sliderDragging = true; };
            s.onDragEnd = [this] { sliderDragging = false; };
            s.onValueChange = [this, f] { sliderChanged (f); };
            l.setText (names[f], juce::dontSendNotification);
            l.setJustificationType (juce::Justification::centred);
            addAndMakeVisible (s);
            addAndMakeVisible (l);
        }
        setWantsKeyboardFocus (true);
        startTimerHz (10);
    }

    bool isInterestedInFileDrag (const juce::StringArray& paths) override
    {
        for (const auto& p : paths)
            if (juce::File (p).isDirectory() || juce::File (p).hasFileExtension ("wav;aif;aiff;flac;ogg;mp3"))
                return true;
        return false;
    }

    void filesDropped (const juce::StringArray& paths, int x, int) override
    {
        if (paths.size() == 1 && juce::File (paths[0]).isDirectory())
        {
            selected = -1;
            proc.loadMultisampleFolder (juce::File (paths[0]));
            return;
        }
        juce::Array<juce::File> files;
        for (const auto& p : paths)
            if (juce::File (p).existsAsFile())
                files.add (juce::File (p));
        if (! files.isEmpty())
            proc.addMultisampleFiles (files, keyAt ((float) x));
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        grabKeyboardFocus();
        mode = Drag::none;
        const auto inst = proc.getMultisample();
        if (inst == nullptr || ! mapArea().contains (e.position))
            return;

        // La zona seleccionada tiene prioridad; despues, la dibujada encima
        int hit = -1;
        if (isValid (*inst, selected) && zoneRect (inst->zones[(size_t) selected]).expanded (6.0f).contains (e.position))
            hit = selected;
        for (int i = (int) inst->zones.size() - 1; hit < 0 && i >= 0; --i)
            if (zoneRect (inst->zones[(size_t) i]).contains (e.position))
                hit = i;

        selected = hit;
        if (hit >= 0)
        {
            draft = original = inst->zones[(size_t) hit];
            const auto r = zoneRect (original);
            const float edge = juce::jmin (8.0f, r.getWidth() * 0.3f);
            if      (e.position.x < r.getX() + edge)       mode = Drag::left;
            else if (e.position.x > r.getRight() - edge)   mode = Drag::right;
            else if (e.position.y < r.getY() + 8.0f)       mode = Drag::top;
            else if (e.position.y > r.getBottom() - 8.0f)  mode = Drag::bottom;
            else                                           mode = Drag::move;
        }
        refreshSliders();
        repaint();
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (mode == Drag::none)
            return;
        const auto map = mapArea();
        const int dk = juce::roundToInt ((float) e.getDistanceFromDragStartX() / (map.getWidth() / 128.0f));
        const int dv = juce::roundToInt ((float) -e.getDistanceFromDragStartY() / map.getHeight() * 127.0f);
        draft = original;
        if (mode == Drag::left)   draft.loKey = juce::jlimit (0, original.hiKey, original.loKey + dk);
        if (mode == Drag::right)  draft.hiKey = juce::jlimit (original.loKey, 127, original.hiKey + dk);
        if (mode == Drag::top)    draft.hiVel = juce::jlimit (original.loVel, 127, original.hiVel + dv);
        if (mode == Drag::bottom) draft.loVel = juce::jlimit (1, original.hiVel, original.loVel + dv);
        if (mode == Drag::move)
        {
            const int k = juce::jlimit (-original.loKey, 127 - original.hiKey, dk);
            const int v = juce::jlimit (1 - original.loVel, 127 - original.hiVel, dv);
            draft.loKey += k; draft.hiKey += k;
            draft.loVel += v; draft.hiVel += v;
            draft.rootKey = juce::jlimit (0, 127, original.rootKey + k);
        }
        repaint();
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (mode != Drag::none && e.mouseWasDraggedSinceMouseDown())
            commit (draft, true);
        mode = Drag::none;
        refreshSliders();
        repaint();
    }

    bool keyPressed (const juce::KeyPress& k) override
    {
        if (k != juce::KeyPress (juce::KeyPress::deleteKey) && k != juce::KeyPress (juce::KeyPress::backspaceKey))
            return false;
        deleteSelected();
        return true;
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (16);
        auto top = area.removeFromTop (28);
        closeBtn.setBounds (top.removeFromRight (70));
        loopBtn.setBounds (top.removeFromLeft (70));
        for (auto* b : std::initializer_list<juce::Button*> { &loadBtn, &addBtn, &octBtn, &stretchBtn, &deleteBtn, &undoBtn })
            b->setBounds (top.removeFromLeft (112).reduced (3, 0));

        auto bottom = area.removeFromBottom (48);
        const int w = bottom.getWidth() / kFields;
        for (int f = 0; f < kFields; ++f)
        {
            auto cell = bottom.removeFromLeft (w).reduced (4, 0);
            labels[(size_t) f].setBounds (cell.removeFromTop (18));
            sliders[(size_t) f].setBounds (cell.removeFromTop (26));
        }
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff15161a));
        auto area = getLocalBounds().reduced (16);
        area.removeFromTop (36);

        const auto inst = proc.getMultisample();
        g.setColour (juce::Colours::white);
        juce::String title = inst != nullptr ? juce::String::fromUTF8 (inst->name.c_str()) + "  -  " : juce::String();
        title << proc.getMultisampleStatus();
        if (inst != nullptr && isValid (*inst, selected))
        {
            const auto& path = inst->samples[(size_t) inst->zones[(size_t) selected].sample]->path;
            title << "   |   " << juce::File (juce::String::fromUTF8 (path.c_str())).getFileName();
        }
        g.drawText (title, area.removeFromTop (20), juce::Justification::centredLeft);

        const auto map = mapArea();
        g.setColour (juce::Colour (0xff23252b));
        g.fillRect (map);

        const float keyW = map.getWidth() / 128.0f;
        for (int k = 0; k <= 120; k += 12)
        {
            const float x = map.getX() + (float) k * keyW;
            g.setColour (juce::Colours::white.withAlpha (0.12f));
            g.drawVerticalLine ((int) x, map.getY(), map.getBottom());
            g.setColour (juce::Colours::white.withAlpha (0.5f));
            g.drawText ("C" + juce::String (k / 12 + proc.getMultisampleMiddleC() - 5),
                        (int) x + 2, (int) map.getBottom() - 16, 30, 14, juce::Justification::left);
        }

        if (inst == nullptr || inst->zones.empty())
        {
            g.setColour (juce::Colours::grey);
            g.drawText ("Drop a folder or audio files here", map, juce::Justification::centred);
            return;
        }

        for (int i = 0; i < (int) inst->zones.size(); ++i)
            if (i != selected)
                drawZone (g, inst->zones[(size_t) i], juce::Colour (0xfff2ba49));
        if (isValid (*inst, selected))
            drawZone (g, mode != Drag::none ? draft : inst->zones[(size_t) selected], juce::Colour (0xff36d8e6));
    }

private:
    static constexpr int kFields = 7;
    enum class Drag { none, move, left, right, top, bottom };

    static bool isValid (const msampler::Instrument& i, int index)
    {
        return index >= 0 && index < (int) i.zones.size();
    }

    juce::Rectangle<float> mapArea() const
    {
        return getLocalBounds().reduced (16).withTrimmedTop (64).withTrimmedBottom (56).toFloat();
    }

    int keyAt (float x) const
    {
        const auto map = mapArea();
        return juce::jlimit (0, 127, (int) ((x - map.getX()) / (map.getWidth() / 128.0f)));
    }

    juce::Rectangle<float> zoneRect (const msampler::Zone& z) const
    {
        const auto map = mapArea();
        const float keyW = map.getWidth() / 128.0f;
        return { map.getX() + (float) z.loKey * keyW,
                 map.getBottom() - (float) z.hiVel / 127.0f * map.getHeight(),
                 (float) (z.hiKey - z.loKey + 1) * keyW,
                 (float) (z.hiVel - z.loVel + 1) / 127.0f * map.getHeight() };
    }

    void drawZone (juce::Graphics& g, const msampler::Zone& z, juce::Colour c) const
    {
        const auto r = zoneRect (z);
        const float keyW = mapArea().getWidth() / 128.0f;
        g.setColour (c.withAlpha (0.25f));
        g.fillRect (r);
        g.setColour (c);
        g.drawRect (r, 1.0f);
        g.fillRect (mapArea().getX() + (float) z.rootKey * keyW, r.getY() + 2.0f, juce::jmax (1.0f, keyW), 4.0f);
    }

    void commit (const msampler::Zone& zone, bool pushHistory)
    {
        const int index = selected;
        proc.editMultisample ([index, zone] (msampler::Instrument& i)
        {
            if (isValid (i, index))
                i.zones[(size_t) index] = msampler::clampZone (zone);
        }, pushHistory);
    }

    void deleteSelected()
    {
        const auto inst = proc.getMultisample();
        if (inst == nullptr || ! isValid (*inst, selected))
            return;
        const int index = selected;
        selected = -1;
        // La muestra se conserva en memoria para poder deshacer
        proc.editMultisample ([index] (msampler::Instrument& i)
        {
            if (isValid (i, index))
                i.zones.erase (i.zones.begin() + index);
        }, true);
    }

    void sliderChanged (int field)
    {
        const auto inst = proc.getMultisample();
        if (inst == nullptr || ! isValid (*inst, selected))
            return;
        auto z = inst->zones[(size_t) selected];
        const double v = sliders[(size_t) field].getValue();
        const int n = juce::roundToInt (v);
        if (field == 0) z.rootKey = n;
        if (field == 1) { z.loKey = n; z.hiKey = juce::jmax (z.hiKey, n); }
        if (field == 2) { z.hiKey = n; z.loKey = juce::jmin (z.loKey, n); }
        if (field == 3) { z.loVel = n; z.hiVel = juce::jmax (z.hiVel, n); }
        if (field == 4) { z.hiVel = n; z.loVel = juce::jmin (z.loVel, n); }
        if (field == 5) z.gainDb = (float) v;
        if (field == 6) z.tuneCents = (float) v;
        commit (z, ! sliderDragging || ! dragPushed);
        dragPushed = true;
        repaint();
    }

    void refreshSliders()
    {
        const auto inst = proc.getMultisample();
        const bool ok = inst != nullptr && isValid (*inst, selected);
        for (auto& s : sliders)
            s.setEnabled (ok);
        deleteBtn.setEnabled (ok);
        if (! ok)
            return;
        const auto& z = inst->zones[(size_t) selected];
        const double values[kFields] = { (double) z.rootKey, (double) z.loKey, (double) z.hiKey,
                                         (double) z.loVel, (double) z.hiVel,
                                         (double) z.gainDb, (double) z.tuneCents };
        for (int f = 0; f < kFields; ++f)
            sliders[(size_t) f].setValue (values[f], juce::dontSendNotification);
    }

    void timerCallback() override
    {
        if (! isShowing())
            return;
        octBtn.setButtonText ("Middle C = C" + juce::String (proc.getMultisampleMiddleC()));
        if (mode == Drag::none && ! sliderDragging)
            refreshSliders();
        repaint();
    }

    MiSinteProcessor& proc;
    juce::ToggleButton loopBtn { "LOOP" };
    juce::TextButton loadBtn { "LOAD FOLDER" }, addBtn { "ADD FILES" }, octBtn { "Middle C = C3" },
                     stretchBtn { "STRETCH KEYS" }, deleteBtn { "DELETE ZONE" }, undoBtn { "UNDO" },
                     closeBtn { "CLOSE" };
    juce::AudioProcessorValueTreeState::ButtonAttachment loopAttach;
    std::array<juce::Slider, kFields> sliders;
    std::array<juce::Label, kFields> labels;
    std::unique_ptr<juce::FileChooser> chooser;
    msampler::Zone draft, original;
    Drag mode = Drag::none;
    int selected = -1;
    bool sliderDragging = false, dragPushed = false;
};
