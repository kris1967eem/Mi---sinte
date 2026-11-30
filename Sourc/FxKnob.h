#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <memory>

// ============================================================================
//  FxKnob
//  Knob rotatorio con etiqueta para los paneles de efectos, con la regla de visualizacion de valores del sinte:
//    - Unipolar:  la posicion del knob se muestra de 0 a 100 (entero, sin simbolos ni unidades).
//    - Bipolar:   de -100 a 100 con el 0 en el punto central (negativos a la izquierda).
//    - Integer:   el valor real en numero entero (semitonos, dB...), con signo negativo a la izquierda.
//  El valor mostrado sigue la POSICION del knob (no el valor real): una curva logaritmica sigue siendo 0..100.
//  Escribir un numero en el cuadro de texto mueve el knob a esa posicion.
// ============================================================================
namespace FxUI
{
    enum class Display { Unipolar, Bipolar, Integer };

    struct Knob
    {
        juce::Slider slider;
        juce::Label label;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attach;

        void setup (juce::Component& parent, juce::AudioProcessorValueTreeState& apvts, const juce::String& text,
                    const char* paramID, juce::Colour accent, Display display)
        {
            slider.setSliderStyle (juce::Slider::RotaryVerticalDrag);
            slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 70, 18);
            slider.setColour (juce::Slider::rotarySliderFillColourId, accent);
            slider.setColour (juce::Slider::rotarySliderOutlineColourId, juce::Colour (0xff3a3a46));
            slider.setColour (juce::Slider::thumbColourId, accent.brighter (0.4f));
            slider.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
            parent.addAndMakeVisible (slider);

            label.setText (text, juce::dontSendNotification);
            label.setJustificationType (juce::Justification::centred);
            label.setColour (juce::Label::textColourId, juce::Colours::white.withAlpha (0.75f));
            parent.addAndMakeVisible (label);

            attach = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, paramID, slider);

            // El attachment instala sus propias funciones de texto: se sustituyen despues de crearlo
            auto* s = &slider;
            slider.textFromValueFunction = [s, display] (double v)
            {
                if (display == Display::Integer)
                    return juce::String (juce::roundToInt (v));

                const double position = s->valueToProportionOfLength (v);
                return juce::String (display == Display::Bipolar ? juce::roundToInt ((2.0 * position - 1.0) * 100.0)
                                                                 : juce::roundToInt (position * 100.0));
            };

            slider.valueFromTextFunction = [s, display] (const juce::String& t)
            {
                const double typed = t.getDoubleValue();
                if (display == Display::Integer)
                    return typed;

                const double position = display == Display::Bipolar ? (typed + 100.0) * 0.005 : typed * 0.01;
                return s->proportionOfLengthToValue (juce::jlimit (0.0, 1.0, position));
            };

            slider.updateText();
        }

        // Etiqueta en (x, y) y dial justo debajo (coordenadas de diseno)
        void place (int x, int y, int w, int sliderH, float scale)
        {
            auto S = [scale] (int v) { return juce::roundToInt ((float) v * scale); };

            label.setFont (juce::Font (juce::FontOptions (13.0f * scale)));
            label.setBounds (S (x), S (y), S (w), S (22));

            slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, S (w - 8), S (18));
            slider.setBounds (S (x), S (y + 24), S (w), S (sliderH));
        }

        void setActive (bool on)
        {
            slider.setEnabled (on);
            slider.setAlpha (on ? 1.0f : 0.4f);
            label.setAlpha (on ? 1.0f : 0.4f);
        }

        void setShown (bool shown)
        {
            slider.setVisible (shown);
            label.setVisible (shown);
        }
    };
}
