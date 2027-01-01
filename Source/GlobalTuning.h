#pragma once

/**
 * DIFFRAKT — GlobalTuning.h
 * -----------------------------------------------------------------------------
 * Modulo autonomo C++17 / JUCE 8.0.6 (compatible MSVC /W4 sin warnings).
 * Incluye:
 *   - Paleta de acento de los 7 osciladores activos (VA, WT, FM, GRA, FRK, NOISE, SAMPLER).
 *   - Cuantizador global SCALE estilo Ableton Live (Base, Transpose, Fold, Lowest, Range,
 *     Snap Nearest/Down/Up, mascara de 12 bits y bypass automatico para Slicer).
 *   - ActiveNoteMap [16][128] sin asignaciones en audio thread (anti notas colgadas).
 *   - MonoNoteStack (last-note priority) para Mono y Mono Legato (hasta 32 teclas retenidas).
 *   - TuningTable lock-free de doble buffer con interpolacion en semitonos (log-Hz).
 *   - 21 presets de microafinacion + parser basico de archivos Scala (.scl) para Fase 2.
 *   - Bypass independiente de SCALE (scale_on) y MICRO TUNING (tuning_on).
 *   - Helper para registrar parametros APVTS y migrar el antiguo parametro "polyphony".
 */

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace diffrakt
{

// =============================================================================
// 1. Osciladores activos y paleta de color exacta (PluginEditor.h:191-204)
// =============================================================================
enum class OscPage : int
{
    VA = 0,
    WT,
    FM,
    GRA,
    FRK,
    NOISE,
    SAMPLER
};

inline juce::Colour getOscAccentColour (OscPage page) noexcept
{
    switch (page)
    {
        case OscPage::VA:      return juce::Colour (0xfff5842a); // Naranja
        case OscPage::WT:      return juce::Colour (0xff36d8e6); // Cian
        case OscPage::FM:      return juce::Colour (0xff8be04e); // Verde
        case OscPage::GRA:     return juce::Colour (0xffe85ca8); // Magenta
        case OscPage::FRK:     return juce::Colour (0xff2ee6a6); // Menta
        case OscPage::NOISE:   return juce::Colour (0xfff2ba49); // Ambar
        case OscPage::SAMPLER: return juce::Colour (0xfff2ba49); // Ambar
        default:               return juce::Colour (0xfff5842a);
    }
}

inline int positiveMod (int x, int mod) noexcept
{
    const int r = x % mod;
    return (r < 0) ? (r + mod) : r;
}

inline int positiveMod12 (int x) noexcept
{
    return positiveMod (x, 12);
}

inline juce::String midiNoteToLabel (int midiNote)
{
    static constexpr const char* kNames[12] =
        { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    const int clamped = juce::jlimit (0, 127, midiNote);
    const int pc = positiveMod12 (clamped);
    const int octave = (clamped / 12) - 2; // C-2 = 0, C3 = 60, G8 = 127
    return juce::String (kNames[pc]) + juce::String (octave);
}

// =============================================================================
// 2. Modos de voz (Mono, Mono Legato, 4, 8, 12, 16, 32) y migracion legacy
// =============================================================================
struct VoiceModeInfo
{
    int maxPoly = 16;
    bool isMono = false;
    bool isLegato = false;
    const char* label = "16";
};

inline constexpr std::array<VoiceModeInfo, 7> kVoiceModes { {
    {  1, true,  false, "Mono"        },
    {  1, true,  true,  "Mono Legato" },
    {  4, false, false, "4"           },
    {  8, false, false, "8"           },
    { 12, false, false, "12"          },
    { 16, false, false, "16"          },
    { 32, false, false, "32"          },
} };

inline VoiceModeInfo getVoiceModeInfo (int voiceModeIdx) noexcept
{
    const auto clamped = static_cast<size_t> (juce::jlimit (0, static_cast<int> (kVoiceModes.size()) - 1, voiceModeIdx));
    return kVoiceModes[clamped];
}

/** Convierte el antiguo indice de "polyphony" (0..3 -> 4,8,12,16) al nuevo "voice_mode" (2..5). */
inline int migrateLegacyPolyphonyIndex (int oldPolyIdx) noexcept
{
    return juce::jlimit (2, 5, oldPolyIdx + 2);
}

// =============================================================================
// 3. Biblioteca de escalas (21 integradas + Custom)
// =============================================================================
struct ScalePresetDef
{
    const char* name;
    uint16_t mask12; // bit 0 = tonica, bit 11 = septima mayor
};

inline constexpr std::array<ScalePresetDef, 22> kScalePresets { {
    { "Chromatic",                    0b111111111111 },
    { "Major (Ionian)",               0b101010110101 },
    { "Natural Minor (Aeolian)",      0b010110101101 },
    { "Harmonic Minor",               0b100110101101 },
    { "Melodic Minor",                0b101010101101 },
    { "Dorian",                       0b011010101101 },
    { "Phrygian",                     0b010110101011 },
    { "Lydian",                       0b101011010101 },
    { "Mixolydian",                   0b011010110101 },
    { "Locrian",                      0b010101101011 },
    { "Phrygian Dominant",            0b010110110011 },
    { "Pentatonic Major",             0b001010010101 },
    { "Pentatonic Minor",             0b010010101001 },
    { "Blues",                        0b010011101001 },
    { "Whole Tone",                   0b010101010101 },
    { "Diminished (H-W)",             0b011011011011 },
    { "Diminished (W-H)",             0b101101101101 },
    { "Hirajoshi",                    0b000110001101 },
    { "In-Sen",                       0b010010100011 },
    { "Iwato",                        0b010001100011 },
    { "Double Harmonic (Byzantine)",  0b100110110011 },
    { "Custom",                       0b101010110101 },
} };

inline constexpr int kCustomScaleIndex = static_cast<int> (kScalePresets.size()) - 1;

// =============================================================================
// 4. Motor SCALE (cuantizacion tipo Ableton Live + anti stuck notes)
// =============================================================================
struct ScaleState
{
    bool enabled      = false;
    uint16_t mask12   = 0x0FFF; // 12 bits relativos a la tonica (bit 0 = base)
    int base          = 0;      // 0..11 (C..B)
    int transpose     = 0;      // -36..+36 (aplicado ANTES del snap)
    int lowest        = 0;      // 0..127
    int range         = 127;    // 0..127
    bool fold         = false;  // Plegado hacia octava compacta alrededor de 60 + base
    int snapMode      = 0;      // 0 = Nearest, 1 = Down, 2 = Up
};

struct QuantizeResult
{
    int outNote   = 60;
    bool bypassed = false;
    bool silent   = false;
};

inline QuantizeResult quantizeMidiNote (int inNote,
                                        const ScaleState& s,
                                        bool bypassForSlicer = false) noexcept
{
    QuantizeResult res { juce::jlimit (0, 127, inNote), false, false };

    if (! s.enabled)
        return res;

    if (bypassForSlicer)
    {
        res.bypassed = true;
        return res;
    }

    // 1. Ventana [Lowest, Lowest + Range] -> Bypass si queda fuera
    const int highest = juce::jmin (127, s.lowest + s.range);
    if (res.outNote < s.lowest || res.outNote > highest)
    {
        res.bypassed = true;
        return res;
    }

    // 2. Mascara vacia -> silencio explicito
    if ((s.mask12 & 0x0FFFu) == 0u)
    {
        res.silent = true;
        return res;
    }

    // 3. Transpose ANTES de cuantizar (comportamiento modal de Ableton Scale)
    int n = juce::jlimit (0, 127, res.outNote + s.transpose);

    auto isDegreeActive = [&s] (int midiNote) noexcept -> bool
    {
        const int relPc = positiveMod12 (midiNote - s.base);
        return ((s.mask12 >> relPc) & 1u) != 0u;
    };

    // 4. Snap al grado activo
    if (! isDegreeActive (n))
    {
        int found = n;
        for (int dist = 1; dist <= 6; ++dist)
        {
            const int down = n - dist;
            const int up   = n + dist;
            const bool okDown = (down >= 0)   && isDegreeActive (down);
            const bool okUp   = (up   <= 127) && isDegreeActive (up);

            if (s.snapMode == 1 && okDown) { found = down; break; }
            if (s.snapMode == 2 && okUp)   { found = up;   break; }
            if (okDown)                    { found = down; break; } // tie-break musical hacia abajo
            if (okUp)                      { found = up;   break; }
        }
        n = found;
    }

    // 5. Fold hacia octava compacta alrededor de foldCenter = 60 + base
    if (s.fold)
    {
        const int foldCenter = 60 + s.base;
        while (n - foldCenter > 6)  n -= 12;
        while (foldCenter - n > 6)  n += 12;
        n = juce::jlimit (0, 127, n);

        if (! isDegreeActive (n))
        {
            for (int dist = 1; dist <= 11; ++dist)
            {
                if (n + dist <= 127 && isDegreeActive (n + dist)) { n += dist; break; }
                if (n - dist >= 0   && isDegreeActive (n - dist)) { n -= dist; break; }
            }
        }
    }

    res.outNote = juce::jlimit (0, 127, n);
    return res;
}

/** Tabla fija sin asignaciones para impedir notas colgadas al cambiar escala en vivo. */
class ActiveNoteMap
{
public:
    ActiveNoteMap() noexcept { reset(); }

    void reset() noexcept
    {
        for (auto& ch : map_)
            ch.fill (-1);
    }

    void recordNoteOn (int midiChannel1Based, int rawNote, int outNote) noexcept
    {
        const auto ch = static_cast<size_t> (juce::jlimit (0, 15, midiChannel1Based - 1));
        const auto rn = static_cast<size_t> (juce::jlimit (0, 127, rawNote));
        map_[ch][rn] = static_cast<int8_t> (juce::jlimit (-1, 127, outNote));
    }

    /** Devuelve la nota de salida registrada para este NoteOff (o -1) y limpia la celda. */
    int consumeNoteOff (int midiChannel1Based, int rawNote) noexcept
    {
        const auto ch = static_cast<size_t> (juce::jlimit (0, 15, midiChannel1Based - 1));
        const auto rn = static_cast<size_t> (juce::jlimit (0, 127, rawNote));
        const int mapped = static_cast<int> (map_[ch][rn]);
        map_[ch][rn] = -1;
        return mapped;
    }

private:
    std::array<std::array<int8_t, 128>, 16> map_ {};
};

/** Pila sin asignaciones (Last-Note Priority) para modos Mono y Mono Legato. */
class MonoNoteStack
{
public:
    static constexpr int kMaxHeldNotes = 32;

    struct Entry
    {
        int rawNote = 0;
        int outNote = 0;
        float velocity = 0.0f;
    };

    void clear() noexcept { count_ = 0; }
    int size() const noexcept { return count_; }
    bool empty() const noexcept { return count_ == 0; }

    bool push (int rawNote, int outNote, float velocity) noexcept
    {
        const bool hadHeld = (count_ > 0);
        removeByRaw (rawNote);

        if (count_ >= kMaxHeldNotes)
        {
            for (int i = 1; i < kMaxHeldNotes; ++i)
                entries_[static_cast<size_t> (i - 1)] = entries_[static_cast<size_t> (i)];
            count_ = kMaxHeldNotes - 1;
        }

        entries_[static_cast<size_t> (count_++)] = Entry { rawNote, outNote, velocity };
        return hadHeld;
    }

    /** Elimina por rawNote. Devuelve true si la nota eliminada era la activa (tope). */
    bool removeByRaw (int rawNote) noexcept
    {
        for (int i = count_ - 1; i >= 0; --i)
        {
            if (entries_[static_cast<size_t> (i)].rawNote == rawNote)
            {
                const bool wasTop = (i == count_ - 1);
                for (int j = i + 1; j < count_; ++j)
                    entries_[static_cast<size_t> (j - 1)] = entries_[static_cast<size_t> (j)];
                --count_;
                return wasTop;
            }
        }
        return false;
    }

    const Entry& top() const noexcept
    {
        return entries_[static_cast<size_t> (juce::jmax (0, count_ - 1))];
    }

private:
    std::array<Entry, kMaxHeldNotes> entries_ {};
    int count_ = 0;
};

// =============================================================================
// 5. Motor MICRO TUNING (lock-free, interpolacion en semitonos / log-Hz)
// =============================================================================
struct TuningTable
{
    std::array<double, 128> noteToHz {};
    std::array<double, 128> noteToSemis {}; // 69 + 12*log2(Hz/440)
    double refHz = 440.0;
    int refMidiNote = 69;

    double fractionalNoteToSemis (double fracNote) const noexcept
    {
        const double clamped = juce::jlimit (0.0, 127.0, fracNote);
        const int i0 = static_cast<int> (std::floor (clamped));
        const int i1 = juce::jmin (127, i0 + 1);
        const double t = clamped - static_cast<double> (i0);
        const double s0 = noteToSemis[static_cast<size_t> (i0)];
        const double s1 = noteToSemis[static_cast<size_t> (i1)];
        return s0 + (s1 - s0) * t;
    }

    double fractionalNoteToHz (double fracNote) const noexcept
    {
        const double effSemis = fractionalNoteToSemis (fracNote);
        return 440.0 * std::exp2 ((effSemis - 69.0) / 12.0);
    }

    double noteOffsetFrom12Tet (double fracNote) const noexcept
    {
        return fractionalNoteToSemis (fracNote) - fracNote;
    }
};

struct ScalaScaleData
{
    juce::String name;
    juce::String description;
    std::vector<double> stepCents; // grados 1..N (ultimo = periodo)

    bool isValid() const noexcept { return ! stepCents.empty(); }
};

inline double ratioToCents (double ratio) noexcept
{
    return 1200.0 * std::log2 (ratio);
}

/** Parser ligero de archivos Scala (.scl) preparado para Fase 2. */
inline bool parseScalaScl (const juce::String& text, ScalaScaleData& out, const juce::String& fallbackName = "User")
{
    juce::StringArray rawLines;
    rawLines.addLines (text);

    juce::StringArray lines;
    for (const auto& l : rawLines)
    {
        const auto trimmed = l.trim();
        if (trimmed.isNotEmpty() && ! trimmed.startsWithChar ('!'))
            lines.add (trimmed);
    }

    if (lines.size() < 2)
        return false;

    out.name = fallbackName;
    out.description = lines[0];
    out.stepCents.clear();

    const int noteCount = lines[1].getIntValue();
    if (noteCount <= 0 || lines.size() < 2 + noteCount)
        return false;

    for (int i = 0; i < noteCount; ++i)
    {
        const auto token = lines[2 + i].upToFirstOccurrenceOf (" ", false, false)
                                       .upToFirstOccurrenceOf ("\t", false, false);
        if (token.containsChar ('.'))
        {
            out.stepCents.push_back (token.getDoubleValue());
        }
        else if (token.containsChar ('/'))
        {
            const double num = token.upToFirstOccurrenceOf ("/", false, false).getDoubleValue();
            const double den = token.fromFirstOccurrenceOf ("/", false, false).getDoubleValue();
            if (num <= 0.0 || den <= 0.0)
                return false;
            out.stepCents.push_back (ratioToCents (num / den));
        }
        else
        {
            const double num = token.getDoubleValue();
            if (num <= 0.0)
                return false;
            out.stepCents.push_back (ratioToCents (num));
        }
    }

    return out.isValid();
}

enum class TuningPresetId : int
{
    Equal12_440 = 0,
    Equal12_432,
    Just5Limit,
    Pythagorean,
    MeantoneQuarterComma,
    WerckmeisterIII,
    KirnbergerIII,
    Vallotti,
    YoungII,
    MaqamRast,
    MaqamBayati,
    MaqamHijaz,
    MaqamSaba,
    GamelanSlendro,
    GamelanPelog,
    HarmonicSeries16,
    BohlenPierce13ED3,
    TET19,
    TET24,
    TET31,
    TET53,
    UserScala
};

inline juce::StringArray getTuningPresetNames()
{
    return {
        "12-TET (Standard)",
        "A4 = 432 Hz",
        "Just Intonation (5-Limit)",
        "Pythagorean",
        "Meantone (1/4-Comma)",
        "Werckmeister III",
        "Kirnberger III",
        "Vallotti",
        "Young II",
        "Arabic Maqam: Rast",
        "Arabic Maqam: Bayati",
        "Arabic Maqam: Hijaz",
        "Arabic Maqam: Saba",
        "Gamelan: Slendro (5)",
        "Gamelan: Pelog (7)",
        "Harmonic Series (16)",
        "Bohlen-Pierce (13-ED3)",
        "19-TET",
        "24-TET (Quarter-Tone)",
        "31-TET",
        "53-TET",
        "User (.scl)"
    };
}

inline void fillEqualSteps (std::vector<double>& dst, int stepsPerPeriod, double periodCents = 1200.0)
{
    dst.clear();
    dst.reserve (static_cast<size_t> (stepsPerPeriod));
    for (int i = 1; i <= stepsPerPeriod; ++i)
        dst.push_back ((static_cast<double> (i) * periodCents) / static_cast<double> (stepsPerPeriod));
}

inline void getPresetStepCents (TuningPresetId id,
                                std::vector<double>& outSteps,
                                bool& outIsNonEqual,
                                const ScalaScaleData* customScala = nullptr)
{
    outSteps.clear();
    outIsNonEqual = true;

    switch (id)
    {
        case TuningPresetId::Equal12_440:
        case TuningPresetId::Equal12_432:
            fillEqualSteps (outSteps, 12, 1200.0);
            outIsNonEqual = false;
            return;

        case TuningPresetId::Just5Limit:
            outSteps = {
                ratioToCents (16.0 / 15.0), ratioToCents (9.0 / 8.0),  ratioToCents (6.0 / 5.0),
                ratioToCents (5.0 / 4.0),   ratioToCents (4.0 / 3.0),  ratioToCents (45.0 / 32.0),
                ratioToCents (3.0 / 2.0),   ratioToCents (8.0 / 5.0),  ratioToCents (5.0 / 3.0),
                ratioToCents (9.0 / 5.0),   ratioToCents (15.0 / 8.0), 1200.0
            };
            return;

        case TuningPresetId::Pythagorean:
        {
            static constexpr int kFifths[11] = { 7, 2, -3, 4, -1, 6, 1, -4, 3, -2, 5 };
            const double f = ratioToCents (1.5);
            for (int k : kFifths)
                outSteps.push_back (std::fmod (std::fmod (k * f, 1200.0) + 1200.0, 1200.0));
            outSteps.push_back (1200.0);
            return;
        }

        case TuningPresetId::MeantoneQuarterComma:
        {
            static constexpr int kFifths[11] = { 7, 2, -3, 4, -1, 6, 1, 8, 3, -2, 5 };
            const double f = ratioToCents (std::pow (5.0, 0.25));
            for (int k : kFifths)
                outSteps.push_back (std::fmod (std::fmod (k * f, 1200.0) + 1200.0, 1200.0));
            outSteps.push_back (1200.0);
            return;
        }

        case TuningPresetId::WerckmeisterIII:
            outSteps = { 90.225, 192.18, 294.135, 390.225, 498.045, 588.27, 696.09, 792.18, 888.27, 996.09, 1092.18, 1200.0 };
            return;

        case TuningPresetId::KirnbergerIII:
            outSteps = { 90.225, 193.157, 294.135, 386.314, 498.045, 590.224, 696.578, 792.18, 889.735, 996.09, 1088.269, 1200.0 };
            return;

        case TuningPresetId::Vallotti:
            outSteps = { 94.135, 196.09, 298.045, 392.18, 501.955, 592.18, 698.045, 796.09, 894.135, 1000.0, 1094.135, 1200.0 };
            return;

        case TuningPresetId::YoungII:
            outSteps = { 90.225, 196.09, 294.135, 392.18, 498.045, 588.27, 698.045, 792.18, 894.135, 996.09, 1090.225, 1200.0 };
            return;

        case TuningPresetId::MaqamRast:
            outSteps = { 100.0, 200.0, 300.0, 350.0, 500.0, 600.0, 700.0, 800.0, 900.0, 1000.0, 1050.0, 1200.0 };
            return;

        case TuningPresetId::MaqamBayati:
            outSteps = { 100.0, 150.0, 300.0, 400.0, 500.0, 600.0, 700.0, 800.0, 850.0, 1000.0, 1100.0, 1200.0 };
            return;

        case TuningPresetId::MaqamHijaz:
            outSteps = { 110.0, 200.0, 300.0, 386.0, 498.0, 600.0, 702.0, 814.0, 900.0, 996.0, 1100.0, 1200.0 };
            return;

        case TuningPresetId::MaqamSaba:
            outSteps = { 100.0, 150.0, 300.0, 400.0, 500.0, 585.0, 700.0, 800.0, 880.0, 1000.0, 1100.0, 1200.0 };
            return;

        case TuningPresetId::GamelanSlendro:
            outSteps = { 240.0, 480.0, 720.0, 960.0, 1200.0 };
            return;

        case TuningPresetId::GamelanPelog:
            outSteps = { 120.0, 270.0, 540.0, 670.0, 800.0, 960.0, 1200.0 };
            return;

        case TuningPresetId::HarmonicSeries16:
        {
            static constexpr double kHarmonics[12] = { 17, 18, 19, 20, 22, 23, 24, 26, 27, 29, 30, 32 };
            for (double h : kHarmonics)
                outSteps.push_back (ratioToCents (h / 16.0));
            return;
        }

        case TuningPresetId::BohlenPierce13ED3:
            fillEqualSteps (outSteps, 13, ratioToCents (3.0));
            outIsNonEqual = false;
            return;

        case TuningPresetId::TET19:
            fillEqualSteps (outSteps, 19, 1200.0);
            outIsNonEqual = false;
            return;

        case TuningPresetId::TET24:
            fillEqualSteps (outSteps, 24, 1200.0);
            outIsNonEqual = false;
            return;

        case TuningPresetId::TET31:
            fillEqualSteps (outSteps, 31, 1200.0);
            outIsNonEqual = false;
            return;

        case TuningPresetId::TET53:
            fillEqualSteps (outSteps, 53, 1200.0);
            outIsNonEqual = false;
            return;

        case TuningPresetId::UserScala:
            if (customScala != nullptr && customScala->isValid())
            {
                outSteps = customScala->stepCents;
                return;
            }
            fillEqualSteps (outSteps, 12, 1200.0);
            outIsNonEqual = false;
            return;

        default:
            fillEqualSteps (outSteps, 12, 1200.0);
            outIsNonEqual = false;
            return;
    }
}

/**
 * Motor lock-free de doble buffer para el hilo de audio.
 * Llamar update(...) desde el hilo de UI/mensajes o antes del bloque de audio;
 * leer activeTable() desde SynthVoice / NoiseSamplerEngine sin mutex.
 */
class GlobalTuningEngine
{
public:
    GlobalTuningEngine() noexcept
    {
        rebuildInternal (tables_[0], true, TuningPresetId::Equal12_440, 440.0, 0, true, nullptr);
        rebuildInternal (tables_[1], true, TuningPresetId::Equal12_440, 440.0, 0, true, nullptr);
    }

    void update (bool tuningEnabled,
                 TuningPresetId presetId,
                 double refHz,
                 int basePc,
                 bool followBase = true,
                 const ScalaScaleData* customScala = nullptr) noexcept
    {
        const double effectiveRef = (presetId == TuningPresetId::Equal12_432 && std::abs (refHz - 440.0) < 0.01)
                                      ? 432.0
                                      : juce::jlimit (400.0, 480.0, refHz);

        const int nextIdx = 1 - activeIdx_.load (std::memory_order_relaxed);
        rebuildInternal (tables_[static_cast<size_t> (nextIdx)],
                         tuningEnabled,
                         presetId,
                         effectiveRef,
                         positiveMod12 (basePc),
                         followBase,
                         customScala);
        activeIdx_.store (nextIdx, std::memory_order_release);
    }

    const TuningTable& activeTable() const noexcept
    {
        return tables_[static_cast<size_t> (activeIdx_.load (std::memory_order_acquire))];
    }

    const TuningTable* activeTablePtr() const noexcept
    {
        return &activeTable();
    }

    /** Pulso atomico para el LED BYPASS (leido por el timer de la UI). */
    void flagBypassPulse() noexcept { bypassFlag_.store (true, std::memory_order_relaxed); }
    bool consumeBypassPulse() noexcept { return bypassFlag_.exchange (false, std::memory_order_relaxed); }

    /** Pulso atomico para el LED MIDI IN (ubicado al lado de OUTPUT). */
    void flagMidiInPulse() noexcept { midiInFlag_.store (true, std::memory_order_relaxed); }
    bool consumeMidiInPulse() noexcept { return midiInFlag_.exchange (false, std::memory_order_relaxed); }

    /** Mascara de 12 bits de notas activas en tiempo real (feedback en teclado de 1 octava). */
    void setActivePitchClassMask (uint16_t mask12) noexcept { activePcMask_.store (mask12, std::memory_order_relaxed); }
    uint16_t getActivePitchClassMask() const noexcept { return activePcMask_.load (std::memory_order_relaxed); }

private:
    static void rebuildInternal (TuningTable& tbl,
                                 bool tuningEnabled,
                                 TuningPresetId presetId,
                                 double refHz,
                                 int basePc,
                                 bool followBase,
                                 const ScalaScaleData* customScala) noexcept
    {
        if (! tuningEnabled || presetId == TuningPresetId::Equal12_440)
        {
            const double useRef = tuningEnabled ? refHz : 440.0;
            tbl.refHz = useRef;
            tbl.refMidiNote = 69;
            for (int m = 0; m < 128; ++m)
            {
                const double hz = useRef * std::exp2 ((static_cast<double> (m) - 69.0) / 12.0);
                tbl.noteToHz[static_cast<size_t> (m)] = hz;
                tbl.noteToSemis[static_cast<size_t> (m)] = 69.0 + 12.0 * std::log2 (hz / 440.0);
            }
            return;
        }

        if (presetId == TuningPresetId::Equal12_432)
        {
            tbl.refHz = refHz;
            tbl.refMidiNote = 69;
            for (int m = 0; m < 128; ++m)
            {
                const double hz = refHz * std::exp2 ((static_cast<double> (m) - 69.0) / 12.0);
                tbl.noteToHz[static_cast<size_t> (m)] = hz;
                tbl.noteToSemis[static_cast<size_t> (m)] = 69.0 + 12.0 * std::log2 (hz / 440.0);
            }
            return;
        }

        std::vector<double> stepCents;
        bool isNonEqual = false;
        getPresetStepCents (presetId, stepCents, isNonEqual, customScala);

        const int stepsPerPeriod = static_cast<int> (stepCents.size());
        const double periodCents = (stepsPerPeriod > 0) ? stepCents.back() : 1200.0;
        const bool useBaseAnchor = isNonEqual && followBase;
        const int anchorMidi = useBaseAnchor ? (60 + basePc) : 60;
        const double anchorHz = refHz * std::exp2 ((static_cast<double> (anchorMidi) - 69.0) / 12.0);

        tbl.refHz = refHz;
        tbl.refMidiNote = anchorMidi;

        for (int m = 0; m < 128; ++m)
        {
            const int delta = m - anchorMidi;
            double periodCount = 0.0;
            int deg = 0;

            if (stepsPerPeriod == 12 && std::abs (periodCents - 1200.0) < 0.01)
            {
                periodCount = std::floor (static_cast<double> (delta) / 12.0);
                deg = positiveMod12 (delta);
            }
            else
            {
                periodCount = std::floor (static_cast<double> (delta) / static_cast<double> (stepsPerPeriod));
                deg = positiveMod (delta, stepsPerPeriod);
            }

            const double degCents = (deg == 0) ? 0.0 : stepCents[static_cast<size_t> (deg - 1)];
            const double centsFromAnchor = periodCount * periodCents + degCents;
            const double hz = anchorHz * std::exp2 (centsFromAnchor / 1200.0);

            tbl.noteToHz[static_cast<size_t> (m)] = hz;
            tbl.noteToSemis[static_cast<size_t> (m)] = 69.0 + 12.0 * std::log2 (hz / 440.0);
        }
    }

    std::array<TuningTable, 2> tables_ {};
    std::atomic<int> activeIdx_ { 0 };
    std::atomic<bool> bypassFlag_ { false };
    std::atomic<bool> midiInFlag_ { false };
    std::atomic<uint16_t> activePcMask_ { 0u };
};

// =============================================================================
// 6. Helper para parametros APVTS (listo para insertar en createParameterLayout)
// =============================================================================
inline void addScaleTuningParameters (std::vector<std::unique_ptr<juce::RangedAudioParameter>>& params)
{
    juce::StringArray scaleNames;
    for (const auto& p : kScalePresets)
        scaleNames.add (p.name);

    juce::StringArray voiceModeNames;
    for (const auto& vm : kVoiceModes)
        voiceModeNames.add (vm.label);

    const juce::StringArray noteNames { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };

    params.push_back (std::make_unique<juce::AudioParameterBool>   (juce::ParameterID { "scale_on", 1 },        "Scale On",        false));
    params.push_back (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "scale_preset", 1 },    "Scale Preset",    scaleNames, 0));
    params.push_back (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "scale_base", 1 },      "Scale Base",      noteNames, 0));
    params.push_back (std::make_unique<juce::AudioParameterInt>    (juce::ParameterID { "scale_transpose", 1 }, "Scale Transpose", -36, 36, 0));
    params.push_back (std::make_unique<juce::AudioParameterInt>    (juce::ParameterID { "scale_lowest", 1 },    "Scale Lowest",    0, 127, 0));
    params.push_back (std::make_unique<juce::AudioParameterInt>    (juce::ParameterID { "scale_range", 1 },     "Scale Range",     0, 127, 127));
    params.push_back (std::make_unique<juce::AudioParameterBool>   (juce::ParameterID { "scale_fold", 1 },      "Scale Fold",      false));
    params.push_back (std::make_unique<juce::AudioParameterInt>    (juce::ParameterID { "scale_mask", 1 },      "Scale Mask",      0, 4095, 4095));

    params.push_back (std::make_unique<juce::AudioParameterBool>   (juce::ParameterID { "tuning_on", 1 },       "Tuning On",       false));
    params.push_back (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "tuning_preset", 1 },   "Tuning Preset",   getTuningPresetNames(), 0));
    params.push_back (std::make_unique<juce::AudioParameterFloat>  (juce::ParameterID { "tuning_ref_hz", 1 },   "Tuning Ref Hz",
                                                                    juce::NormalisableRange<float> (400.0f, 480.0f, 0.1f), 440.0f));

    params.push_back (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "voice_mode", 1 },      "Max Voices",      voiceModeNames, 5)); // Default: 16
}

inline void addScaleTuningParameters (juce::AudioProcessorValueTreeState::ParameterLayout& layout)
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;
    addScaleTuningParameters (params);
    for (auto& p : params)
        layout.add (std::move (p));
}

} // namespace diffrakt
