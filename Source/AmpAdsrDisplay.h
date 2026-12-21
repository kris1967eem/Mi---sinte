#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <cmath>

class AmpAdsrDisplay final : public juce::Component, private juce::Timer
{
public:
    explicit AmpAdsrDisplay (juce::AudioProcessorValueTreeState& state)
        : apvts (state)
    {
        setUnitPrefix ("a_va_", juce::Colour (0xfff5842a));
        startTimerHz (30);
    }

    void setUnitPrefix (const juce::String& prefix, juce::Colour col)
    {
        setParamIds (prefix + "attack", prefix + "decay", prefix + "sustain", prefix + "release", col);
    }

    void setParamIds (const juce::String& att, const juce::String& dec,
                      const juce::String& sus, const juce::String& rel, juce::Colour col)
    {
        attId = att; decId = dec; susId = sus; relId = rel;
        accent = col;
        attRaw = apvts.getRawParameterValue (attId);
        decRaw = apvts.getRawParameterValue (decId);
        susRaw = apvts.getRawParameterValue (susId);
        relRaw = apvts.getRawParameterValue (relId);
        lastA = lastD = lastS = lastR = -1.0f;
        repaint();
    }

    void setAccentColour (juce::Colour col)
    {
        if (accent != col) { accent = col; repaint(); }
    }

    void paint (juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat().reduced (1.0f);
        juce::ColourGradient bg (juce::Colour (0xff191b1f), bounds.getX(), bounds.getY(),
                                 juce::Colour (0xff121417), bounds.getX(), bounds.getBottom(), false);
        g.setGradientFill (bg);
        g.fillRoundedRectangle (bounds, 6.0f);
        g.setColour (juce::Colour (0xff2c313c));
        g.drawRoundedRectangle (bounds, 6.0f, 1.1f);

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
        const auto area = bounds.reduced (10.0f, 12.0f).withTrimmedBottom (10.0f);
        if (area.getWidth() <= 10.0f || area.getHeight() <= 10.0f) return;

        const float aNorm = getNorm (attId);
        const float dNorm = getNorm (decId);
        const float sNorm = getNorm (susId);
        const float rNorm = getNorm (relId);

        const float w = area.getWidth();
        const float h = area.getHeight();
        const float x0 = area.getX();
        const float yBot = area.getBottom();
        const float yTop = area.getY();

        const float xA = (aNorm <= 0.005f) ? x0 : (x0 + w * (0.28f * aNorm));
        const float xD = (dNorm <= 0.005f) ? xA : (xA + w * (0.04f + 0.30f * dNorm));
        const float yS = yBot - h * sNorm;
        const float xS = xD + w * 0.24f;
        const float xR = (rNorm <= 0.005f) ? xS : juce::jmin (area.getRight(), xS + w * (0.04f + 0.30f * rNorm));

        pA = { xA, yTop };
        pD = { xD, yS };
        pR = { xR, yBot };

        const float cDecY = yS + (yTop - yS) * (0.5f - decayCurve * 0.45f);
        const float cRelY = yBot + (yS - yBot) * (0.5f - releaseCurve * 0.45f);
        pSegDec = { 0.5f * (xA + xD), cDecY };
        pSegRel = { 0.5f * (xS + xR), cRelY };

        juce::Path curve;
        curve.startNewSubPath (x0, yBot);
        curve.lineTo (xA, yTop);

        if (xD - xA <= 0.5f) curve.lineTo (xD, yS);
        else                 curve.quadraticTo (xA + (xD - xA) * 0.42f, cDecY, xD, yS);

        curve.lineTo (xS, yS);

        if (xR - xS <= 0.5f || sNorm <= 0.005f) curve.lineTo (xR, yBot);
        else                                    curve.quadraticTo (xS + (xR - xS) * 0.42f, cRelY, xR, yBot);

        juce::Path fill (curve);
        fill.lineTo (xR, yBot);
        fill.lineTo (x0, yBot);
        fill.closeSubPath();

        juce::ColourGradient grad (accent.withAlpha (0.34f), 0.0f, yTop,
                                   accent.withAlpha (0.00f), 0.0f, yBot, false);
        g.setGradientFill (grad);
        g.fillPath (fill);

        g.setColour (accent.withAlpha (0.16f));
        g.strokePath (curve, juce::PathStrokeType (6.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setColour (accent.withAlpha (0.32f));
        g.strokePath (curve, juce::PathStrokeType (3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setColour (accent.brighter (0.35f));
        g.strokePath (curve, juce::PathStrokeType (1.65f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        if (dragMode >= 0 && dragMode <= 2)
        {
            const auto targetPt = (dragMode == 0) ? pA : (dragMode == 1 ? pD : pR);
            g.setColour (accent.withAlpha (0.25f));
            g.drawVerticalLine (juce::roundToInt (targetPt.x), yTop, yBot);
            g.drawHorizontalLine (juce::roundToInt (targetPt.y), x0, area.getRight());
        }

        const juce::Point<float> pts[3] = { pA, pD, pR };
        for (int i = 0; i < 3; ++i)
        {
            const bool active = (dragMode == i);
            const float rad = active ? 5.2f : 4.0f;
            g.setColour (accent.withAlpha (0.35f));
            g.fillEllipse (pts[i].x - rad * 1.7f, pts[i].y - rad * 1.7f, rad * 3.4f, rad * 3.4f);
            g.setColour (juce::Colour (0xff12151c));
            g.fillEllipse (pts[i].x - rad, pts[i].y - rad, rad * 2.0f, rad * 2.0f);
            g.setColour (active ? juce::Colours::white : accent.brighter (0.35f));
            g.drawEllipse (pts[i].x - rad, pts[i].y - rad, rad * 2.0f, rad * 2.0f, 1.6f);
        }

        g.setFont (juce::Font (juce::FontOptions (9.2f, juce::Font::bold)));
        g.setColour (juce::Colours::white.withAlpha (0.72f));
        const auto infoRect = bounds.toNearestInt().removeFromBottom (13).reduced (8, 0);
        const auto txt = "A " + formatTime (attRaw)
                       + "   D " + formatTime (decRaw)
                       + "   S " + juce::String (juce::roundToInt (sNorm * 100.0f)) + "%"
                       + "   R " + formatTime (relRaw);
        g.drawText (txt, infoRect, juce::Justification::centred, false);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        const juce::Point<float> pts[3] = { pA, pD, pR };
        float best = 14.0f;
        dragMode = -1;
        for (int i = 0; i < 3; ++i)
        {
            const float d = e.position.getDistanceFrom (pts[i]);
            if (d < best) { best = d; dragMode = i; }
        }
        if (dragMode < 0)
        {
            if (e.position.getDistanceFrom (pSegDec) < 18.0f && (pD.x - pA.x) > 4.0f) { dragMode = 3; dragStartY = e.position.y; dragStartCurve = decayCurve; }
            else if (e.position.getDistanceFrom (pSegRel) < 18.0f && (pR.x - pD.x - getWidth() * 0.2f) > 4.0f) { dragMode = 4; dragStartY = e.position.y; dragStartCurve = releaseCurve; }
        }
        if (dragMode == 0) beginParam (attId);
        else if (dragMode == 1) { beginParam (decId); beginParam (susId); }
        else if (dragMode == 2) beginParam (relId);
    }
    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (dragMode < 0) return;
        const auto area = getLocalBounds().toFloat().reduced (10.0f, 12.0f).withTrimmedBottom (10.0f);
        if (area.getWidth() <= 10.0f || area.getHeight() <= 10.0f) return;

        const float w = area.getWidth();
        const float x0 = area.getX();
        if (dragMode == 0)
            setNorm (attId, juce::jlimit (0.0f, 1.0f, (e.position.x - x0) / (w * 0.28f)));
        else if (dragMode == 1)
        {
            setNorm (decId, juce::jlimit (0.0f, 1.0f, ((e.position.x - pA.x) / w - 0.04f) / 0.30f));
            setNorm (susId, juce::jlimit (0.0f, 1.0f, (area.getBottom() - e.position.y) / area.getHeight()));
        }
        else if (dragMode == 2)
        {
            const float xS = pD.x + w * 0.24f;
            setNorm (relId, juce::jlimit (0.0f, 1.0f, ((e.position.x - xS) / w - 0.04f) / 0.30f));
        }
        else if (dragMode == 3)
            decayCurve = juce::jlimit (-1.0f, 1.0f, dragStartCurve + (e.position.y - dragStartY) / 45.0f);
        else if (dragMode == 4)
            releaseCurve = juce::jlimit (-1.0f, 1.0f, dragStartCurve + (e.position.y - dragStartY) / 45.0f);
        repaint();
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        if (dragMode == 0) endParam (attId);
        else if (dragMode == 1) { endParam (decId); endParam (susId); }
        else if (dragMode == 2) endParam (relId);
        dragMode = -1;
        repaint();
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        const juce::Point<float> pts[3] = { pA, pD, pR };
        for (int i = 0; i < 3; ++i)
        {
            if (e.position.getDistanceFrom (pts[i]) < 14.0f)
            {
                if (i == 0) resetParam (attId);
                else if (i == 1) { resetParam (decId); resetParam (susId); }
                else if (i == 2) resetParam (relId);
                repaint();
                return;
            }
        }
        if (e.position.getDistanceFrom (pSegDec) < 18.0f) { decayCurve = 0.25f; repaint(); }
        else if (e.position.getDistanceFrom (pSegRel) < 18.0f) { releaseCurve = 0.25f; repaint(); }
    }

private:
    float getNorm (const juce::String& id) const
    {
        if (auto* p = apvts.getParameter (id)) return p->getValue();
        return 0.0f;
    }

    void setNorm (const juce::String& id, float v01)
    {
        if (auto* p = apvts.getParameter (id))
            p->setValueNotifyingHost (juce::jlimit (0.0f, 1.0f, v01));
    }

    void beginParam (const juce::String& id) { if (auto* p = apvts.getParameter (id)) p->beginChangeGesture(); }
    void endParam   (const juce::String& id) { if (auto* p = apvts.getParameter (id)) p->endChangeGesture(); }
    void resetParam (const juce::String& id)
    {
        if (auto* p = apvts.getParameter (id))
        {
            p->beginChangeGesture();
            p->setValueNotifyingHost (p->getDefaultValue());
            p->endChangeGesture();
        }
    }

    static juce::String formatTime (std::atomic<float>* raw)
    {
        if (raw == nullptr) return "0ms";
        const float sec = raw->load();
        if (sec < 0.0015f) return "0ms";
        if (sec < 1.0f) return juce::String (juce::roundToInt (sec * 1000.0f)) + "ms";
        return juce::String (sec, 2) + "s";
    }

    void timerCallback() override
    {
        const float a = attRaw ? attRaw->load() : 0.0f;
        const float d = decRaw ? decRaw->load() : 0.0f;
        const float s = susRaw ? susRaw->load() : 0.0f;
        const float r = relRaw ? relRaw->load() : 0.0f;
        if (a != lastA || d != lastD || s != lastS || r != lastR)
        {
            lastA = a; lastD = d; lastS = s; lastR = r;
            repaint();
        }
    }

    juce::AudioProcessorValueTreeState& apvts;
    juce::String attId, decId, susId, relId;
    juce::Colour accent { 0xfff5842a };
    std::atomic<float>* attRaw = nullptr;
    std::atomic<float>* decRaw = nullptr;
    std::atomic<float>* susRaw = nullptr;
    std::atomic<float>* relRaw = nullptr;
    float lastA = -1.0f, lastD = -1.0f, lastS = -1.0f, lastR = -1.0f;
    float decayCurve = 0.25f, releaseCurve = 0.25f;
    float dragStartY = 0.0f, dragStartCurve = 0.0f;
    juce::Point<float> pA, pD, pR, pSegDec, pSegRel;
    int dragMode = -1;
};
