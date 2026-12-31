#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <vector>
#include "PluginProcessor.h"

// Caja numerica: un control rotatorio por dentro (admite arrastrar arriba/abajo y a los lados)
class MultiValueBoxLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    void drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height, float position,
                           float, float, juce::Slider& s) override
    {
        const juce::Rectangle<float> r ((float) x, (float) y, (float) width, (float) height);
        const float alpha = s.isEnabled() ? 1.0f : 0.35f;
        g.setColour (juce::Colour (0xff1f2126));
        g.fillRect (r);
        g.setColour (juce::Colour (0xff36d8e6).withAlpha (0.25f * alpha));
        g.fillRect (r.withWidth (r.getWidth() * position));
        g.setColour (juce::Colours::white.withAlpha (0.3f * alpha));
        g.drawRect (r, 1.0f);
        g.setColour (juce::Colours::white.withAlpha (alpha));
        g.setFont (juce::Font (juce::FontOptions (14.0f, juce::Font::bold)));
        g.drawText (s.getTextFromValue (s.getValue()), r, juce::Justification::centred);
    }
};

// Editor de zonas al estilo Sampler: teclado arriba, una fila por muestra,
// forma de onda con bucle abajo. Se dibuja a 1000 x 656 y el editor lo escala.
class MultisamplePanel final : public juce::Component,
                               public juce::FileDragAndDropTarget,
                               private juce::Timer,
                               private juce::ScrollBar::Listener
{
public:
    explicit MultisamplePanel (MiSinteProcessor& p)
        : proc (p), loopAttach (p.apvts, "smp_loop", loopBtn)
    {
        for (auto* b : std::initializer_list<juce::Button*> { &fileBtn, &viewBtn, &stretchBtn, &deleteBtn, &undoBtn,
                                                              &relBtn, &loopBtn, &octBtn, &closeBtn })
            addAndMakeVisible (*b);

        fileBtn.onClick = [this] { showFileMenu(); };
        viewBtn.onClick = [this] { velView = ! velView; viewBtn.setButtonText (velView ? "VIEW: VEL" : "VIEW: KEY"); repaint(); };
        stretchBtn.onClick = [this]
        {
            proc.editMultisample ([] (msampler::Instrument& i)
            {
                msampler::stretchKeys (i.zones);
                for (auto& z : i.zones) z.autoRange = true;
            }, true);
        };
        deleteBtn.onClick = [this] { deleteSelected(); };
        undoBtn.onClick = [this] { proc.undoMultisample(); };
        relBtn.onClick = [this] { changeZone ([] (msampler::Zone& z) { z.release = ! z.release; }); };
        octBtn.onClick = [this] { proc.setMultisampleMiddleC (proc.getMultisampleMiddleC() == 3 ? 4 : 3); };
        closeBtn.onClick = [this] { setVisible (false); };

        modeBox.addItemList ({ "LOOP: AUTO", "NO LOOP", "SUSTAIN LOOP", "SUSTAIN LOOP + RELEASE" }, 1);
        modeBox.onChange = [this]
        {
            const int m = modeBox.getSelectedId() - 1;
            if (m >= 0)
                changeZone ([m] (msampler::Zone& z) { z.loopMode = m; });
        };
        dirBox.addItemList ({ "FORWARD", "BACKWARDS", "PING-PONG" }, 1);
        dirBox.onChange = [this]
        {
            const int d = dirBox.getSelectedId() - 1;
            if (d >= 0)
                changeZone ([d] (msampler::Zone& z) { z.loopDir = d; });
        };
        addAndMakeVisible (modeBox);
        addAndMakeVisible (dirBox);

        static const char* names[kFields] = { "ROOT", "KEY LO", "KEY HI", "VEL LO", "VEL HI", "GAIN dB", "TUNE ct", "VEL XFADE" };
        static const double lo[kFields] = { 0, 0, 0, 1, 1, -48, -100, 0 };
        static const double hi[kFields] = { 127, 127, 127, 127, 127, 24, 100, 48 };
        for (int f = 0; f < kFields; ++f)
        {
            auto& s = sliders[(size_t) f];
            auto& l = labels[(size_t) f];
            s.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
            s.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
            if (f != kGain)
                s.setLookAndFeel (&valueBoxLook);
            if (f == kGain)
            {
                s.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
                s.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 72, 18);
                s.setDoubleClickReturnValue (true, 0.0);
            }
            if (f < 3) // las notas se muestran por su nombre
            {
                s.textFromValueFunction = [this] (double v) { return noteName (juce::roundToInt (v)); };
                s.valueFromTextFunction = [this] (const juce::String& t)
                {
                    const int n = msampler::parseNote (t.trim().toStdString(), proc.getMultisampleMiddleC());
                    return n >= 0 ? (double) n : t.getDoubleValue();
                };
            }
            s.setRange (lo[f], hi[f], f == 5 ? 0.1 : 1.0);
            if (f != kGain) // unos 5 pixeles de arrastre por paso
                s.setMouseDragSensitivity (juce::jmax (250, (int) (hi[f] - lo[f]) * 5));
            s.onDragStart = [this] { dragPushed = false; sliderDragging = true; };
            s.onDragEnd = [this] { sliderDragging = false; };
            s.onValueChange = [this, f] { sliderChanged (f); };
            l.setText (names[f], juce::dontSendNotification);
            l.setJustificationType (juce::Justification::centred);
            addAndMakeVisible (s);
            addAndMakeVisible (l);
        }

        // Zoom del teclado: dos tiradores = primera y ultima nota visibles
        zoom.setSliderStyle (juce::Slider::TwoValueHorizontal);
        zoom.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        zoom.setRange (0.0, 128.0, 1.0);
        zoom.setMinAndMaxValues (0.0, 128.0, juce::dontSendNotification);
        zoom.onValueChange = [this]
        {
            viewLo = (float) zoom.getMinValue();
            viewHi = juce::jmax (viewLo + 12.0f, (float) zoom.getMaxValue());
            repaint();
        };
        addAndMakeVisible (zoom);

        scroll.addListener (this);
        scroll.setAutoHide (false);
        addAndMakeVisible (scroll);
        setWantsKeyboardFocus (true);
        startTimerHz (10);
    }

    ~MultisamplePanel() override
    {
        scroll.removeListener (this);
        for (auto& s : sliders)
            s.setLookAndFeel (nullptr);
    }

    bool isInterestedInFileDrag (const juce::StringArray& paths) override
    {
        for (const auto& p : paths)
            if (juce::File (p).isDirectory() || juce::File (p).hasFileExtension ("wav;aif;aiff;flac;ogg;mp3"))
                return true;
        return false;
    }

    void fileDragMove (const juce::StringArray&, int x, int y) override { hoverKey = keyUnder ((float) x, (float) y); repaint(); }
    void fileDragExit (const juce::StringArray&) override { hoverKey = -1; repaint(); }

    void filesDropped (const juce::StringArray& paths, int x, int y) override
    {
        const int key = keyUnder ((float) x, (float) y);
        hoverKey = -1;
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
            proc.addMultisampleFiles (files, key >= 0 ? key : 60);
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        const int key = keyUnder (e.position.x, e.position.y);
        if (key != hoverKey)
        {
            hoverKey = key;
            repaint();
        }
    }

    void mouseExit (const juce::MouseEvent&) override
    {
        hoverKey = -1;
        repaint();
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        grabKeyboardFocus();
        mode = Drag::none;
        hoverKey = -1;
        loopPushed = false;
        const auto inst = proc.getMultisample();
        if (inst == nullptr)
            return;

        if (rowsArea().contains (e.position))
        {
            const int row = firstRow + (int) ((e.position.y - rowsArea().getY()) / kRowH);
            if (! isValid (*inst, row))
                return;
            selected = row;
            draft = original = inst->zones[(size_t) row];
            const auto r = barRect (original, row);
            if (e.position.x >= gridX() && r.expanded (8.0f, 0.0f).contains (e.position))
            {
                const float edge = juce::jlimit (4.0f, 14.0f, r.getWidth() * 0.3f);
                mode = e.position.x < r.getX() + edge ? Drag::left
                     : e.position.x > r.getRight() - edge ? Drag::right : Drag::move;
            }
        }
        else if (isValid (*inst, selected) && (loopBar().contains (e.position) || waveArea().contains (e.position)))
        {
            draft = original = inst->zones[(size_t) selected];
            const auto loop = loopRange (*inst, original);
            const float xa = waveX (loop.first), xb = waveX (loop.second);
            if (std::abs (e.position.x - xa) < 12.0f)      mode = Drag::loopStart;
            else if (std::abs (e.position.x - xb) < 12.0f) mode = Drag::loopEnd;
            if (mode != Drag::none)
            {
                draft.loopA = loop.first;
                draft.loopB = loop.second;
                original = draft;
            }
        }
        refreshControls();
        repaint();
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (mode == Drag::none || ! e.mouseWasDraggedSinceMouseDown())
            return;
        draft = original;

        if (mode == Drag::loopStart || mode == Drag::loopEnd)
        {
            const float v = juce::jlimit (0.0f, 1.0f, (e.position.x - waveArea().getX()) / waveArea().getWidth());
            if (mode == Drag::loopStart) draft.loopA = juce::jmin (v, draft.loopB - 0.001f);
            else                         draft.loopB = juce::jmax (v, draft.loopA + 0.001f);
            if (draft.loopMode == msampler::loopAuto || draft.loopMode == msampler::loopOff)
                draft.loopMode = msampler::loopSustainRelease;
            commit (draft, ! loopPushed); // se oye en la nota que ya suena
            loopPushed = true;
        }
        else
        {
            const float unit = gridW() / (velView ? 127.0f : viewHi - viewLo);
            const int d = juce::roundToInt ((float) e.getDistanceFromDragStartX() / unit);
            if (velView)
            {
                if (mode == Drag::left)  draft.loVel = juce::jlimit (1, original.hiVel, original.loVel + d);
                if (mode == Drag::right) draft.hiVel = juce::jlimit (original.loVel, 127, original.hiVel + d);
                if (mode == Drag::move)
                {
                    const int v = juce::jlimit (1 - original.loVel, 127 - original.hiVel, d);
                    draft.loVel += v; draft.hiVel += v;
                }
            }
            else
            {
                if (mode == Drag::left)  draft.loKey = juce::jlimit (0, original.hiKey, original.loKey + d);
                if (mode == Drag::right) draft.hiKey = juce::jlimit (original.loKey, 127, original.hiKey + d);
                if (mode == Drag::move)
                {
                    const int k = juce::jlimit (-original.loKey, 127 - original.hiKey, d);
                    draft.loKey += k; draft.hiKey += k;
                    draft.rootKey = juce::jlimit (0, 127, original.rootKey + k);
                }
            }
        }
        repaint();
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (mode != Drag::none && e.mouseWasDraggedSinceMouseDown() && ! loopPushed)
            commit (draft, true);
        loopPushed = false;
        mode = Drag::none;
        refreshControls();
        repaint();
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (loopBar().contains (e.position)) // igual que en el MSEG
            changeZone ([] (msampler::Zone& z) { z.loopDir = (z.loopDir + 1) % 3; });
        else if (keyboardArea().contains (e.position)) // doble clic en una tecla = nota raiz
        {
            const int key = keyUnder (e.position.x, e.position.y);
            changeZone ([key] (msampler::Zone& z) { z.rootKey = key; });
        }
    }

    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& w) override
    {
        scroll.setCurrentRangeStart (scroll.getCurrentRangeStart() - (double) w.deltaY * 4.0);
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
        auto top = getLocalBounds().reduced (10, 0).withTrimmedTop (8).removeFromTop (28);
        closeBtn.setBounds (top.removeFromRight (80));
        for (auto* b : std::initializer_list<juce::Button*> { &fileBtn, &viewBtn, &stretchBtn, &deleteBtn, &undoBtn, &relBtn })
            b->setBounds (top.removeFromLeft (118).reduced (3, 0));
        loopBtn.setBounds (top.removeFromLeft (70));
        octBtn.setBounds (top.removeFromLeft (110).reduced (3, 0));

        zoom.setBounds ((int) gridX(), 60, (int) gridW(), 18);
        scroll.setBounds ((int) (gridX() + gridW()) + 2, (int) rowsArea().getY(), 14, (int) rowsArea().getHeight());
        modeBox.setBounds (10, 366, 220, 24);
        dirBox.setBounds (238, 366, 130, 24);

        const int w = (getWidth() - 20) / (kFields - 1);
        int column = 0;
        for (int f = 0; f < kFields; ++f)
        {
            if (f == kGain)
                continue;
            labels[(size_t) f].setBounds (10 + column * w, 590, w - 8, 18);
            sliders[(size_t) f].setBounds (14 + column * w, 610, w - 16, 28);
            ++column;
        }
        labels[kGain].setBounds (getWidth() - 110, 420, 100, 18);
        sliders[kGain].setBounds (getWidth() - 105, 440, 90, 110);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff15161a));
        const auto inst = proc.getMultisample();

        g.setColour (juce::Colours::white);
        g.setFont (juce::Font (juce::FontOptions (14.0f)));
        juce::String title = inst != nullptr ? juce::String::fromUTF8 (inst->name.c_str()) + "  -  " : juce::String();
        title << proc.getMultisampleStatus();
        g.drawText (title, 10, 40, 780, 18, juce::Justification::centredLeft);

        // Lectura grande de la nota mientras se mueve o estira
        juce::String readout;
        if (inst != nullptr && isValid (*inst, selected))
        {
            const auto z = shown (*inst, selected);
            readout = velView ? "VEL " + juce::String (z.loVel) + " - " + juce::String (z.hiVel)
                              : noteName (z.loKey) + " - " + noteName (z.hiKey) + "   ROOT " + noteName (z.rootKey);
        }
        g.setColour (juce::Colour (0xff36d8e6));
        g.setFont (juce::Font (juce::FontOptions (16.0f, juce::Font::bold)));
        g.drawText (readout, getWidth() - 370, 40, 360, 18, juce::Justification::centredRight);
        g.setColour (juce::Colours::grey);
        g.setFont (juce::Font (juce::FontOptions (11.0f)));
        g.drawText ("ZOOM", 10, 60, 100, 18, juce::Justification::centredLeft);
        if (hoverKey >= 0)
            g.drawText ("NOTE " + noteName (hoverKey), 60, 60, 110, 18, juce::Justification::centredLeft);

        drawKeyboard (g, inst.get());
        drawRows (g, inst.get());
        drawGuides (g, inst.get());
        drawWave (g, inst.get());
    }

private:
    static constexpr int kFields = 8;
    static constexpr int kGain = 5;
    static constexpr float kNameW = 180.0f;
    static constexpr float kRowH = 22.0f;
    enum class Drag { none, move, left, right, loopStart, loopEnd };

    static bool isValid (const msampler::Instrument& i, int index)
    {
        return index >= 0 && index < (int) i.zones.size();
    }

    float gridX() const { return 10.0f + kNameW; }
    float gridW() const { return (float) getWidth() - gridX() - 28.0f; }
    juce::Rectangle<float> keyboardArea() const { return { gridX(), 80.0f, gridW(), 40.0f }; }
    juce::Rectangle<float> rowsArea() const { return { 10.0f, 122.0f, kNameW + gridW(), kRowH * 10.0f + 16.0f }; }
    juce::Rectangle<float> loopBar() const { return { 10.0f, 396.0f, (float) getWidth() - 130.0f, 20.0f }; }
    juce::Rectangle<float> waveArea() const { return { 10.0f, 418.0f, (float) getWidth() - 130.0f, 164.0f }; }
    float keyX (float key) const { return gridX() + (key - viewLo) / (viewHi - viewLo) * gridW(); }
    float waveX (float v) const { return waveArea().getX() + v * waveArea().getWidth(); }

    int keyUnder (float x, float y) const
    {
        if (x < gridX() || x > gridX() + gridW() || y < keyboardArea().getY() || y > rowsArea().getBottom())
            return -1;
        return juce::jlimit (0, 127, (int) (viewLo + (x - gridX()) / gridW() * (viewHi - viewLo)));
    }

    juce::String noteName (int n) const
    {
        static const char* names[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        return juce::String (names[n % 12]) + juce::String (n / 12 + proc.getMultisampleMiddleC() - 5);
    }

    msampler::Zone shown (const msampler::Instrument& i, int index) const
    {
        return (mode != Drag::none && index == selected) ? draft : i.zones[(size_t) index];
    }

    juce::Rectangle<float> barRect (const msampler::Zone& z, int row) const
    {
        const float y = rowsArea().getY() + (float) (row - firstRow) * kRowH + 2.0f;
        const float x1 = velView ? gridX() + (float) (z.loVel - 1) / 127.0f * gridW() : keyX ((float) z.loKey);
        const float x2 = velView ? gridX() + (float) z.hiVel / 127.0f * gridW() : keyX ((float) z.hiKey + 1.0f);
        return { x1, y, juce::jmax (4.0f, x2 - x1), kRowH - 4.0f };
    }

    static juce::String fileName (const msampler::Instrument& i, const msampler::Zone& z)
    {
        return juce::File (juce::String::fromUTF8 (i.samples[(size_t) z.sample]->path.c_str())).getFileName();
    }

    // Bucle que se ve y se edita: el propio, el del archivo o la muestra entera
    static std::pair<float, float> loopRange (const msampler::Instrument& i, const msampler::Zone& z)
    {
        if (z.loopB > z.loopA)
            return { z.loopA, z.loopB };
        const auto& s = *i.samples[(size_t) z.sample];
        if (s.loopEnd > s.loopStart && s.loopStart >= 0)
            return { (float) s.loopStart / (float) s.frames, (float) s.loopEnd / (float) s.frames };
        return { 0.0f, 1.0f };
    }

    void drawKeyboard (juce::Graphics& g, const msampler::Instrument* inst) const
    {
        juce::Graphics::ScopedSaveState save (g);
        const auto area = keyboardArea();
        g.reduceClipRegion (area.toNearestInt());
        g.setColour (juce::Colour (0xffd8d8dc));
        g.fillRect (area);

        for (int k = (int) viewLo; k < 128 && (float) k < viewHi; ++k)
        {
            const float x = keyX ((float) k), w = keyX ((float) k + 1.0f) - x;
            const int n = k % 12;
            if (n == 1 || n == 3 || n == 6 || n == 8 || n == 10)
            {
                g.setColour (juce::Colour (0xff26272c));
                g.fillRect (x, area.getY(), w, area.getHeight() * 0.6f);
            }
            g.setColour (juce::Colours::black.withAlpha (0.25f));
            g.drawVerticalLine ((int) x, n == 0 || n == 5 ? area.getY() : area.getY() + area.getHeight() * 0.6f, area.getBottom());
        }

        auto mark = [&] (int key, juce::Colour c)
        {
            g.setColour (c);
            g.fillRect (keyX ((float) key), area.getY(), keyX ((float) key + 1.0f) - keyX ((float) key), area.getHeight() * 0.6f);
        };
        if (inst != nullptr && isValid (*inst, selected) && ! velView)
        {
            const auto z = shown (*inst, selected);
            g.setColour (juce::Colour (0xff36d8e6).withAlpha (0.35f));
            g.fillRect (keyX ((float) z.loKey), area.getY(), keyX ((float) z.hiKey + 1.0f) - keyX ((float) z.loKey), area.getHeight());
            mark (z.rootKey, juce::Colour (0xfff2ba49));
        }
        if (hoverKey >= 0)
            mark (hoverKey, juce::Colour (0xff36d8e6));

        g.setColour (juce::Colours::black);
        g.setFont (juce::Font (juce::FontOptions (10.0f, juce::Font::bold)));
        for (int k = 0; k < 128; k += 12)
            g.drawText (noteName (k), (int) keyX ((float) k) + 1, (int) area.getBottom() - 14, 34, 12, juce::Justification::centredLeft);
    }

    void drawRows (juce::Graphics& g, const msampler::Instrument* inst)
    {
        const auto area = rowsArea();
        g.setColour (juce::Colour (0xff1f2126));
        g.fillRect (area);
        if (inst == nullptr || inst->zones.empty())
        {
            g.setColour (juce::Colours::grey);
            g.setFont (juce::Font (juce::FontOptions (15.0f)));
            g.drawText ("Drop a folder or audio files on the keys", area, juce::Justification::centred);
            return;
        }

        if (! velView)
        {
            g.setColour (juce::Colours::white.withAlpha (0.12f));
            for (int k = 0; k < 128; k += 12)
                if ((float) k >= viewLo && (float) k <= viewHi)
                    g.drawVerticalLine ((int) keyX ((float) k), area.getY(), area.getBottom());
        }

        const int last = juce::jmin ((int) inst->zones.size(), firstRow + kRows);
        for (int i = firstRow; i < last; ++i)
        {
            const auto z = shown (*inst, i);
            const float y = area.getY() + (float) (i - firstRow) * kRowH;
            const auto colour = juce::Colour (i == selected ? 0xff36d8e6 : (z.release ? 0xffc48bff : 0xfff2ba49));
            if (i == selected)
            {
                g.setColour (colour.withAlpha (0.12f));
                g.fillRect (area.getX(), y, area.getWidth(), kRowH);
            }
            g.setColour (i == selected ? colour : juce::Colours::white.withAlpha (0.8f));
            g.setFont (juce::Font (juce::FontOptions (11.0f)));
            g.drawText (fileName (*inst, z), (int) area.getX() + 4, (int) y, (int) kNameW - 8, (int) kRowH,
                        juce::Justification::centredLeft, true);

            juce::Graphics::ScopedSaveState save (g);
            g.reduceClipRegion (juce::Rectangle<float> (gridX(), y, gridW(), kRowH).toNearestInt());
            const auto r = barRect (z, i);
            g.setColour (colour.withAlpha (0.45f));
            g.fillRect (r);
            g.setColour (colour);
            g.drawRect (r, 1.0f);
            if (! velView)
                g.fillRect (keyX ((float) z.rootKey), r.getY(), juce::jmax (3.0f, keyX (1.0f) - keyX (0.0f)), r.getHeight());
            g.setColour (juce::Colours::white);
            const auto text = velView ? juce::String (z.loVel) + " - " + juce::String (z.hiVel)
                                      : noteName (z.loKey) + " - " + noteName (z.hiKey);
            if (r.getWidth() > 64.0f)
                g.drawText (text, r.toNearestInt(), juce::Justification::centred);
        }
    }

    void drawGuides (juce::Graphics& g, const msampler::Instrument* inst) const
    {
        const bool moving = mode == Drag::move || mode == Drag::left || mode == Drag::right;
        if (! moving || velView || inst == nullptr || ! isValid (*inst, selected))
            return;

        const auto z = shown (*inst, selected);
        const float top = keyboardArea().getY(), bottom = rowsArea().getBottom();
        g.setFont (juce::Font (juce::FontOptions (12.0f, juce::Font::bold)));

        auto guide = [&] (float x, int key, bool isStart)
        {
            if (x < gridX() - 1.0f || x > gridX() + gridW() + 1.0f)
                return;
            g.setColour (juce::Colour (0xff36d8e6));
            g.fillRect (x - 1.0f, top, 2.0f, bottom - top);
            const juce::Rectangle<float> tag (isStart ? x - 38.0f : x, bottom - 18.0f, 38.0f, 18.0f);
            g.fillRect (tag);
            g.setColour (juce::Colours::black);
            g.drawText (noteName (key), tag, juce::Justification::centred);
        };
        guide (keyX ((float) z.loKey), z.loKey, true);
        guide (keyX ((float) z.hiKey + 1.0f), z.hiKey, false);
    }

    void updatePeaks (const std::shared_ptr<const msampler::Sample>& s)
    {
        if (s == peakSample)
            return;
        peakSample = s;
        const int width = (int) waveArea().getWidth();
        peaks.assign ((size_t) width, 0.0f);
        const auto& data = s->mip[0].l;
        for (int x = 0; x < width; ++x)
        {
            const size_t from = data.size() * (size_t) x / (size_t) width;
            const size_t to = data.size() * (size_t) (x + 1) / (size_t) width;
            for (size_t i = from; i < to; ++i)
                peaks[(size_t) x] = juce::jmax (peaks[(size_t) x], std::abs (data[i]));
        }
    }

    void drawWave (juce::Graphics& g, const msampler::Instrument* inst)
    {
        const auto area = waveArea();
        g.setColour (juce::Colour (0xff0d0e12));
        g.fillRect (area);
        g.fillRect (loopBar());
        if (inst == nullptr || ! isValid (*inst, selected))
        {
            g.setColour (juce::Colours::grey);
            g.setFont (juce::Font (juce::FontOptions (14.0f)));
            g.drawText ("Select a sample to edit its loop", area, juce::Justification::centred);
            return;
        }

        const auto z = shown (*inst, selected);
        updatePeaks (inst->samples[(size_t) z.sample]);
        // La onda refleja la ganancia; en rojo lo que supera 0 dB
        const float gain = std::pow (10.0f, z.gainDb / 20.0f);
        for (size_t x = 0; x < peaks.size(); ++x)
        {
            const float level = peaks[x] * gain;
            g.setColour (level > 1.0f ? juce::Colour (0xffff5a5a) : juce::Colours::white.withAlpha (0.7f));
            const float h = juce::jmin (1.0f, level) * area.getHeight() * 0.48f;
            g.drawVerticalLine ((int) area.getX() + (int) x, area.getCentreY() - h, area.getCentreY() + h + 1.0f);
        }

        const auto loop = loopRange (*inst, z);
        const bool hasLoop = z.loopMode >= msampler::loopSustain
                             || (z.loopMode == msampler::loopAuto && (loopBtn.getToggleState() || z.loopB > z.loopA
                                                                      || peakSample->loopEnd > peakSample->loopStart));
        const auto colour = juce::Colour (0xfff2ba49).withMultipliedAlpha (hasLoop ? 1.0f : 0.35f);
        const float xa = waveX (loop.first), xb = waveX (loop.second);
        g.setColour (colour.withMultipliedAlpha (0.14f));
        g.fillRect (xa, area.getY(), xb - xa, area.getHeight());
        g.setColour (colour);
        g.fillRect (xa, loopBar().getY(), xb - xa, loopBar().getHeight());
        g.fillRect (xa - 2.0f, loopBar().getY(), 4.0f, area.getBottom() - loopBar().getY());
        g.fillRect (xb - 2.0f, loopBar().getY(), 4.0f, area.getBottom() - loopBar().getY());

        static const char* dirs[3] = { "FORWARD  >>", "BACKWARDS  <<", "PING-PONG  < >" };
        g.setColour (juce::Colours::black);
        g.setFont (juce::Font (juce::FontOptions (11.0f, juce::Font::bold)));
        g.drawText (hasLoop ? dirs[juce::jlimit (0, 2, z.loopDir)] : "NO LOOP",
                    juce::Rectangle<float> (xa, loopBar().getY(), juce::jmax (110.0f, xb - xa), loopBar().getHeight()),
                    juce::Justification::centred);
    }

    void commit (const msampler::Zone& zone, bool pushHistory)
    {
        const int index = selected;
        proc.editMultisample ([index, zone] (msampler::Instrument& i)
        {
            if (! isValid (i, index))
                return;
            auto z = msampler::clampZone (zone);
            const auto& old = i.zones[(size_t) index];
            if (z.loKey != old.loKey || z.hiKey != old.hiKey)
                z.autoRange = false;
            i.zones[(size_t) index] = z;
        }, pushHistory);
    }

    template <typename Fn>
    void changeZone (Fn change)
    {
        const auto inst = proc.getMultisample();
        if (inst == nullptr || ! isValid (*inst, selected))
            return;
        auto z = inst->zones[(size_t) selected];
        change (z);
        commit (z, true);
        refreshControls();
        repaint();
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

    void showFileMenu()
    {
        juce::PopupMenu menu;
        menu.addItem (1, "Load folder...");
        menu.addItem (2, "Add files...");
        menu.addSeparator();
        menu.addItem (3, "Open instrument...");
        menu.addItem (4, "Save instrument...", proc.getMultisample() != nullptr);
        const juce::Component::SafePointer<MultisamplePanel> safe (this);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (fileBtn), [safe] (int result)
        {
            if (safe != nullptr && result > 0)
                safe->chooseFile (result);
        });
    }

    void chooseFile (int action)
    {
        using Flags = juce::FileBrowserComponent;
        const char* audio = "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3";
        chooser = std::make_unique<juce::FileChooser> (
            action == 1 ? "Select a sample folder" : action == 2 ? "Add samples"
                        : action == 3 ? "Open instrument" : "Save instrument",
            juce::File(), action == 2 ? audio : action >= 3 ? "*.diffmulti" : "*");

        int browserFlags = Flags::openMode | Flags::canSelectFiles;
        if (action == 1) browserFlags = Flags::openMode | Flags::canSelectDirectories;
        if (action == 2) browserFlags |= Flags::canSelectMultipleItems;
        if (action == 4) browserFlags = Flags::saveMode | Flags::canSelectFiles | Flags::warnAboutOverwriting;

        chooser->launchAsync (browserFlags, [this, action] (const juce::FileChooser& fc)
        {
            const auto files = fc.getResults();
            if (files.isEmpty())
                return;
            const auto file = files[0];
            if (action == 1 && file.isDirectory())
            {
                selected = -1;
                proc.loadMultisampleFolder (file);
            }
            if (action == 2)
            {
                int key = 60;
                const auto inst = proc.getMultisample();
                if (inst != nullptr && isValid (*inst, selected))
                    key = juce::jmin (127, inst->zones[(size_t) selected].hiKey + 1);
                proc.addMultisampleFiles (files, key);
            }
            if (action == 3)
            {
                selected = -1;
                proc.openMultisampleFile (file);
            }
            if (action == 4)
                proc.saveMultisampleFile (file.withFileExtension ("diffmulti"));
        });
    }

    void sliderChanged (int field)
    {
        const auto inst = proc.getMultisample();
        if (inst == nullptr)
            return;
        const double v = sliders[(size_t) field].getValue();
        const int n = juce::roundToInt (v);
        if (field == kFields - 1) // ajuste de todo el instrumento
        {
            proc.editMultisample ([n] (msampler::Instrument& i) { i.velFade = n; }, ! sliderDragging || ! dragPushed);
            dragPushed = true;
            return;
        }
        if (! isValid (*inst, selected))
            return;
        auto z = inst->zones[(size_t) selected];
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

    void refreshControls()
    {
        const auto inst = proc.getMultisample();
        const bool ok = inst != nullptr && isValid (*inst, selected);
        for (auto& s : sliders)
            s.setEnabled (ok);
        sliders[kFields - 1].setEnabled (inst != nullptr);
        for (auto* c : std::initializer_list<juce::Component*> { &deleteBtn, &relBtn, &modeBox, &dirBox })
            c->setEnabled (ok);

        const int rows = inst != nullptr ? (int) inst->zones.size() : 0;
        scroll.setRangeLimits (0.0, (double) juce::jmax (rows, kRows), juce::dontSendNotification);
        scroll.setCurrentRange ((double) firstRow, (double) kRows, juce::dontSendNotification);
        firstRow = juce::roundToInt (scroll.getCurrentRangeStart());

        if (inst != nullptr)
            sliders[kFields - 1].setValue (inst->velFade, juce::dontSendNotification);
        relBtn.setToggleState (ok && inst->zones[(size_t) selected].release, juce::dontSendNotification);
        if (! ok)
            return;
        const auto& z = inst->zones[(size_t) selected];
        const double values[kFields - 1] = { (double) z.rootKey, (double) z.loKey, (double) z.hiKey,
                                             (double) z.loVel, (double) z.hiVel,
                                             (double) z.gainDb, (double) z.tuneCents };
        for (int f = 0; f < kFields - 1; ++f)
            sliders[(size_t) f].setValue (values[f], juce::dontSendNotification);
        modeBox.setSelectedId (z.loopMode + 1, juce::dontSendNotification);
        dirBox.setSelectedId (z.loopDir + 1, juce::dontSendNotification);
    }

    void scrollBarMoved (juce::ScrollBar*, double start) override
    {
        firstRow = juce::roundToInt (start);
        repaint();
    }

    void timerCallback() override
    {
        if (! isShowing())
            return;
        const int octave = proc.getMultisampleMiddleC();
        octBtn.setButtonText ("Middle C = C" + juce::String (octave));
        if (octave != shownOctave)
        {
            shownOctave = octave;
            for (auto& s : sliders)
                s.updateText();
        }
        if (mode == Drag::none && ! sliderDragging)
            refreshControls();
        repaint();
    }

    static constexpr int kRows = 10;

    MiSinteProcessor& proc;
    juce::ToggleButton loopBtn { "LOOP" };
    juce::TextButton fileBtn { "FILE" }, viewBtn { "VIEW: KEY" }, stretchBtn { "STRETCH KEYS" },
                     deleteBtn { "DELETE ZONE" }, undoBtn { "UNDO" }, relBtn { "RELEASE ZONE" },
                     octBtn { "Middle C = C3" }, closeBtn { "CLOSE" };
    juce::AudioProcessorValueTreeState::ButtonAttachment loopAttach;
    juce::ComboBox modeBox, dirBox;
    juce::Slider zoom;
    juce::ScrollBar scroll { true };
    MultiValueBoxLookAndFeel valueBoxLook; // declarado antes que los sliders
    std::array<juce::Slider, kFields> sliders;
    std::array<juce::Label, kFields> labels;
    std::unique_ptr<juce::FileChooser> chooser;
    std::shared_ptr<const msampler::Sample> peakSample;
    std::vector<float> peaks;
    msampler::Zone draft, original;
    Drag mode = Drag::none;
    float viewLo = 0.0f, viewHi = 128.0f;
    int selected = -1, hoverKey = -1, firstRow = 0, shownOctave = 3;
    bool velView = false, sliderDragging = false, dragPushed = false, loopPushed = false;
};
