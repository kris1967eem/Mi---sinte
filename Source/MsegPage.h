#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <functional>
#include <vector>

#include "DiffraktParams.h"
#include "EffectParameterRegistry.h"
#include "FxKnob.h"
#include "MsegEngine.h"

namespace MsegUI
{
    inline juce::Colour colour (int m)
    {
        static const juce::uint32 argb[mseg::kNumMsegs] = { 0xffff8a2a, 0xff29d3ff, 0xff8dff57,
                                                            0xffff4fa3, 0xffffd83d, 0xffa98bff };
        return juce::Colour (argb[m]);
    }

    // ---- Operaciones sobre un tramo de la curva -------------------------------------------------
    using Nodes = std::vector<mseg::Node>;

    // Tramo [a, b] con x relativa a "a", incluidos sus dos extremos
    inline Nodes extract (const mseg::Shape& s, float a, float b)
    {
        Nodes out;
        float startCurve = 0.0f;
        for (int i = 0; i < s.count; ++i)
            if (s.nodes[(size_t) i].x <= a)
                startCurve = s.nodes[(size_t) i].curve;

        out.push_back ({ 0.0f, mseg::evaluate (s, a), startCurve });
        for (int i = 0; i < s.count; ++i)
        {
            const auto n = s.nodes[(size_t) i];
            if (n.x > a && n.x < b)
                out.push_back ({ n.x - a, n.y, n.curve });
        }
        out.push_back ({ b - a, mseg::evaluate (s, b - 0.0001f), 0.0f });
        return out;
    }

    // Sustituye el tramo [a, b] por "part" (se escala a ese ancho)
    inline void splice (mseg::Shape& s, float a, float b, const Nodes& part)
    {
        if (part.size() < 2 || b - a < 0.01f || part.back().x <= 0.0f)
            return;

        Nodes out;
        for (int i = 0; i < s.count; ++i)
            if (s.nodes[(size_t) i].x < a)
                out.push_back (s.nodes[(size_t) i]);

        if (a > 0.0f)
            out.push_back ({ a, mseg::evaluate (s, a - 0.0001f), 0.0f });

        const float scale = (b - a) / part.back().x;
        for (auto n : part)
            out.push_back ({ a + n.x * scale, n.y, n.curve });

        const bool hasRight = s.nodes[(size_t) s.count - 1].x > b;
        if (hasRight)
        {
            float curve = 0.0f;
            for (int i = 0; i < s.count; ++i)
                if (s.nodes[(size_t) i].x <= b)
                    curve = s.nodes[(size_t) i].curve;
            out.push_back ({ b, mseg::evaluate (s, b), curve });
            for (int i = 0; i < s.count; ++i)
                if (s.nodes[(size_t) i].x > b)
                    out.push_back (s.nodes[(size_t) i]);
        }

        // quita nodos repetidos
        Nodes clean;
        for (const auto& n : out)
        {
            if (! clean.empty() && std::abs (clean.back().x - n.x) < 0.0005f && std::abs (clean.back().y - n.y) < 0.0005f)
                clean.back() = n;
            else
                clean.push_back (n);
        }

        if ((int) clean.size() > mseg::kMaxNodes)
            return;   // no cabe: se deja como estaba

        s.count = (int) clean.size();
        for (int i = 0; i < s.count; ++i)
            s.nodes[(size_t) i] = clean[(size_t) i];
    }

    // Formas de partida (x en 0..1)
    inline Nodes factoryShape (int index)
    {
        switch (index)
        {
            case 0:  return { { 0, 0, -0.3f }, { 0.08f, 1, -0.4f }, { 0.35f, 0.6f, 0 }, { 0.7f, 0.6f, -0.3f }, { 1, 0, 0 } };   // ADSR
            case 1:  return { { 0, 0, 0 }, { 1, 1, 0 } };                                                                        // Rampa
            case 2:  return { { 0, 0, 0 }, { 0.5f, 1, 0 }, { 1, 0, 0 } };                                                        // Triangulo
            default:
            {
                Nodes n;                                                                                                          // Trance gate
                for (int i = 0; i < 8; ++i)
                {
                    const float x = (float) i / 8.0f;
                    n.push_back ({ x, 1, 0 });
                    n.push_back ({ x + 0.075f, 1, 0 });
                    n.push_back ({ x + 0.075f, 0, 0 });
                    n.push_back ({ x + 0.125f, 0, 0 });
                }
                return n;
            }
        }
    }
}

// Editor grafico de nodos
class MsegGraph final : public juce::Component, private juce::Timer
{
public:
    std::function<void()> onTimeChanged;
    juce::String timeText;
    bool snap = true, bars = false;

    MsegGraph (juce::AudioProcessorValueTreeState& state, MsegEngine& engineToUse) : apvts (state), engine (engineToUse)
    {
        startTimerHz (30);
    }

    void setIndex (int m)
    {
        index = m;
        selected = -1;
        selA = selB = 0.0f;
        setTime ({});
        repaint();
    }

    // ---- Herramientas ----
    void copy()
    {
        clipboard() = MsegUI::extract (engine.getShape (index), from(), to());
    }

    void paste()
    {
        if (! clipboard().empty())
            edit ([this] (mseg::Shape& s) { MsegUI::splice (s, from(), to(), clipboard()); });
    }

    void invert()
    {
        edit ([this] (mseg::Shape& s)
        {
            auto part = MsegUI::extract (s, from(), to());
            for (auto& n : part)
                n.y = 1.0f - n.y;
            MsegUI::splice (s, from(), to(), part);
        });
    }

    void reverse()
    {
        edit ([this] (mseg::Shape& s)
        {
            const auto part = MsegUI::extract (s, from(), to());
            const float width = part.back().x;
            MsegUI::Nodes out;
            for (int i = (int) part.size(); --i >= 0;)
                out.push_back ({ width - part[(size_t) i].x, part[(size_t) i].y,
                                 i > 0 ? -part[(size_t) i - 1].curve : 0.0f });
            MsegUI::splice (s, from(), to(), out);
        });
    }

    void clear()
    {
        edit ([this] (mseg::Shape& s)
        {
            const float base = bipolar() ? 0.5f : 0.0f;
            s.nodes[0] = { 0.0f, base, 0.0f };
            s.nodes[1] = { length(), base, 0.0f };
            s.count = 2;
        });
        selA = selB = 0.0f;
    }

    void applyFactory (int which)
    {
        edit ([this, which] (mseg::Shape& s) { MsegUI::splice (s, from(), to(), MsegUI::factoryShape (which)); });
    }

    // Carga un WAV de un ciclo como curva. loopZone: solo entre los marcadores
    bool importWave (const juce::File& file, bool loopZone)
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
        if (reader == nullptr || reader->lengthInSamples < 2)
            return false;

        const int samples = (int) juce::jmin ((juce::int64) (1 << 20), reader->lengthInSamples);
        juce::AudioBuffer<float> audio (1, samples);
        reader->read (&audio, 0, samples, 0, true, false);
        const float peak = juce::jmax (1.0e-6f, audio.getMagnitude (0, 0, samples));

        constexpr int points = 128;
        MsegUI::Nodes part;
        for (int i = 0; i < points; ++i)
        {
            const float at = (float) i / (float) (points - 1);
            const float sample = audio.getSample (0, juce::roundToInt (at * (float) (samples - 1)));
            part.push_back ({ at, juce::jlimit (0.0f, 1.0f, 0.5f + 0.5f * sample / peak), 0.0f });
        }

        edit ([this, loopZone, &part] (mseg::Shape& s)
        {
            const float a = loopZone ? juce::jmin (s.loopStart, length()) : from();
            const float b = loopZone ? juce::jmin (s.loopEnd, length()) : to();
            MsegUI::splice (s, a, b, part);
        });
        return true;
    }

    void undo()
    {
        auto& stack = history[(size_t) index];
        if (stack.empty())
            return;
        engine.setShape (index, stack.back());
        stack.pop_back();
        selected = -1;
        repaint();
    }

    void pushUndo()
    {
        auto& stack = history[(size_t) index];
        stack.push_back (engine.getShape (index));
        if (stack.size() > 40)
            stack.erase (stack.begin());
    }

    // ---- Dibujo ----
    void paint (juce::Graphics& g) override
    {
        const auto shape = engine.getShape (index);
        const auto col = MsegUI::colour (index);
        const float len = length();
        const float w = (float) getWidth();

        g.fillAll (juce::Colour (0xff0d0e12));

        const auto mode = currentMode();
        if (mode == mseg::Mode::Loop || isSustainMode (mode))
        {
            const float a = mode == mseg::Mode::Loop ? 0.0f : juce::jmin (shape.loopStart, len);
            const float b = mode == mseg::Mode::Loop ? len : juce::jmin (shape.loopEnd, len);
            g.setColour (col.withAlpha (0.10f));
            g.fillRect (toX (a), top(), toX (b) - toX (a), plotH());

            g.setColour (col.withAlpha (0.8f));
            g.fillRect (toX (a), 2.0f, toX (b) - toX (a), top() - 6.0f);
            g.setColour (juce::Colours::black);
            g.setFont (juce::Font (juce::FontOptions (10.0f, juce::Font::bold)));
            g.drawText (shape.pingPong ? "PING-PONG  < >" : "FORWARD  >>",
                        juce::Rectangle<float> (toX (a), 1.0f, toX (b) - toX (a), top() - 5.0f), juce::Justification::centred);
            if (isSustainMode (mode))
            {
                g.setColour (juce::Colours::white);
                g.fillRect (toX (a) - 2.0f, 0.0f, 4.0f, top() - 2.0f);
                g.fillRect (toX (b) - 2.0f, 0.0f, 4.0f, top() - 2.0f);
            }
        }

        if (selB - selA > 0.01f)
        {
            g.setColour (juce::Colours::white.withAlpha (0.10f));
            g.fillRect (toX (selA), top(), toX (selB) - toX (selA), plotH());
        }

        const int div = divisions();
        for (int i = 0; i <= (int) len * div; ++i)
        {
            const bool barLine = i % div == 0;
            g.setColour (juce::Colours::white.withAlpha (barLine ? 0.28f : i % juce::jmax (1, div / 4) == 0 ? 0.11f : 0.05f));
            g.drawVerticalLine (juce::roundToInt (juce::jmin (toX ((float) i / (float) div), w - 1.0f)), top(), top() + plotH());
        }
        for (int i = 0; i <= 4; ++i)
        {
            g.setColour (juce::Colours::white.withAlpha (bipolar() && i == 2 ? 0.40f : 0.09f));
            g.drawHorizontalLine (juce::roundToInt (toY ((float) i * 0.25f)), 0.0f, w);
        }

        juce::Path path;
        path.startNewSubPath (toX (0.0f), toY (mseg::evaluate (shape, 0.0f)));
        const int pixels = getWidth();
        int node = 1;
        for (int px = 1; px <= pixels; ++px)
        {
            const float x = (float) px / (float) pixels * len;
            // pasa por cada nodo para que los saltos queden verticales
            while (node < shape.count && shape.nodes[(size_t) node].x <= juce::jmin (x, len))
            {
                path.lineTo (toX (shape.nodes[(size_t) node].x), toY (shape.nodes[(size_t) node].y));
                ++node;
            }
            path.lineTo (toX (x), toY (mseg::evaluate (shape, x)));
        }

        juce::Path fill (path);
        const float baseline = toY (bipolar() ? 0.5f : 0.0f);
        fill.lineTo (toX (len), baseline);
        fill.lineTo (toX (0.0f), baseline);
        fill.closeSubPath();
        g.setColour (col.withAlpha (0.16f));
        g.fillPath (fill);
        g.setColour (col);
        g.strokePath (path, juce::PathStrokeType (2.2f));

        for (int i = 0; i < shape.count; ++i)
        {
            const auto n = shape.nodes[(size_t) i];
            if (n.x > len + 0.001f)
                break;

            g.setColour (i == selected ? juce::Colours::white : col);
            g.fillEllipse (toX (n.x) - 5.0f, toY (n.y) - 5.0f, 10.0f, 10.0f);

            // tirador de curvatura en el centro del tramo
            if (hasHandle (shape, i))
            {
                const float mid = 0.5f * (n.x + shape.nodes[(size_t) i + 1].x);
                g.setColour (col.withAlpha (0.9f));
                g.drawEllipse (toX (mid) - 4.0f, toY (mseg::evaluate (shape, mid)) - 4.0f, 8.0f, 8.0f, 1.4f);
            }
        }

        const float play = engine.getPlayPosition (index);
        if (play >= 0.0f)
        {
            const float x = juce::jmin (play, len);
            g.setColour (juce::Colours::white.withAlpha (0.6f));
            g.drawVerticalLine (juce::roundToInt (juce::jmin (toX (x), w - 1.0f)), top(), top() + plotH());
            g.fillEllipse (toX (x) - 4.0f, toY (mseg::evaluate (shape, x)) - 4.0f, 8.0f, 8.0f);
        }
    }

    // ---- Raton ----
    void mouseDown (const juce::MouseEvent& e) override
    {
        const auto shape = engine.getShape (index);
        drag = Drag::none;
        undoPushed = false;

        if (e.position.y < top())
        {
            if (isSustainMode (currentMode()))
                drag = std::abs (e.position.x - toX (shape.loopStart)) < std::abs (e.position.x - toX (shape.loopEnd))
                           ? Drag::loopStart : Drag::loopEnd;
            return;
        }

        if (e.mods.isRightButtonDown())
            return;

        if (bars)
        {
            pushUndo();
            drag = Drag::bar;
            lastBar = barAt (e);
            paintBars (lastBar, lastBar, toValue (e.position.y));
            return;
        }

        selected = nodeAt (shape, e.position);
        if (selected >= 0)
        {
            drag = Drag::node;
            showNode (shape.nodes[(size_t) selected]);
        }
        else if ((segment = handleAt (shape, e.position)) >= 0)
        {
            drag = Drag::curve;
            startCurve = shape.nodes[(size_t) segment].curve;
        }
        else
        {
            drag = Drag::select;
            anchor = snapX (toSteps (e.position.x));
            selA = selB = 0.0f;
        }
        repaint();
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (drag == Drag::none)
            return;

        if (drag == Drag::bar)
        {
            const int bar = barAt (e);
            paintBars (juce::jmin (lastBar, bar), juce::jmax (lastBar, bar), toValue (e.position.y));
            lastBar = bar;
            return;
        }

        if (drag == Drag::select)
        {
            const float x = snapX (toSteps (e.position.x));
            selA = juce::jmin (anchor, x);
            selB = juce::jmax (anchor, x);
            repaint();
            return;
        }

        if (! undoPushed)
        {
            pushUndo();
            undoPushed = true;
        }

        auto s = engine.getShape (index);

        if (drag == Drag::node && selected >= 0)
        {
            auto& n = s.nodes[(size_t) selected];
            if (selected > 0)
            {
                const float low = s.nodes[(size_t) selected - 1].x;
                const float high = selected + 1 < s.count ? s.nodes[(size_t) selected + 1].x : length();
                // el nodo final se queda al final: su altura es el valor que se mantiene
                const bool endNode = selected == s.count - 1 && n.x >= length() - 0.001f;
                if (! endNode)
                    n.x = juce::jlimit (low, juce::jmax (low, high), snapX (toSteps (e.position.x)));
            }
            n.y = toValue (e.position.y);
            showNode (n);
        }
        else if (drag == Drag::curve)
        {
            auto& n = s.nodes[(size_t) segment];
            const bool rising = s.nodes[(size_t) segment + 1].y >= n.y;
            // arrastrar hacia arriba abomba el tramo hacia arriba
            const float delta = (float) e.getDistanceFromDragStartY() / 120.0f;
            n.curve = juce::jlimit (-1.0f, 1.0f, startCurve + (rising ? delta : -delta));
            setTime ("CURVE " + juce::String (juce::roundToInt (n.curve * 100.0f)) + " %");
        }
        else if (drag == Drag::loopStart)
            s.loopStart = juce::jlimit (0.0f, juce::jmax (0.0f, s.loopEnd - 0.0625f), snapX (toSteps (e.position.x)));
        else if (drag == Drag::loopEnd)
            s.loopEnd = juce::jlimit (s.loopStart + 0.0625f, juce::jmax (s.loopStart + 0.0625f, length()), snapX (toSteps (e.position.x)));

        engine.setShape (index, s);
        repaint();
    }

    void mouseUp (const juce::MouseEvent&) override { drag = Drag::none; }

    // Doble clic izquierdo crea un nodo; doble clic derecho lo borra
    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        auto s = engine.getShape (index);

        if (e.position.y < top())
        {
            // doble clic en la zona de loop: forward <-> ping-pong
            if (currentMode() == mseg::Mode::Loop || isSustainMode (currentMode()))
            {
                pushUndo();
                s.pingPong = ! s.pingPong;
                engine.setShape (index, s);
                repaint();
            }
            drag = Drag::none;
            return;
        }

        if (bars)
            return;

        const int hit = nodeAt (s, e.position);

        if (e.mods.isRightButtonDown())
        {
            if (hit > 0 && s.count > 2)
            {
                pushUndo();
                for (int i = hit; i + 1 < s.count; ++i)
                    s.nodes[(size_t) i] = s.nodes[(size_t) i + 1];
                --s.count;
                selected = -1;
                engine.setShape (index, s);
            }
        }
        else if (hit < 0 && s.count < mseg::kMaxNodes)
        {
            pushUndo();
            const float x = juce::jlimit (0.0f, length(), snapX (toSteps (e.position.x)));
            int at = s.count;
            while (at > 1 && s.nodes[(size_t) at - 1].x > x)
                --at;
            for (int i = s.count; i > at; --i)
                s.nodes[(size_t) i] = s.nodes[(size_t) i - 1];
            s.nodes[(size_t) at] = { x, toValue (e.position.y), 0.0f };
            ++s.count;
            selected = at;
            engine.setShape (index, s);
            showNode (s.nodes[(size_t) at]);
        }
        drag = Drag::none;
        repaint();
    }

private:
    enum class Drag { none, node, curve, select, loopStart, loopEnd, bar };

    static bool isSustainMode (mseg::Mode m) { return m == mseg::Mode::SustainLoop || m == mseg::Mode::SustainLoopRelease; }

    int barAt (const juce::MouseEvent& e) const
    {
        return juce::jlimit (0, (int) length() * divisions() - 1, (int) (toSteps (e.position.x) * (float) divisions()));
    }

    // Modo barras: cada paso es un bloque plano
    void paintBars (int first, int last, float value)
    {
        auto s = engine.getShape (index);
        for (int step = first; step <= last; ++step)
            MsegUI::splice (s, (float) step / (float) divisions(), (float) (step + 1) / (float) divisions(), { { 0.0f, value, 0.0f }, { 1.0f, value, 0.0f } });
        engine.setShape (index, s);
        setTime ("STEP " + juce::String (last + 1) + "  |  "
                 + juce::String (juce::roundToInt ((bipolar() ? value * 2.0f - 1.0f : value) * 100.0f)) + " %");
        repaint();
    }

    static MsegUI::Nodes& clipboard()
    {
        static MsegUI::Nodes nodes;   // compartido por las 6 MSEG
        return nodes;
    }

    void edit (const std::function<void (mseg::Shape&)>& change)
    {
        pushUndo();
        auto s = engine.getShape (index);
        change (s);
        engine.setShape (index, s);
        selected = -1;
        repaint();
    }

    float param (const char* suffix) const { return apvts.getRawParameterValue (MsegParams::id (index, suffix))->load(); }
    float length() const { return juce::jmax (1.0f, param ("_length")); }
    bool bipolar() const { return param ("_bipolar") > 0.5f; }
    mseg::Mode currentMode() const { return (mseg::Mode) juce::jlimit (0, 4, (int) param ("_mode")); }

    float from() const { return selB - selA > 0.01f ? juce::jmin (selA, length()) : 0.0f; }
    float to() const { return selB - selA > 0.01f ? juce::jmin (selB, length()) : length(); }

    float top() const { return 16.0f; }
    float plotH() const { return (float) getHeight() - top() - 6.0f; }
    float toX (float steps) const { return steps / length() * (float) getWidth(); }
    float toY (float v) const { return top() + (1.0f - v) * plotH(); }
    float toSteps (float x) const { return juce::jlimit (0.0f, length(), x / (float) getWidth() * length()); }
    float toValue (float y) const { return juce::jlimit (0.0f, 1.0f, 1.0f - (y - top()) / plotH()); }
    // Divisiones de rejilla por compas: mas finas cuanto mas corta es la curva
    int divisions() const
    {
        const float len = length();
        return len <= 2.0f ? 16 : len <= 4.0f ? 8 : len <= 8.0f ? 4 : len <= 16.0f ? 2 : 1;
    }
    float snapX (float x) const { return snap ? std::round (x * (float) divisions()) / (float) divisions() : x; }

    bool hasHandle (const mseg::Shape& s, int i) const
    {
        return i + 1 < s.count && s.nodes[(size_t) i + 1].x <= length() + 0.001f
               && toX (s.nodes[(size_t) i + 1].x) - toX (s.nodes[(size_t) i].x) > 18.0f
               && std::abs (s.nodes[(size_t) i + 1].y - s.nodes[(size_t) i].y) > 0.01f;
    }

    int nodeAt (const mseg::Shape& s, juce::Point<float> p) const
    {
        for (int i = s.count; --i >= 0;)
            if (s.nodes[(size_t) i].x <= length() + 0.001f
                && p.getDistanceFrom ({ toX (s.nodes[(size_t) i].x), toY (s.nodes[(size_t) i].y) }) < 9.0f)
                return i;
        return -1;
    }

    int handleAt (const mseg::Shape& s, juce::Point<float> p) const
    {
        for (int i = 0; i + 1 < s.count; ++i)
        {
            if (! hasHandle (s, i))
                continue;
            const float mid = 0.5f * (s.nodes[(size_t) i].x + s.nodes[(size_t) i + 1].x);
            if (p.getDistanceFrom ({ toX (mid), toY (mseg::evaluate (s, mid)) }) < 10.0f)
                return i;
        }
        return -1;
    }

    // Visor TIME: posicion (pasos y tiempo) y porcentaje del nodo
    void showNode (const mseg::Node& n)
    {
        const bool sync = param ("_sync") > 0.5f;
        const double beats = mseg::cycleBeats (param ("_rate"), (int) param ("_timing"), sync);
        const double seconds = (double) n.x * beats * 60.0 / (sync ? (double) engine.getBpm() : 120.0);
        const float percent = (bipolar() ? n.y * 2.0f - 1.0f : n.y) * 100.0f;

        setTime ("TIME  bar " + juce::String (n.x, 2) + "  |  "
                 + (seconds < 1.0 ? juce::String (juce::roundToInt (seconds * 1000.0)) + " ms" : juce::String (seconds, 2) + " s")
                 + "  |  " + juce::String (juce::roundToInt (percent)) + " %");
    }

    void setTime (const juce::String& text)
    {
        timeText = text;
        if (onTimeChanged)
            onTimeChanged();
    }

    void timerCallback() override
    {
        if (isShowing())
            repaint();
    }

    juce::AudioProcessorValueTreeState& apvts;
    MsegEngine& engine;
    std::array<std::vector<mseg::Shape>, mseg::kNumMsegs> history;
    int index = 0, selected = -1, segment = -1;
    float selA = 0.0f, selB = 0.0f, anchor = 0.0f, startCurve = 0.0f;
    bool undoPushed = false;
    int lastBar = 0;
    Drag drag = Drag::none;
};

// Lista de parametros que admiten los destinos extra, agrupados por seccion
struct MsegTargetList
{
    explicit MsegTargetList (juce::AudioProcessorValueTreeState& apvts)
    {
        static const char* const oscNames[] = { "VA", "WT", "FM", "GRA", "SP", "FRK", "KLD" };

        for (auto* base : apvts.processor.getParameters())
        {
            auto* p = dynamic_cast<juce::RangedAudioParameter*> (base);
            const bool isFloat = dynamic_cast<juce::AudioParameterFloat*> (base) != nullptr;
            const bool isTuning = p != nullptr && dynamic_cast<juce::AudioParameterInt*> (base) != nullptr
                                  && (p->paramID.endsWith ("oct") || p->paramID.endsWith ("semi") || p->paramID.endsWith ("coarse"));
            if (p == nullptr || ! (isFloat || isTuning))
                continue;

            const auto id = p->paramID;
            if (id.startsWith ("mseg") || id.startsWith ("fxseq") || id.startsWith ("stutter_lvl"))
                continue;

            juce::String group ("General");
            for (int e = 0; e < kNumEffects; ++e)
                if (EffectParams::getParameterIds ((EffectId) e).contains (id))
                    group = "FX " + juce::String (EffectInfo::getName ((EffectId) e));
            for (int l = 0; l < diffrakt::kNumLayers; ++l)
                for (int o = 0; o < diffrakt::kNumOscKinds; ++o)
                    if (id.startsWith (diffrakt::unitPrefix (l, o)))
                        group = "Layer " + juce::String (l + 1) + " - " + oscNames[juce::jmin (o, 6)];
            if (id.startsWith ("noise_"))
                group = "Noise";
            if (id.startsWith ("smp_"))
                group = "Sampler";
            if (id.startsWith ("lfo"))
                group = "LFO";

            ids.add (id);
            names.add (p->getName (60));
            groups.add (group);
        }
    }

    void fill (juce::ComboBox& box) const
    {
        juce::StringArray order (groups);
        order.removeDuplicates (false);

        for (const auto& group : order)
        {
            juce::PopupMenu sub;
            for (int i = 0; i < ids.size(); ++i)
                if (groups[i] == group)
                    sub.addItem (i + 1, names[i]);
            box.getRootMenu()->addSubMenu (group, sub);
        }
        box.getRootMenu()->addItem (kNone, "(none)");
    }

    static constexpr int kNone = 100000;
    juce::StringArray ids, names, groups;
};

// Controles de una MSEG (una instancia por cada una)
class MsegControls final : public juce::Component
{
public:
    MsegControls (juce::AudioProcessorValueTreeState& apvts, MsegEngine& engine, const MsegTargetList& list, int m)
    {
        const auto accent = MsegUI::colour (m);

        for (int k = 0; k < MsegEngine::kExtra; ++k)
        {
            auto& box = extraBox[k];
            list.fill (box);
            box.setTextWhenNothingSelected ("+ DEST " + juce::String (k + 2));
            const int current = list.ids.indexOf (engine.getTarget (m, k));
            if (current >= 0)
                box.setSelectedId (current + 1, juce::dontSendNotification);
            box.onChange = [&box, &engine, &list, m, k]
            {
                const int chosen = box.getSelectedId();
                if (chosen == MsegTargetList::kNone)
                {
                    engine.setTarget (m, k, {});
                    box.setSelectedId (0, juce::dontSendNotification);
                }
                else if (chosen > 0)
                    engine.setTarget (m, k, list.ids[chosen - 1]);
            };
            addAndMakeVisible (box);

            auto& slider = extraAmount[k];
            slider.setSliderStyle (juce::Slider::LinearBar);
            slider.setRange (-1.0, 1.0, 0.01);
            slider.setValue (engine.getTargetAmount (m, k), juce::dontSendNotification);
            slider.setDoubleClickReturnValue (true, 0.0);
            slider.setColour (juce::Slider::trackColourId, accent.withAlpha (0.55f));
            slider.textFromValueFunction = [] (double v) { return juce::String (juce::roundToInt (v * 100.0)) + " %"; };
            slider.updateText();
            slider.onValueChange = [&slider, &engine, m, k] { engine.setTargetAmount (m, k, (float) slider.getValue()); };
            addAndMakeVisible (slider);
        }

        setupToggle (apvts, poly, polyA, MsegParams::id (m, "_poly"), accent);
        setupToggle (apvts, polarity, polarityA, MsegParams::id (m, "_bipolar"), accent);
        setupToggle (apvts, sync, syncA, MsegParams::id (m, "_sync"), accent);
        sync.setButtonText ("SYNC");
        poly.onStateChange = [this] { poly.setButtonText (poly.getToggleState() ? "POLY" : "MONO"); };
        polarity.onStateChange = [this] { polarity.setButtonText (polarity.getToggleState() ? "BIPOLAR" : "UNIPOLAR"); };
        poly.onStateChange();
        polarity.onStateChange();

        setupBox (apvts, mode, modeA, MsegParams::id (m, "_mode"));
        setupBox (apvts, timing, timingA, MsegParams::id (m, "_timing"));
        setupBox (apvts, dest, destA, MsegParams::id (m, "_dest"));
        destLabel.setText ("DEST 1", juce::dontSendNotification);
        addAndMakeVisible (destLabel);

        length.setup (*this, apvts, "LENGTH", MsegParams::id (m, "_length").toRawUTF8(), accent, FxUI::Display::Integer);
        rate.setup   (*this, apvts, "RATE",   MsegParams::id (m, "_rate").toRawUTF8(),   accent, FxUI::Display::Bipolar);
        vel.setup    (*this, apvts, "VEL",    MsegParams::id (m, "_vel").toRawUTF8(),    accent, FxUI::Display::Unipolar);
        ktrk.setup   (*this, apvts, "KTRK",   MsegParams::id (m, "_ktrk").toRawUTF8(),   accent, FxUI::Display::Unipolar);
        amtBar.setSliderStyle (juce::Slider::LinearBar);
        amtBar.setColour (juce::Slider::trackColourId, accent.withAlpha (0.55f));
        addAndMakeVisible (amtBar);
        amtA = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, MsegParams::id (m, "_amt"), amtBar);
        amtBar.textFromValueFunction = [] (double v) { return "AMOUNT " + juce::String (juce::roundToInt (v * 100.0)) + " %"; };
        amtBar.updateText();

        // RATE muestra la figura (con SYNC) o la duracion de un paso (libre)
        rate.slider.textFromValueFunction = [this] (double v)
        {
            if (sync.getToggleState())
                return MsegParams::getRateNames()[juce::roundToInt (mseg::rateIndex ((float) v))];
            const double ms = mseg::cycleBeats ((float) v, 0, false) * 500.0;
            return ms < 1000.0 ? juce::String (juce::roundToInt (ms)) + " ms" : juce::String (ms / 1000.0, 2) + " s";
        };
        rate.slider.valueFromTextFunction = [this] (const juce::String&) { return rate.slider.getValue(); };
        sync.onClick = [this]
        {
            rate.slider.updateText();
            ktrk.setActive (! sync.getToggleState());
        };
        rate.slider.updateText();
        ktrk.setActive (! sync.getToggleState());
    }

    // Coordenadas de la pagina (1000 x 478)
    void resized() override
    {
        const float s = (float) getWidth() / 1000.0f;
        auto S = [s] (int v) { return juce::roundToInt ((float) v * s); };

        poly.setBounds     (S (20),  S (42), S (70), S (26));
        polarity.setBounds (S (96),  S (42), S (90), S (26));
        mode.setBounds     (S (192), S (42), S (140), S (26));
        sync.setBounds     (S (338), S (42), S (60), S (26));
        timing.setBounds   (S (404), S (42), S (100), S (26));
        destLabel.setBounds (S (510), S (42), S (48), S (26));
        dest.setBounds     (S (560), S (42), S (140), S (26));
        amtBar.setBounds   (S (708), S (42), S (170), S (26));

        length.place (20,  386, 90, 66, s);
        rate.place   (125, 386, 90, 66, s);
        vel.place    (230, 386, 90, 66, s);
        ktrk.place   (335, 386, 90, 66, s);

        for (int k = 0; k < MsegEngine::kExtra; ++k)
        {
            extraBox[k].setBounds    (S (570), S (390 + k * 29), S (250), S (24));
            extraAmount[k].setBounds (S (830), S (390 + k * 29), S (150), S (24));
        }
    }

private:
    void setupToggle (juce::AudioProcessorValueTreeState& apvts, juce::TextButton& b,
                      std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>& a,
                      const juce::String& id, juce::Colour accent)
    {
        b.setClickingTogglesState (true);
        b.setColour (juce::TextButton::buttonOnColourId, accent.withMultipliedBrightness (0.75f));
        addAndMakeVisible (b);
        a = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, id, b);
    }

    void setupBox (juce::AudioProcessorValueTreeState& apvts, juce::ComboBox& box,
                   std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>& a, const juce::String& id)
    {
        if (auto* p = dynamic_cast<juce::AudioParameterChoice*> (apvts.getParameter (id)))
            box.addItemList (p->choices, 1);
        addAndMakeVisible (box);
        a = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, id, box);
    }

    juce::ComboBox extraBox[MsegEngine::kExtra];
    juce::Slider extraAmount[MsegEngine::kExtra];
    juce::TextButton poly, polarity, sync;
    juce::ComboBox mode, timing, dest;
    juce::Label destLabel;
    FxUI::Knob length, rate, vel, ktrk;
    juce::Slider amtBar;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> amtA;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> polyA, polarityA, syncA;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> modeA, timingA, destA;
};

// Pagina MSEGs (espacio de diseno 1000 x 478)
class MsegPage final : public juce::Component
{
public:
    MsegPage (juce::AudioProcessorValueTreeState& state, MsegEngine& engineToUse)
        : apvts (state), engine (engineToUse), graph (state, engineToUse), targets (state)
    {
        for (int m = 0; m < mseg::kNumMsegs; ++m)
        {
            tabs[m].setButtonText ("MSEG " + juce::String (m + 1));
            tabs[m].setColour (juce::TextButton::textColourOffId, MsegUI::colour (m));
            tabs[m].setColour (juce::TextButton::textColourOnId, juce::Colours::black);
            tabs[m].setColour (juce::TextButton::buttonOnColourId, MsegUI::colour (m));
            tabs[m].onClick = [this, m] { select (m); };
            addAndMakeVisible (tabs[m]);

            controls[m] = std::make_unique<MsegControls> (apvts, engine, targets, m);
            addChildComponent (*controls[m]);
        }

        addAndMakeVisible (graph);
        graph.onTimeChanged = [this] { timeLabel.setText (graph.timeText, juce::dontSendNotification); };
        timeLabel.setJustificationType (juce::Justification::centredRight);
        addAndMakeVisible (timeLabel);

        button (presetBtn, "PRESET", [this] { showPresetMenu(); });
        button (copyBtn, "COPY", [this] { graph.copy(); });
        button (pasteBtn, "PASTE", [this] { graph.paste(); });
        button (invertBtn, "INVERT", [this] { graph.invert(); });
        button (reverseBtn, "REVERSE", [this] { graph.reverse(); });
        button (clearBtn, "CLEAR", [this] { graph.clear(); });
        button (undoBtn, "UNDO", [this] { graph.undo(); });
        button (snapBtn, "SNAP", [this] { graph.snap = snapBtn.getToggleState(); });
        button (barsBtn, "BARS", [this] { graph.bars = barsBtn.getToggleState(); });
        barsBtn.setClickingTogglesState (true);
        snapBtn.setClickingTogglesState (true);
        snapBtn.setToggleState (true, juce::dontSendNotification);

        // los controles van encima de la pagina pero no deben tapar los clics del resto
        for (auto& c : controls)
            c->setInterceptsMouseClicks (false, true);

        select (0);
    }

    void resized() override
    {
        const float s = (float) getWidth() / 1000.0f;
        auto S = [s] (int v) { return juce::roundToInt ((float) v * s); };

        for (int m = 0; m < mseg::kNumMsegs; ++m)
        {
            tabs[m].setBounds (S (20 + m * 82), S (8), S (76), S (26));
            controls[m]->setBounds (getLocalBounds());
        }
        presetBtn.setBounds (S (890), S (42), S (90), S (26));
        graph.setBounds (S (20), S (76), S (960), S (274));

        juce::TextButton* tools[] = { &copyBtn, &pasteBtn, &invertBtn, &reverseBtn, &clearBtn, &undoBtn, &snapBtn, &barsBtn };
        for (int i = 0; i < 8; ++i)
            tools[i]->setBounds (S (20 + i * 76), S (356), S (70), S (24));
        timeLabel.setFont (juce::Font (juce::FontOptions (13.0f * s, juce::Font::bold)));
        timeLabel.setBounds (S (630), S (356), S (350), S (24));
    }

private:
    void button (juce::TextButton& b, const juce::String& text, std::function<void()> action)
    {
        b.setButtonText (text);
        b.onClick = std::move (action);
        addAndMakeVisible (b);
    }

    void select (int m)
    {
        current = m;
        for (int i = 0; i < mseg::kNumMsegs; ++i)
        {
            controls[i]->setVisible (i == m);
            tabs[i].setToggleState (i == m, juce::dontSendNotification);
        }
        for (auto* b : { &snapBtn, &barsBtn })
        {
            b->setColour (juce::TextButton::buttonOnColourId, MsegUI::colour (m));
            b->setColour (juce::TextButton::textColourOnId, juce::Colours::black);
        }
        graph.setIndex (m);
    }

    // ---- Presets: Mis Documentos / DIFFRAKT / MSEG ----
    static juce::File folder()
    {
        auto f = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("DIFFRAKT/MSEG");
        f.createDirectory();
        return f;
    }

    void showPresetMenu()
    {
        auto files = folder().findChildFiles (juce::File::findFiles, false, "*.mseg");
        files.sort();

        juce::PopupMenu menu;
        menu.addItem (1, "Save...");
        menu.addItem (2, "Load...");
        menu.addSeparator();
        for (int i = 0; i < files.size(); ++i)
            menu.addItem (100 + i, files[i].getFileNameWithoutExtension());
        menu.addSeparator();
        juce::PopupMenu shapes;
        shapes.addItem (10, "ADSR");
        shapes.addItem (11, "Ramp");
        shapes.addItem (12, "Triangle");
        shapes.addItem (13, "Trance gate");
        menu.addSubMenu ("Shapes", shapes);
        menu.addItem (3, "Import WAV (whole curve / selection)...");
        menu.addItem (4, "Import WAV (loop zone)...");

        juce::Component::SafePointer<MsegPage> safe (this);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (presetBtn), [safe, files] (int result)
        {
            if (safe == nullptr || result == 0)
                return;
            if (result == 3 || result == 4)
                safe->chooseWave (result == 4);
            else if (result == 1 || result == 2)
                safe->chooseFile (result == 1);
            else if (result >= 100 && result - 100 < files.size())
                safe->loadPreset (files[result - 100]);
            else if (result >= 10 && result < 14)
                safe->graph.applyFactory (result - 10);
        });
    }

    void chooseFile (bool saving)
    {
        chooser = std::make_unique<juce::FileChooser> (saving ? "Save MSEG" : "Load MSEG", folder(), "*.mseg");
        const int flags = juce::FileBrowserComponent::canSelectFiles
                        | (saving ? juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting
                                  : juce::FileBrowserComponent::openMode);

        chooser->launchAsync (flags, [this, saving] (const juce::FileChooser& fc)
        {
            const auto file = fc.getResult();
            if (file == juce::File())
                return;
            if (saving)
                savePreset (file.withFileExtension ("mseg"));
            else
                loadPreset (file);
        });
    }

    void chooseWave (bool loopZone)
    {
        chooser = std::make_unique<juce::FileChooser> ("Import single-cycle WAV", folder(), "*.wav");
        chooser->launchAsync (juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::openMode,
                              [this, loopZone] (const juce::FileChooser& fc)
        {
            const auto file = fc.getResult();
            if (file != juce::File())
                graph.importWave (file, loopZone);
        });
    }

    static juce::StringArray presetSettings()
    {
        return { "_poly", "_bipolar", "_mode", "_length", "_rate", "_timing", "_sync", "_vel", "_ktrk" };
    }

    void savePreset (const juce::File& file)
    {
        juce::XmlElement xml ("MSEG");
        xml.setAttribute ("shape", MsegEngine::toString (engine.getShape (current)));
        for (const auto& suffix : presetSettings())
            if (auto* p = apvts.getParameter (MsegParams::id (current, suffix.toRawUTF8())))
                xml.setAttribute (suffix, (double) p->getValue());
        xml.writeTo (file);
    }

    void loadPreset (const juce::File& file)
    {
        const auto xml = juce::parseXML (file);
        mseg::Shape shape;
        if (xml == nullptr || ! xml->hasTagName ("MSEG") || ! MsegEngine::fromString (xml->getStringAttribute ("shape"), shape))
            return;

        graph.pushUndo();

        for (const auto& suffix : presetSettings())
            if (xml->hasAttribute (suffix))
                if (auto* p = apvts.getParameter (MsegParams::id (current, suffix.toRawUTF8())))
                {
                    p->beginChangeGesture();
                    p->setValueNotifyingHost ((float) xml->getDoubleAttribute (suffix));
                    p->endChangeGesture();
                }
        engine.setShape (current, shape);
        graph.repaint();
    }

    juce::AudioProcessorValueTreeState& apvts;
    MsegEngine& engine;
    MsegGraph graph;
    MsegTargetList targets;
    juce::TextButton tabs[mseg::kNumMsegs], presetBtn, copyBtn, pasteBtn, invertBtn, reverseBtn, clearBtn, undoBtn, snapBtn, barsBtn;
    std::unique_ptr<MsegControls> controls[mseg::kNumMsegs];
    juce::Label timeLabel;
    std::unique_ptr<juce::FileChooser> chooser;
    int current = 0;
};
