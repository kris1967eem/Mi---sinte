#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include "ArpParameters.h"
#include "ArpPattern.h"
#include "ArpTypes.h"
#include "MidiClipData.h"

namespace arp_core
{
    class ArpEngine
    {
    public:
        // Referencia Ableton Live: C3 = MIDI 60 -> 0 semitonos de transposicion
        static constexpr int kRefNote = 60;

        explicit ArpEngine (int idx = 0) : arpIndex (idx)
        {
            uiArpBank.initDefaults();
            for (auto& slot : uiSeqBank.slots)
                slot.clearAll();
            tripleArpBank.publish (uiArpBank);
            tripleSeqBank.publish (uiSeqBank);
            noteVelocities.fill (0.85f);
        }

        void prepare (double sr) noexcept
        {
            sampleRate = (sr > 0.0) ? sr : 44100.0;
            resetRuntime();
        }

        void bindParameters (juce::AudioProcessorValueTreeState& apvts)
        {
            params.bind (apvts, arpIndex);
        }

        // --- API hilo de mensajes (UI / Presets / MIDI Drag & Drop) ---
        ArpPatternBank& getEditableBank() noexcept { return uiArpBank; }
        const ArpPatternBank& getEditableBank() const noexcept { return uiArpBank; }

        ArpPatternBank& getEditableSeqBank() noexcept { return uiSeqBank; }
        const ArpPatternBank& getEditableSeqBank() const noexcept { return uiSeqBank; }

        ArpPatternBank& getEditableBankFor (bool isSeq) noexcept
        {
            return isSeq ? uiSeqBank : uiArpBank;
        }

        const ArpPatternBank& getEditableBankFor (bool isSeq) const noexcept
        {
            return isSeq ? uiSeqBank : uiArpBank;
        }

        void commitBank() noexcept
        {
            tripleArpBank.publish (uiArpBank);
        }

        void commitSeqBank() noexcept
        {
            tripleSeqBank.publish (uiSeqBank);
        }

        void commitBankFor (bool isSeq) noexcept
        {
            if (isSeq)
                tripleSeqBank.publish (uiSeqBank);
            else
                tripleArpBank.publish (uiArpBank);
        }

        void clearBankFor (bool isSeq) noexcept
        {
            auto& bank = getEditableBankFor (isSeq);
            for (auto& slot : bank.slots)
                slot.clearAll();
            commitBankFor (isSeq);
        }

        void clearAllBanks() noexcept
        {
            clearBankFor (false);
            clearBankFor (true);
        }

        void loadDefaultTemplateFor (bool isSeq) noexcept
        {
            auto& bank = getEditableBankFor (isSeq);
            bank.initDefaults();
            commitBankFor (isSeq);
        }

        void resetBank() noexcept
        {
            clearAllBanks();
        }

        bool loadMidiClip (const juce::File& file)
        {
            auto clip = MidiClipData::loadFromFile (file);
            if (clip == nullptr)
                return false;
            clipSlot.publish (std::move (clip));
            return true;
        }

        void publishMidiClip (std::shared_ptr<const MidiClipData> clip)
        {
            clipSlot.publish (std::move (clip));
        }

        void clearMidiClip()
        {
            clipSlot.clear();
        }

        void reclaimMidiClips()
        {
            clipSlot.reclaimRetired();
        }

        juce::String getMidiClipName() const { return clipSlot.getClipName(); }
        MidiClipSlot& getMidiClipSlot() noexcept { return clipSlot; }
        const MidiClipSlot& getMidiClipSlot() const noexcept { return clipSlot; }

        // --- Telemetria ligera para UI (sin locks) ---
        int   getPlayheadStep() const noexcept { return currentStepAtomic.load (std::memory_order_relaxed); }
        float getStepPhase() const noexcept    { return stepPhaseAtomic.load (std::memory_order_relaxed); }
        bool  isPlayingNow() const noexcept    { return activeAtomic.load (std::memory_order_relaxed); }
        bool  isEnabled() const noexcept       { return readBool (params.on, true); }

        // --- Salidas de modulacion (VELO 1 y VELO 2) para futura Matriz de Modulacion ---
        ArpModOutputs getModOutputs() const noexcept { return modOut; }

        // --- Procesado audio (real-time safe: cero alloc, cero locks) ---
        int processBlock (const std::array<ArpEvent, kMaxArpEvents>& rawMidi,
                          int rawMidiCount,
                          int numSamples,
                          const ArpTransportInfo& transport,
                          std::array<ArpEvent, kMaxArpEvents>& outEvents) noexcept
        {
            int outCount = 0;

            const bool enabled     = readBool (params.on, true);
            const auto engineMode  = static_cast<EngineMode> (readInt (params.engine, 0, 1, 0));
            const bool isSeqMode   = (engineMode == EngineMode::Seq);
            const auto rawPlayMode = static_cast<PlayMode>   (readInt (params.mode, 0, static_cast<int> (PlayMode::Count) - 1, 0));
            // Playback (.mid) solo vive en SEQ; si un preset antiguo de ARP lo tenia guardado, cae en Up (0)
            const auto playMode    = (! isSeqMode && rawPlayMode == PlayMode::Playback) ? PlayMode::Up : rawPlayMode;
            // En modo SEQ reutilizamos arpX_mode sin romper parametros ni presets:
            //   Up (0)       -> Mono (ultima tecla pulsada transpone la secuencia)
            //   Down (1)     -> Poly (todas las teclas pulsadas tocan la secuencia en acorde)
            //   Playback (6) -> Reproduccion .mid con transposicion por tecla
            const bool isSeqPoly        = isSeqMode && (playMode == PlayMode::Down);
            const bool isPlaybackActive = isSeqMode && (playMode == PlayMode::Playback);

            const int  numSteps   = readInt (params.steps, 1, kMaxSteps, 16);
            const int  octaves    = readInt (params.octave, 1, 4, 1);
            const bool syncOn     = readBool (params.sync, true);
            const int  rateDiv    = readInt (params.rateDiv, 0, 5, 3);
            const int  rateFeel   = readInt (params.rateFeel, 0, 2, 0);
            const double freeHz   = std::clamp (static_cast<double> (readFloat (params.freeHz, 8.0f)), 0.25, 40.0);
            const double gateLen  = std::clamp (static_cast<double> (readFloat (params.length, 0.75f)), 0.05, 1.50);
            const double swing    = std::clamp (static_cast<double> (readFloat (params.swing, 0.0f)), 0.0, 0.75);
            const float  slideSec = std::clamp (readFloat (params.slideMs, 0.0f) * 0.001f, 0.0f, 0.50f);
            const bool latchOn    = readBool (params.latch, false);
            const int  slotIdx    = readInt (params.slot, 1, kNumPatternSlots, 1) - 1;

            const auto& arpBank = tripleArpBank.acquireLatest();
            const auto& seqBank = tripleSeqBank.acquireLatest();
            const auto& pattern = isSeqMode
                                  ? seqBank.slots[static_cast<size_t> (slotIdx)]
                                  : arpBank.slots[static_cast<size_t> (slotIdx)];

            // Cambio limpio en vivo entre ARP / SEQ o al entrar/salir de Playback (.mid)
            if (isSeqMode != prevIsSeqMode || isPlaybackActive != prevIsPlaybackMode)
            {
                if (activeCount > 0)
                    releaseActiveNotes (0, outEvents, outCount);
                stepIndex          = 0;
                pairIndex          = 0;
                pairBasePos        = 0.0;
                nextStepPos        = 0.0;
                nextEventPos       = 0.0;
                arpCursor          = 0;
                seqPassCount       = 0;
                lastArpTranspose   = 0;
                lastStepWasTie     = false;
                oneShotDone        = false;
                seqKeyTriggered    = false;
                clipCursorPpq      = 0.0;
                prevPlaybackTr     = 0;
                prevClipPtr        = nullptr;
                needsGridReset     = true;
                prevIsSeqMode      = isSeqMode;
                prevIsPlaybackMode = isPlaybackActive;
            }

            // Si ARP/SEQ esta en OFF, liberar notas activas y limpiar por completo
            // cualquier tecla retenida/latched o estado de bucle para no reanudar notas viejas al volver a ON.
            if (! enabled)
            {
                if (activeCount > 0)
                    releaseActiveNotes (0, outEvents, outCount);
                physicalCount    = 0;
                latchedCount     = 0;
                sortedCount      = 0;
                stepIndex        = 0;
                pairIndex        = 0;
                arpCursor        = 0;
                seqPassCount     = 0;
                lastArpTranspose = 0;
                pingPongDir      = 1;
                oneShotDone      = false;
                lastStepWasTie   = false;
                pairBasePos      = 0.0;
                nextStepPos      = 0.0;
                nextEventPos     = 0.0;
                freeCursor       = 0.0;
                clipCursorPpq    = 0.0;
                seqKeyTriggered  = false;
                needsGridReset   = true;
                prevWasPlaying   = false;
                prevHostPlaying  = transport.isPlaying;
                prevLatch        = latchOn;
                prevPlaybackTr   = 0;
                prevClipPtr      = nullptr;
                activeAtomic.store (false, std::memory_order_relaxed);
                currentStepAtomic.store (-1, std::memory_order_relaxed);
                stepPhaseAtomic.store (0.0f, std::memory_order_relaxed);
                smoothModOutputs (numSamples);
                return outCount;
            }

            // 1. Procesar entrada MIDI del teclado (antes de generar eventos de este bloque)
            bool freshTrigger = false;
            int  firstTriggerOffset = 0;
            for (int i = 0; i < rawMidiCount; ++i)
            {
                const auto& ev = rawMidi[static_cast<size_t> (i)];
                if (ev.type == ArpEventType::NoteOn)
                {
                    const bool wasIdle = (physicalCount == 0);
                    if (latchOn && wasIdle)
                    {
                        latchedCount = 0;
                        releaseActiveNotes (std::max (0, ev.sampleOffset - 1), outEvents, outCount);
                    }
                    addHeldNote (ev.noteNumber, ev.velocity1);
                    if (wasIdle && ! freshTrigger)
                    {
                        freshTrigger = true;
                        firstTriggerOffset = std::clamp (static_cast<int> (ev.sampleOffset), 0, std::max (0, numSamples - 1));
                    }
                }
                else if (ev.type == ArpEventType::NoteOff)
                {
                    removePhysicalNote (ev.noteNumber);
                    if (! latchOn)
                        removeLatchedNote (ev.noteNumber);
                }
                else if (ev.type == ArpEventType::AllNotesOff)
                {
                    physicalCount   = 0;
                    latchedCount    = 0;
                    seqKeyTriggered = false;
                    pairIndex       = 0;
                    clipCursorPpq   = 0.0;
                    releaseActiveNotes (ev.sampleOffset, outEvents, outCount);
                }
            }

            // Liberacion limpia al desactivar Latch: conservar solo teclas fisicamente pulsadas
            if (prevLatch && ! latchOn)
            {
                int write = 0;
                for (int i = 0; i < latchedCount; ++i)
                {
                    const auto n = latchedOrder[static_cast<size_t> (i)];
                    bool held = false;
                    for (int p = 0; p < physicalCount; ++p)
                    {
                        if (physicalHeld[static_cast<size_t> (p)] == n)
                        {
                            held = true;
                            break;
                        }
                    }
                    if (held)
                        latchedOrder[static_cast<size_t> (write++)] = n;
                }
                latchedCount = write;
                if (latchedCount == 0)
                {
                    clipCursorPpq = 0.0;
                    releaseActiveNotes (0, outEvents, outCount);
                }
            }
            prevLatch = latchOn;

            rebuildSortedNotes();

            if (freshTrigger)
            {
                oneShotDone      = false;
                arpCursor        = 0;
                seqPassCount     = 0;
                lastArpTranspose = 0;

                if (isSeqMode)
                {
                    // En SEQ (incluido Playback .mid), pulsar una tecla SIEMPRE reinicia e inicia
                    // desde el principio en el sample exacto del NoteOn.
                    if (activeCount > 0)
                        releaseActiveNotes (std::max (0, firstTriggerOffset - 1), outEvents, outCount);
                    stepIndex       = 0;
                    pairIndex       = 0;
                    lastStepWasTie  = false;
                    clipCursorPpq   = 0.0;
                    seqKeyTriggered = true;
                    needsGridReset  = true;
                }
                else
                {
                    if (playMode == PlayMode::OneShot)
                        stepIndex = 0;
                    if (latchedCount == 1 && activeCount == 0)
                    {
                        pairIndex      = 0;
                        needsGridReset = true;
                    }
                }
            }

            // En Playback (.mid), al soltar la tecla (sin Latch), parar y volver al principio
            if (isPlaybackActive && seqKeyTriggered && latchedCount == 0)
            {
                if (activeCount > 0)
                    releaseActiveNotes (0, outEvents, outCount);
                seqKeyTriggered  = false;
                clipCursorPpq    = 0.0;
                freeCursor       = 0.0;
                prevWasPlaying   = false;
                needsGridReset   = true;
                prevPlaybackTr   = 0;
                prevHostPlaying  = transport.isPlaying;
                activeAtomic.store (false, std::memory_order_relaxed);
                currentStepAtomic.store (-1, std::memory_order_relaxed);
                stepPhaseAtomic.store (0.0f, std::memory_order_relaxed);
                smoothModOutputs (numSamples);
                return outCount;
            }

            // Transposicion en tiempo real para SEQ y Playback (.mid) (referencia C3 = MIDI 60 en Ableton Live)
            std::array<int, kMaxHeldNotes> seqTransposes {};
            int seqTransposeCount = 0;
            const int lastKeyTranspose = (latchedCount > 0)
                                         ? (static_cast<int> (latchedOrder[static_cast<size_t> (latchedCount - 1)]) - kRefNote)
                                         : 0;

            if (isSeqMode)
            {
                if (isSeqPoly && sortedCount > 0)
                {
                    for (int i = 0; i < sortedCount && seqTransposeCount < kMaxHeldNotes; ++i)
                        seqTransposes[static_cast<size_t> (seqTransposeCount++)] = static_cast<int> (sortedNotes[static_cast<size_t> (i)]) - kRefNote;
                }
                else
                {
                    seqTransposes[0] = lastKeyTranspose;
                    seqTransposeCount = 1;
                }
            }

            const bool hasNotes = isSeqMode
                                  ? (transport.isPlaying || latchedCount > 0)
                                  : (latchedCount > 0);

            if (! hasNotes)
            {
                if (activeCount > 0)
                    releaseActiveNotes (0, outEvents, outCount);
                prevWasPlaying   = false;
                prevHostPlaying  = transport.isPlaying;
                stepIndex        = 0;
                pairIndex        = 0;
                pairBasePos      = 0.0;
                nextStepPos      = 0.0;
                nextEventPos     = 0.0;
                arpCursor        = 0;
                seqPassCount     = 0;
                lastArpTranspose = 0;
                pingPongDir      = 1;
                oneShotDone      = false;
                seqKeyTriggered  = false;
                freeCursor       = 0.0;
                clipCursorPpq    = 0.0;
                prevPlaybackTr   = 0;
                prevClipPtr      = nullptr;
                activeAtomic.store (false, std::memory_order_relaxed);
                currentStepAtomic.store (-1, std::memory_order_relaxed);
                stepPhaseAtomic.store (0.0f, std::memory_order_relaxed);
                smoothModOutputs (numSamples);
                return outCount;
            }

            if (numSamples <= 0)
            {
                smoothModOutputs (numSamples);
                return outCount;
            }

            // 2. Determinar ventana de reloj de este bloque [blockStart, blockEnd)
            const double bpm = (transport.bpm > 1.0) ? transport.bpm : 120.0;
            const double stepUnit = syncOn ? stepLengthPpq (rateDiv, rateFeel) : 1.0;
            const double unitsPerSample = syncOn
                                          ? ((bpm / 60.0) / sampleRate)
                                          : (freeHz / sampleRate);
            const double blockSpan = static_cast<double> (numSamples) * unitsPerSample;

            // Si el transporte del host se detuvo y ya no hay teclas sostenidas, libera el anclaje
            if (prevHostPlaying && ! transport.isPlaying)
            {
                if (latchedCount == 0)
                {
                    seqKeyTriggered = false;
                    clipCursorPpq   = 0.0;
                    if (isPlaybackActive && activeCount > 0)
                        releaseActiveNotes (0, outEvents, outCount);
                }
                if (syncOn)
                    needsGridReset = true;
            }

            // Cuando SEQ fue disparado por tecla, usa un reloj interno a BPM exacto
            // para no sufrir retardo ni saltos respecto a la rejilla previa del DAW.
            const bool seqKeyClock = (isSeqMode && seqKeyTriggered);
            const bool useHostPpq  = (syncOn && transport.isPlaying && transport.hasPpq && ! seqKeyClock);

            double blockStart = 0.0;
            bool jumpedBack = false;

            if (useHostPpq)
            {
                blockStart = transport.ppqPosition;
                if (! prevHostPlaying || std::abs (blockStart - lastBlockEnd) > 2.0)
                    needsGridReset = true;
                else if (blockStart + 1.0e-4 < lastBlockEnd)
                    jumpedBack = true;
            }
            else
            {
                if (! prevWasPlaying || needsGridReset || (seqKeyClock && freshTrigger))
                    freeCursor = 0.0;
                blockStart = freeCursor;
                freeCursor += blockSpan;
            }

            prevHostPlaying = transport.isPlaying;
            const double blockEnd = blockStart + blockSpan;

            if (jumpedBack || needsGridReset || ! prevWasPlaying)
            {
                if (jumpedBack)
                {
                    releaseActiveNotes (0, outEvents, outCount);
                    stepIndex        = 0;
                    pairIndex        = 0;
                    arpCursor        = 0;
                    seqPassCount     = 0;
                    lastArpTranspose = 0;
                    oneShotDone      = false;
                    clipCursorPpq    = 0.0;
                }
                if (useHostPpq)
                {
                    const double gridIdx = std::floor (blockStart / stepUnit);
                    const double fracIntoStep = blockStart - gridIdx * stepUnit;
                    const bool fireNow = (fracIntoStep <= stepUnit * 0.05);
                    const int alignedIdx = static_cast<int> (gridIdx) + (fireNow ? 0 : 1);

                    pairIndex    = alignedIdx & 1;
                    nextEventPos = blockStart;
                    stepIndex    = (alignedIdx % numSteps + numSteps) % numSteps;
                    if (stepIndex < 0) stepIndex = 0;
                    nextStepPos  = fireNow ? blockStart : ((gridIdx + 1.0) * stepUnit);
                    pairBasePos  = ((alignedIdx & 1) != 0) ? ((static_cast<double> (alignedIdx) - 1.0) * stepUnit)
                                                           : (static_cast<double> (alignedIdx) * stepUnit);
                }
                else
                {
                    const double trigPos = (seqKeyClock && freshTrigger)
                                           ? (blockStart + static_cast<double> (firstTriggerOffset) * unitsPerSample)
                                           : blockStart;
                    pairIndex        = 0; // Reinicio CRITICO: evita que el paso 1 salte 2x stepUnit
                    pairBasePos      = trigPos;
                    nextStepPos      = trigPos;
                    nextEventPos     = trigPos;
                    stepIndex        = 0;
                    arpCursor        = 0;
                    seqPassCount     = 0;
                    lastArpTranspose = 0;
                    pingPongDir      = 1;
                    oneShotDone      = false;
                    lastStepWasTie   = false;
                }
                clipCursorPpq  = 0.0;
                prevPlaybackTr = lastKeyTranspose;
                needsGridReset = false;
            }

            prevWasPlaying = true;

            // 3. Modo Playback (.mid drag & drop, solo en SEQ)
            if (isPlaybackActive)
            {
                const MidiClipData* clip = clipSlot.getAudioPtr();
                if (clip == nullptr || clip->noteCount == 0)
                {
                    if (activeCount > 0)
                        releaseActiveNotes (0, outEvents, outCount);
                    prevClipPtr   = nullptr;
                    clipCursorPpq = 0.0;
                    lastBlockEnd  = blockEnd;
                    activeAtomic.store (false, std::memory_order_relaxed);
                    currentStepAtomic.store (-1, std::memory_order_relaxed);
                    stepPhaseAtomic.store (0.0f, std::memory_order_relaxed);
                    smoothModOutputs (numSamples);
                    return outCount;
                }

                // Si el clip fue editado/reemplazado, libera notas activas para evitar notas colgadas
                if (clip != prevClipPtr)
                {
                    if (activeCount > 0)
                        releaseActiveNotes (0, outEvents, outCount);
                    prevClipPtr = clip;
                }

                // Si la tecla de transposicion cambia en mitad del clip, libera las notas viejas
                // para evitar que ninguna nota del tono anterior quede colgada.
                if (lastKeyTranspose != prevPlaybackTr)
                {
                    if (activeCount > 0)
                        releaseActiveNotes (0, outEvents, outCount);
                    prevPlaybackTr = lastKeyTranspose;
                }

                processPlaybackClip (clip, blockStart, blockEnd, blockSpan, numSamples,
                                     useHostPpq, lastKeyTranspose + 12, outEvents, outCount);
                lastBlockEnd = blockEnd;
                activeAtomic.store (true, std::memory_order_relaxed);
                smoothModOutputs (numSamples);
                return outCount;
            }

            // 4. Primero disparar NoteOff pendientes dentro de este bloque (respetando sampleOffset)
            flushPendingNoteOffs (blockStart, blockEnd, blockSpan, numSamples, outEvents, outCount);

            // 5. Disparar pasos cuyo inicio caiga dentro de [blockStart, blockEnd)
            const double swingOffset = std::min (swing * 0.5, 0.45) * stepUnit;
            int guard = 0;
            while (nextStepPos < blockEnd && guard++ < 16)
            {
                const double rel = (blockSpan > 1.0e-12) ? ((nextStepPos - blockStart) / blockSpan) : 0.0;
                const int sampleOffset = std::clamp (static_cast<int> (std::llround (rel * numSamples)), 0, std::max (0, numSamples - 1));

                // Termina notas no-ligadas que debian caer exactamente en este borde
                flushPendingNoteOffs (blockStart, nextStepPos + 1.0e-9, blockSpan, numSamples, outEvents, outCount);

                if (! isSeqMode && playMode == PlayMode::OneShot && oneShotDone)
                {
                    // Ya termino la pasada; espera una nueva tecla
                }
                else
                {
                    const int playStepIdx = std::clamp (stepIndex, 0, numSteps - 1);
                    const auto& step = pattern.steps[static_cast<size_t> (playStepIdx)];
                    targetVelo1 = step.velo1;
                    targetVelo2 = step.velo2;
                    currentStepAtomic.store (playStepIdx, std::memory_order_relaxed);

                    const double nextStart    = computeNextStepStart (playStepIdx, stepUnit, swingOffset);
                    const double baseDuration = std::max (stepUnit * 0.02, (nextStart - nextStepPos) * gateLen);
                    const double noteEnd      = nextStepPos + baseDuration;

                    const bool passProb    = (step.probability >= 0.999f) || (nextRandomFloat() <= step.probability);
                    const bool prevWasTied = lastStepWasTie;
                    const bool thisStepTie = step.active && step.tie;

                    // Look-ahead para que SLIDE mantenga la nota anterior hasta el borde aunque LENGTH sea < 100%
                    bool nextHasSlide = false;
                    const bool atOneShotEnd = (! isSeqMode && playMode == PlayMode::OneShot && playStepIdx >= numSteps - 1);
                    if (! atOneShotEnd)
                    {
                        const int nextStepIdx = (numSteps > 1) ? ((playStepIdx + 1) % numSteps) : 0;
                        const auto& nextStep = pattern.steps[static_cast<size_t> (nextStepIdx)];
                        nextHasSlide = nextStep.active && nextStep.slide && (! isSeqMode || nextStep.noteCount > 0);
                    }
                    const bool holdForNext = thisStepTie || nextHasSlide;

                    // Fallback de 65 ms si SLIDE del paso esta encendido pero el slider esta en 0 ms
                    float effectiveSlideSec = -1.0f;
                    if (step.slide)
                        effectiveSlideSec = (slideSec > 0.001f) ? slideSec : 0.065f;
                    else if (prevWasTied && slideSec > 0.001f)
                        effectiveSlideSec = slideSec;

                    if (isSeqMode)
                    {
                        if (step.active && step.noteCount > 0 && passProb)
                        {
                            const int seqOctOffset = (octaves > 1) ? ((seqPassCount % octaves) * 12) : 0;
                            emitSeqStep (step, seqTransposes, seqTransposeCount, seqOctOffset, sampleOffset,
                                         nextStepPos, stepUnit, baseDuration,
                                         prevWasTied, holdForNext, effectiveSlideSec,
                                         outEvents, outCount);
                            lastStepWasTie = thisStepTie;
                        }
                        else if (prevWasTied && step.tie)
                        {
                            // Extiende la nota ligada sobre pasos vacios con barra TIE activa
                            for (int i = 0; i < activeCount; ++i)
                            {
                                activeNotes[static_cast<size_t> (i)].endPos = noteEnd;
                                activeNotes[static_cast<size_t> (i)].tied   = true;
                            }
                            lastStepWasTie = true;
                        }
                        else
                        {
                            // En SEQ los pasos vacios NO cortan notas estiradas (lengthSteps > 1)
                            // Solo se sueltan notas ligadas si la cadena TIE termino aqui
                            if (prevWasTied)
                            {
                                for (int i = 0; i < activeCount; ++i)
                                    activeNotes[static_cast<size_t> (i)].tied = false;
                            }
                            lastStepWasTie = false;
                        }
                    }
                    else
                    {
                        if (step.active && passProb)
                        {
                            emitArpStep (step, playMode, octaves, sampleOffset, noteEnd,
                                         prevWasTied, holdForNext, effectiveSlideSec,
                                         outEvents, outCount);
                            lastStepWasTie = thisStepTie;
                        }
                        else if (prevWasTied && step.tie)
                        {
                            for (int i = 0; i < activeCount; ++i)
                            {
                                activeNotes[static_cast<size_t> (i)].endPos = noteEnd;
                                activeNotes[static_cast<size_t> (i)].tied   = true;
                            }
                            lastStepWasTie = true;
                        }
                        else
                        {
                            if (prevWasTied || activeCount > 0)
                                releaseActiveNotes (sampleOffset, outEvents, outCount);
                            lastStepWasTie = false;
                        }
                    }

                    // Avanza indice de paso (SEQ siempre lineal; ARP respeta OneShot)
                    stepIndex = playStepIdx + 1;
                    if (stepIndex >= numSteps)
                    {
                        if (! isSeqMode && playMode == PlayMode::OneShot)
                        {
                            oneShotDone = true;
                            stepIndex   = numSteps - 1;
                        }
                        else
                        {
                            stepIndex = 0;
                            if (isSeqMode)
                                ++seqPassCount;
                        }
                    }
                }

                // Avanza reloj del siguiente paso con swing exacto
                const int nextIdx = (pairIndex & 1) == 0 ? 1 : 0;
                if (nextIdx == 1)
                {
                    nextStepPos = pairBasePos + stepUnit + swingOffset;
                    pairIndex = 1;
                }
                else
                {
                    pairBasePos += 2.0 * stepUnit;
                    nextStepPos = pairBasePos;
                    pairIndex = 0;
                }
            }

            // Fase fraccional dentro del paso actual para el playhead visual
            const double prevStart = (pairIndex == 1) ? pairBasePos : (pairBasePos - stepUnit + swingOffset);
            const double span = std::max (1.0e-6, nextStepPos - prevStart);
            const float phase = static_cast<float> (std::clamp ((blockEnd - prevStart) / span, 0.0, 1.0));
            stepPhaseAtomic.store (phase, std::memory_order_relaxed);
            activeAtomic.store (true, std::memory_order_relaxed);

            lastBlockEnd = blockEnd;
            smoothModOutputs (numSamples);
            return outCount;
        }
private:
        struct ActiveNote
        {
            std::uint8_t note   = 60;
            double       endPos = 0.0;
            bool         tied   = false;
        };

        static bool readBool (const std::atomic<float>* p, bool def) noexcept
        {
            return (p != nullptr) ? (p->load (std::memory_order_relaxed) > 0.5f) : def;
        }

        static float readFloat (const std::atomic<float>* p, float def) noexcept
        {
            return (p != nullptr) ? p->load (std::memory_order_relaxed) : def;
        }

        static int readInt (const std::atomic<float>* p, int lo, int hi, int def) noexcept
        {
            if (p == nullptr)
                return def;
            return std::clamp (static_cast<int> (std::lround (p->load (std::memory_order_relaxed))), lo, hi);
        }

        float nextRandomFloat() noexcept
        {
            rngState ^= rngState << 13;
            rngState ^= rngState >> 17;
            rngState ^= rngState << 5;
            return static_cast<float> (rngState & 0x00FFFFFFu) / static_cast<float> (0x01000000u);
        }

        void resetRuntime() noexcept
        {
            physicalCount      = 0;
            latchedCount       = 0;
            sortedCount        = 0;
            activeCount        = 0;
            stepIndex          = 0;
            pairIndex          = 0;
            arpCursor          = 0;
            seqPassCount       = 0;
            lastArpTranspose   = 0;
            pingPongDir        = 1;
            oneShotDone        = false;
            lastStepWasTie     = false;
            prevLatch          = false;
            prevWasPlaying     = false;
            prevHostPlaying    = false;
            prevIsSeqMode      = false;
            prevIsPlaybackMode = false;
            prevPlaybackTr     = 0;
            prevClipPtr        = nullptr;
            seqKeyTriggered    = false;
            needsGridReset     = true;
            pairBasePos        = 0.0;
            nextStepPos        = 0.0;
            nextEventPos       = 0.0;
            freeCursor         = 0.0;
            lastBlockEnd       = 0.0;
            clipCursorPpq      = 0.0;
            modOut             = ArpModOutputs{};
            targetVelo1        = 0.85f;
            targetVelo2        = 0.50f;
            currentStepAtomic.store (-1, std::memory_order_relaxed);
            stepPhaseAtomic.store (0.0f, std::memory_order_relaxed);
            activeAtomic.store (false, std::memory_order_relaxed);
        }

        void addHeldNote (std::uint8_t note, float vel) noexcept
        {
            noteVelocities[note] = vel;

            bool foundPhys = false;
            for (int i = 0; i < physicalCount; ++i)
                if (physicalHeld[static_cast<size_t> (i)] == note) { foundPhys = true; break; }
            if (! foundPhys && physicalCount < kMaxHeldNotes)
                physicalHeld[static_cast<size_t> (physicalCount++)] = note;

            // Mueve la nota pulsada al final para que siempre controle la transposicion en SEQ Mono / Playback
            int foundLatchIdx = -1;
            for (int i = 0; i < latchedCount; ++i)
            {
                if (latchedOrder[static_cast<size_t> (i)] == note)
                {
                    foundLatchIdx = i;
                    break;
                }
            }
            if (foundLatchIdx >= 0)
            {
                for (int j = foundLatchIdx; j + 1 < latchedCount; ++j)
                    latchedOrder[static_cast<size_t> (j)] = latchedOrder[static_cast<size_t> (j + 1)];
                latchedOrder[static_cast<size_t> (latchedCount - 1)] = note;
            }
            else if (latchedCount < kMaxHeldNotes)
            {
                latchedOrder[static_cast<size_t> (latchedCount++)] = note;
            }
        }

        void removePhysicalNote (std::uint8_t note) noexcept
        {
            for (int i = 0; i < physicalCount; ++i)
            {
                if (physicalHeld[static_cast<size_t> (i)] == note)
                {
                    for (int j = i; j + 1 < physicalCount; ++j)
                        physicalHeld[static_cast<size_t> (j)] = physicalHeld[static_cast<size_t> (j + 1)];
                    --physicalCount;
                    return;
                }
            }
        }

        void removeLatchedNote (std::uint8_t note) noexcept
        {
            for (int i = 0; i < latchedCount; ++i)
            {
                if (latchedOrder[static_cast<size_t> (i)] == note)
                {
                    for (int j = i; j + 1 < latchedCount; ++j)
                        latchedOrder[static_cast<size_t> (j)] = latchedOrder[static_cast<size_t> (j + 1)];
                    --latchedCount;
                    return;
                }
            }
        }

        void rebuildSortedNotes() noexcept
        {
            sortedCount = latchedCount;
            for (int i = 0; i < sortedCount; ++i)
                sortedNotes[static_cast<size_t> (i)] = latchedOrder[static_cast<size_t> (i)];
            std::sort (sortedNotes.begin(), sortedNotes.begin() + sortedCount);
        }

        double computeNextStepStart (int, double stepUnit, double swingOffset) const noexcept
        {
            if ((pairIndex & 1) == 0)
                return pairBasePos + stepUnit + swingOffset;
            return pairBasePos + 2.0 * stepUnit;
        }

        void pushEvent (std::array<ArpEvent, kMaxArpEvents>& out, int& count, const ArpEvent& ev) const noexcept
        {
            if (count < kMaxArpEvents)
                out[static_cast<size_t> (count++)] = ev;
        }

        void trackActiveNote (std::uint8_t note, double endPos, bool tied) noexcept
        {
            for (int i = 0; i < activeCount; ++i)
            {
                if (activeNotes[static_cast<size_t> (i)].note == note)
                {
                    activeNotes[static_cast<size_t> (i)].endPos = endPos;
                    activeNotes[static_cast<size_t> (i)].tied   = tied;
                    return;
                }
            }
            if (activeCount < kMaxHeldNotes)
                activeNotes[static_cast<size_t> (activeCount++)] = { note, endPos, tied };
        }

        void untrackActiveNote (std::uint8_t note) noexcept
        {
            for (int i = 0; i < activeCount; ++i)
            {
                if (activeNotes[static_cast<size_t> (i)].note == note)
                {
                    for (int j = i; j + 1 < activeCount; ++j)
                        activeNotes[static_cast<size_t> (j)] = activeNotes[static_cast<size_t> (j + 1)];
                    --activeCount;
                    return;
                }
            }
        }

        void releaseActiveNotes (int sampleOffset,
                                 std::array<ArpEvent, kMaxArpEvents>& out,
                                 int& count) noexcept
        {
            for (int i = 0; i < activeCount; ++i)
            {
                ArpEvent off;
                off.type         = ArpEventType::NoteOff;
                off.sampleOffset = sampleOffset;
                off.noteNumber   = activeNotes[static_cast<size_t> (i)].note;
                off.channel      = 0;
                off.arpIndex     = static_cast<std::uint8_t> (arpIndex + 1);
                pushEvent (out, count, off);
            }
            activeCount    = 0;
            lastStepWasTie = false;
        }

        void flushPendingNoteOffs (double blockStart, double cutoffPos, double blockSpan, int numSamples,
                                   std::array<ArpEvent, kMaxArpEvents>& out, int& count) noexcept
        {
            int write = 0;
            for (int i = 0; i < activeCount; ++i)
            {
                const auto& an = activeNotes[static_cast<size_t> (i)];
                if (! an.tied && an.endPos <= cutoffPos)
                {
                    const double rel = (blockSpan > 1.0e-12) ? ((an.endPos - blockStart) / blockSpan) : 0.0;
                    ArpEvent off;
                    off.type         = ArpEventType::NoteOff;
                    off.sampleOffset = std::clamp (static_cast<int> (std::llround (rel * numSamples)), 0, std::max (0, numSamples - 1));
                    off.noteNumber   = an.note;
                    off.channel      = 0;
                    off.arpIndex     = static_cast<std::uint8_t> (arpIndex + 1);
                    pushEvent (out, count, off);
                }
                else
                {
                    activeNotes[static_cast<size_t> (write++)] = an;
                }
            }
            activeCount = write;
        }

        int buildExpandedNotes (std::array<std::uint8_t, 128>& dst, int octaves, bool usePlayedOrder) const noexcept
        {
            const auto& src = usePlayedOrder ? latchedOrder : sortedNotes;
            int out = 0;
            for (int oct = 0; oct < octaves; ++oct)
            {
                for (int i = 0; i < sortedCount; ++i)
                {
                    const int n = static_cast<int> (src[static_cast<size_t> (i)]) + oct * 12;
                    if (n >= 0 && n <= 127 && out < 128)
                        dst[static_cast<size_t> (out++)] = static_cast<std::uint8_t> (n);
                }
            }
            return out;
        }

        int pickNextArpNoteIndex (PlayMode mode, int total) noexcept
        {
            if (total <= 1)
                return 0;

            switch (mode)
            {
                case PlayMode::Down:
                    return (total - 1) - (arpCursor++ % total);

                case PlayMode::UpDown:
                {
                    const int period = 2 * (total - 1);
                    const int p = arpCursor++ % period;
                    return (p < total) ? p : (period - p);
                }

                case PlayMode::Random:
                    return static_cast<int> (nextRandomFloat() * static_cast<float> (total)) % total;

                case PlayMode::Converge:
                {
                    const int p = arpCursor++ % total;
                    return ((p & 1) == 0) ? (p / 2) : (total - 1 - p / 2);
                }

                case PlayMode::Diverge:
                {
                    const int center = total / 2;
                    const int p = arpCursor++ % total;
                    const int offset = (p + 1) / 2;
                    const int idx = ((p & 1) == 0) ? (center - offset) : (center + offset);
                    return std::clamp (idx, 0, total - 1);
                }

                case PlayMode::PinkyUp:
                {
                    const int pairs = std::max (1, total - 1);
                    const int p = arpCursor++ % (pairs * 2);
                    return ((p & 1) == 0) ? (p / 2) : (total - 1);
                }

                case PlayMode::Up:
                case PlayMode::AsPlayed:
                case PlayMode::OneShot:
                default:
                    return arpCursor++ % total;
            }
        }

        void emitNoteWithTieSlide (std::uint8_t note, float vel1, float vel2,
                                   int sampleOffset, double endPos,
                                   bool prevTied, bool holdForNext, float slideSec,
                                   bool allowTieSustain,
                                   std::array<ArpEvent, kMaxArpEvents>& out, int& count) noexcept
        {
            // Mismo tono ligado (sin SLIDE ni cambio de transposicion) -> continuar sin retrigger
            if (prevTied && allowTieSustain && slideSec <= 0.0f)
            {
                for (int i = 0; i < activeCount; ++i)
                {
                    if (activeNotes[static_cast<size_t> (i)].note == note)
                    {
                        activeNotes[static_cast<size_t> (i)].endPos = endPos;
                        activeNotes[static_cast<size_t> (i)].tied   = holdForNext;
                        return;
                    }
                }
            }

            // Cambio de nota con TIE/SLIDE -> transicion Legato (pitch glide sin cortar envolvente)
            if ((prevTied || slideSec > 0.0f) && activeCount > 0)
            {
                const std::uint8_t prevNote = activeNotes[0].note;
                activeNotes[0] = { note, endPos, holdForNext };
                for (int i = 1; i < activeCount; ++i)
                {
                    ArpEvent off;
                    off.type         = ArpEventType::NoteOff;
                    off.sampleOffset = sampleOffset;
                    off.noteNumber   = activeNotes[static_cast<size_t> (i)].note;
                    off.channel      = 0;
                    off.arpIndex     = static_cast<std::uint8_t> (arpIndex + 1);
                    pushEvent (out, count, off);
                }
                activeCount = 1;
                if (prevNote != note || slideSec > 0.0f)
                {
                    ArpEvent leg;
                    leg.type         = ArpEventType::Legato;
                    leg.sampleOffset = sampleOffset;
                    leg.noteNumber   = note;
                    leg.velocity1    = vel1;
                    leg.velocity2    = vel2;
                    leg.slideTimeSec = (slideSec >= 0.0f) ? slideSec : 0.04f;
                    leg.arpIndex     = static_cast<std::uint8_t> (arpIndex + 1);
                    pushEvent (out, count, leg);
                }
                return;
            }

            // Disparo normal
            ArpEvent on;
            on.type         = ArpEventType::NoteOn;
            on.sampleOffset = sampleOffset;
            on.noteNumber   = note;
            on.velocity1    = vel1;
            on.velocity2    = vel2;
            on.slideTimeSec = slideSec;
            on.arpIndex     = static_cast<std::uint8_t> (arpIndex + 1);
            pushEvent (out, count, on);
            trackActiveNote (note, endPos, holdForNext);
        }

        void emitArpStep (const ArpStep& step, PlayMode mode, int octaves,
                          int sampleOffset, double endPos,
                          bool prevTied, bool holdForNext, float slideSec,
                          std::array<ArpEvent, kMaxArpEvents>& out, int& count) noexcept
        {
            std::array<std::uint8_t, 128> expanded {};
            const int total = buildExpandedNotes (expanded, octaves, mode == PlayMode::AsPlayed);
            if (total == 0)
                return;

            const int stepTr = static_cast<int> (step.arpTranspose);
            const bool allowTieSustain = (stepTr == lastArpTranspose);
            lastArpTranspose = stepTr;

            if (mode == PlayMode::Chord)
            {
                if (prevTied && allowTieSustain && slideSec <= 0.0f && activeCount > 0)
                {
                    for (int i = 0; i < activeCount; ++i)
                    {
                        activeNotes[static_cast<size_t> (i)].endPos = endPos;
                        activeNotes[static_cast<size_t> (i)].tied   = holdForNext;
                    }
                    return;
                }
                const int maxChord = std::min (total, 8);
                for (int i = 0; i < maxChord; ++i)
                {
                    const auto baseNote = expanded[static_cast<size_t> (i)];
                    const auto nn = static_cast<std::uint8_t> (std::clamp (static_cast<int> (baseNote) + stepTr, 0, 127));
                    const float v1 = std::clamp (step.velo1 * noteVelocities[baseNote % 128], 0.05f, 1.0f);
                    ArpEvent on;
                    on.type         = ArpEventType::NoteOn;
                    on.sampleOffset = sampleOffset;
                    on.noteNumber   = nn;
                    on.velocity1    = v1;
                    on.velocity2    = step.velo2;
                    on.slideTimeSec = slideSec;
                    on.arpIndex     = static_cast<std::uint8_t> (arpIndex + 1);
                    pushEvent (out, count, on);
                    trackActiveNote (nn, endPos, holdForNext);
                }
                return;
            }

            const int pick = pickNextArpNoteIndex (mode, total);
            const std::uint8_t baseNote = expanded[static_cast<size_t> (pick)];
            const std::uint8_t nn = static_cast<std::uint8_t> (std::clamp (static_cast<int> (baseNote) + stepTr, 0, 127));
            const float v1 = std::clamp (step.velo1 * noteVelocities[baseNote % 128], 0.05f, 1.0f);
            emitNoteWithTieSlide (nn, v1, step.velo2, sampleOffset, endPos,
                                  prevTied, holdForNext, slideSec, allowTieSustain,
                                  out, count);
        }

        void emitSeqStep (const ArpStep& step,
                          const std::array<int, kMaxHeldNotes>& transposes,
                          int transposeCount,
                          int octOffset,
                          int sampleOffset,
                          double stepStartPos, double stepUnit, double baseDuration,
                          bool prevTied, bool holdForNext, float slideSec,
                          std::array<ArpEvent, kMaxArpEvents>& out, int& count) noexcept
        {
            if (step.noteCount == 0 || transposeCount <= 0)
                return;

            // 1 nota en el paso y 1 sola tecla activa -> conserva Slide/Legato monofonico
            if (transposeCount == 1 && step.noteCount == 1)
            {
                const auto& slot = step.notes[0];
                if (slot.note >= 0)
                {
                    const int lenSteps = std::clamp (static_cast<int> (slot.lengthSteps), 1, kMaxSteps);
                    const double noteEnd = stepStartPos + static_cast<double> (lenSteps - 1) * stepUnit + baseDuration;
                    const auto nn = static_cast<std::uint8_t> (std::clamp (static_cast<int> (slot.note) + transposes[0] + octOffset, 0, 127));
                    const float v1 = std::clamp (step.velo1 * (static_cast<float> (slot.velocity) / 127.0f), 0.05f, 1.0f);
                    emitNoteWithTieSlide (nn, v1, step.velo2, sampleOffset, noteEnd,
                                          prevTied, holdForNext, slideSec, true,
                                          out, count);
                }
                return;
            }

            // Paso polifonico (acorde en el grid y/o multiples teclas en modo SEQ Poly)
            std::uint64_t emittedLo = 0;
            std::uint64_t emittedHi = 0;

            for (int t = 0; t < transposeCount; ++t)
            {
                const int tr = transposes[static_cast<size_t> (t)] + octOffset;
                for (std::uint8_t k = 0; k < step.noteCount; ++k)
                {
                    const auto& slot = step.notes[k];
                    if (slot.note < 0)
                        continue;

                    const int lenSteps = std::clamp (static_cast<int> (slot.lengthSteps), 1, kMaxSteps);
                    const double noteEnd = stepStartPos + static_cast<double> (lenSteps - 1) * stepUnit + baseDuration;
                    const int clampedNote = std::clamp (static_cast<int> (slot.note) + tr, 0, 127);

                    // Evita disparar la misma nota MIDI dos veces en el mismo paso
                    if (clampedNote < 64)
                    {
                        const std::uint64_t bit = (std::uint64_t{1} << clampedNote);
                        if ((emittedLo & bit) != 0)
                            continue;
                        emittedLo |= bit;
                    }
                    else
                    {
                        const std::uint64_t bit = (std::uint64_t{1} << (clampedNote - 64));
                        if ((emittedHi & bit) != 0)
                            continue;
                        emittedHi |= bit;
                    }

                    const auto nn = static_cast<std::uint8_t> (clampedNote);

                    // Si esa misma nota ya suena por TIE sin SLIDE, prolongala sin retrigger
                    if (prevTied && slideSec <= 0.0f)
                    {
                        bool extended = false;
                        for (int i = 0; i < activeCount; ++i)
                        {
                            if (activeNotes[static_cast<size_t> (i)].note == nn)
                            {
                                activeNotes[static_cast<size_t> (i)].endPos = noteEnd;
                                activeNotes[static_cast<size_t> (i)].tied   = holdForNext;
                                extended = true;
                                break;
                            }
                        }
                        if (extended)
                            continue;
                    }

                    const float v1 = std::clamp (step.velo1 * (static_cast<float> (slot.velocity) / 127.0f), 0.05f, 1.0f);
                    ArpEvent on;
                    on.type         = ArpEventType::NoteOn;
                    on.sampleOffset = sampleOffset;
                    on.noteNumber   = nn;
                    on.velocity1    = v1;
                    on.velocity2    = step.velo2;
                    on.slideTimeSec = slideSec;
                    on.arpIndex     = static_cast<std::uint8_t> (arpIndex + 1);
                    pushEvent (out, count, on);
                    trackActiveNote (nn, noteEnd, holdForNext);
                }
            }
        }

        void processPlaybackClip (const MidiClipData* clip,
                                  double blockStart, double blockEnd, double blockSpan, int numSamples,
                                  bool useHostPpq, int transposeSemitones,
                                  std::array<ArpEvent, kMaxArpEvents>& out, int& count) noexcept
        {
            const double len = std::max (0.25, clip->loopLengthPpq);
            const double curStart = useHostPpq ? std::fmod (blockStart, len) : clipCursorPpq;
            const double curEnd   = curStart + blockSpan;

            auto emitWindow = [&] (double wStart, double wEnd, double offsetFromBlockStart)
            {
                // 1) Primero NoteOff (para que notas consecutivas del mismo tono no se solapen)
                for (int i = 0; i < clip->noteCount; ++i)
                {
                    const auto& n = clip->notes[static_cast<size_t> (i)];
                    if (n.endPpq >= wStart && n.endPpq < wEnd)
                    {
                        const auto nn = static_cast<std::uint8_t> (std::clamp (static_cast<int> (n.note) + transposeSemitones, 0, 127));
                        const double rel = (blockSpan > 1.0e-12) ? ((offsetFromBlockStart + (n.endPpq - wStart)) / blockSpan) : 0.0;
                        ArpEvent off;
                        off.type         = ArpEventType::NoteOff;
                        off.sampleOffset = std::clamp (static_cast<int> (std::llround (rel * numSamples)), 0, std::max (0, numSamples - 1));
                        off.noteNumber   = nn;
                        off.channel      = 0;
                        off.arpIndex     = static_cast<std::uint8_t> (arpIndex + 1);
                        pushEvent (out, count, off);
                        untrackActiveNote (nn);
                    }
                }

                // 2) Despues NoteOn con registro en activeNotes para liberacion garantizada
                for (int i = 0; i < clip->noteCount; ++i)
                {
                    const auto& n = clip->notes[static_cast<size_t> (i)];
                    if (n.endPpq <= n.startPpq)
                        continue;
                    if (n.startPpq >= wStart && n.startPpq < wEnd)
                    {
                        const auto nn = static_cast<std::uint8_t> (std::clamp (static_cast<int> (n.note) + transposeSemitones, 0, 127));
                        const double rel = (blockSpan > 1.0e-12) ? ((offsetFromBlockStart + (n.startPpq - wStart)) / blockSpan) : 0.0;
                        ArpEvent on;
                        on.type         = ArpEventType::NoteOn;
                        on.sampleOffset = std::clamp (static_cast<int> (std::llround (rel * numSamples)), 0, std::max (0, numSamples - 1));
                        on.noteNumber   = nn;
                        on.velocity1    = n.velocity;
                        on.velocity2    = targetVelo2;
                        on.arpIndex     = static_cast<std::uint8_t> (arpIndex + 1);
                        pushEvent (out, count, on);
                        trackActiveNote (nn, 1.0e12, false);
                        targetVelo1 = n.velocity;
                    }
                }
            };

            if (curEnd <= len)
            {
                emitWindow (curStart, curEnd, 0.0);
                clipCursorPpq = curEnd;
            }
            else
            {
                const double firstSpan = len - curStart;
                const double wrapRel = (blockSpan > 1.0e-12) ? (firstSpan / blockSpan) : 0.0;
                const int wrapOffset = std::clamp (static_cast<int> (std::llround (wrapRel * numSamples)), 0, std::max (0, numSamples - 1));
                emitWindow (curStart, len, 0.0);
                // Al reiniciar el bucle del clip, suelta cualquier nota que siguiera activa
                if (activeCount > 0)
                    releaseActiveNotes (wrapOffset, out, count);
                emitWindow (0.0, curEnd - len, firstSpan);
                clipCursorPpq = std::fmod (curEnd, len);
            }

            const float normPhase = static_cast<float> (std::clamp (clipCursorPpq / len, 0.0, 1.0));
            stepPhaseAtomic.store (normPhase, std::memory_order_relaxed);
            currentStepAtomic.store (static_cast<int> (normPhase * 16.0f) % 16, std::memory_order_relaxed);
            juce::ignoreUnused (blockEnd);
        }

        void smoothModOutputs (int numSamples) noexcept
        {
            const float alpha = 1.0f - std::exp (-static_cast<float> (std::max (1, numSamples)) / static_cast<float> (0.002 * sampleRate));
            modOut.velo1 += (targetVelo1 - modOut.velo1) * alpha;
            modOut.velo2 += (targetVelo2 - modOut.velo2) * alpha;
        }

        int arpIndex = 0;
        double sampleRate = 44100.0;

        ArpParamPtrs params;
        ArpPatternBank uiArpBank;
        ArpPatternBank uiSeqBank;
        ArpBankTripleBuffer tripleArpBank;
        ArpBankTripleBuffer tripleSeqBank;
        MidiClipSlot clipSlot;

        std::array<std::uint8_t, kMaxHeldNotes> physicalHeld {};
        int physicalCount = 0;
        std::array<std::uint8_t, kMaxHeldNotes> latchedOrder {};
        int latchedCount = 0;
        std::array<std::uint8_t, kMaxHeldNotes> sortedNotes {};
        int sortedCount = 0;
        std::array<float, 128> noteVelocities {};

        std::array<ActiveNote, kMaxHeldNotes> activeNotes {};
        int activeCount = 0;

        int    stepIndex          = 0;
        int    arpCursor          = 0;
        int    seqPassCount       = 0;
        int    lastArpTranspose   = 0;
        int    pingPongDir        = 1;
        int    pairIndex          = 0;
        bool   oneShotDone        = false;
        bool   lastStepWasTie     = false;
        bool   prevLatch          = false;
        bool   prevWasPlaying     = false;
        bool   prevHostPlaying    = false;
        bool   prevIsSeqMode      = false;
        bool   prevIsPlaybackMode = false;
        int    prevPlaybackTr     = 0;
        const MidiClipData* prevClipPtr = nullptr;
        bool   seqKeyTriggered    = false;
        bool   needsGridReset     = true;

        double pairBasePos   = 0.0;
        double nextStepPos   = 0.0;
        double nextEventPos  = 0.0;
        double freeCursor    = 0.0;
        double lastBlockEnd  = 0.0;
        double clipCursorPpq = 0.0;

        std::uint32_t rngState = 0x12345678u;

        float targetVelo1 = 0.85f;
        float targetVelo2 = 0.50f;
        ArpModOutputs modOut {};

        std::atomic<int>   currentStepAtomic { -1 };
        std::atomic<float> stepPhaseAtomic   { 0.0f };
        std::atomic<bool>  activeAtomic      { false };
    };
}
