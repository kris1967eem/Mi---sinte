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
        explicit ArpEngine (int idx = 0) : arpIndex (idx)
        {
            uiArpBank.initDefaults();
            uiSeqBank.initDefaults();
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

        // --- API hilo de mensajes: bancos INDEPENDIENTES para ARP y SEQ ---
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
            if (isSeq) tripleSeqBank.publish (uiSeqBank);
            else       tripleArpBank.publish (uiArpBank);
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

        // Reset deja los grids COMPLETAMENTE VACIOS (sin arpegios ni lineas por defecto)
        void resetBank() noexcept
        {
            clearAllBanks();
        }

        void loadDefaultTemplateFor (bool isSeq) noexcept
        {
            auto& bank = getEditableBankFor (isSeq);
            bank.initDefaults();
            commitBankFor (isSeq);
        }

        bool loadMidiClip (const juce::File& file)
        {
            auto clip = MidiClipData::loadFromFile (file);
            if (clip == nullptr)
                return false;
            clipSlot.publish (std::move (clip));
            return true;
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

            const bool enabled    = readBool (params.on, true);
            const auto engineMode = static_cast<EngineMode> (readInt (params.engine, 0, 1, 0));
            const auto playMode   = static_cast<PlayMode>   (readInt (params.mode, 0, static_cast<int> (PlayMode::Count) - 1, 0));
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
            const bool isSeqMode  = (engineMode == EngineMode::Seq);

            // Al alternar en vivo entre ARP y SEQ, apaga limpiamente notas anteriores
            if (isSeqMode != prevIsSeqMode)
            {
                if (activeCount > 0)
                    releaseActiveNotes (0, outEvents, outCount);
                prevIsSeqMode    = isSeqMode;
                lastStepWasTie   = false;
                lastArpTranspose = 0;
            }

            const auto& bank    = isSeqMode ? tripleSeqBank.acquireLatest()
                                            : tripleArpBank.acquireLatest();
            const auto& pattern = bank.slots[static_cast<size_t> (slotIdx)];

            // 1. Procesar entrada MIDI del teclado
            bool freshTrigger = false;
            for (int i = 0; i < rawMidiCount; ++i)
            {
                const auto& ev = rawMidi[static_cast<size_t> (i)];
                if (ev.type == ArpEventType::NoteOn)
                {
                    const bool wasIdle = (physicalCount == 0);
                    if (latchOn && wasIdle)
                    {
                        latchedCount = 0;
                        releaseActiveNotes (ev.sampleOffset, outEvents, outCount);
                    }
                    addHeldNote (ev.noteNumber, ev.velocity1);
                    if (wasIdle)
                        freshTrigger = true;
                }
                else if (ev.type == ArpEventType::NoteOff)
                {
                    removePhysicalNote (ev.noteNumber);
                    if (! latchOn)
                        removeLatchedNote (ev.noteNumber);
                }
                else if (ev.type == ArpEventType::AllNotesOff)
                {
                    physicalCount = 0;
                    latchedCount  = 0;
                    releaseActiveNotes (ev.sampleOffset, outEvents, outCount);
                }
            }

            if (prevLatch && ! latchOn && physicalCount == 0)
            {
                latchedCount = 0;
                releaseActiveNotes (0, outEvents, outCount);
            }
            prevLatch = latchOn;

            if (! enabled)
            {
                if (activeCount > 0)
                    releaseActiveNotes (0, outEvents, outCount);
                activeAtomic.store (false, std::memory_order_relaxed);
                currentStepAtomic.store (-1, std::memory_order_relaxed);
                smoothModOutputs (numSamples);
                return outCount;
            }

            rebuildSortedNotes();

            if (freshTrigger)
            {
                oneShotDone  = false;
                arpCursor    = 0;
                seqPassCount = 0;
                stepIndex    = 0;
                if (latchedCount == 1 && activeCount == 0)
                    needsGridReset = true;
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
                arpCursor        = 0;
                seqPassCount     = 0;
                oneShotDone      = false;
                lastStepWasTie   = false;
                lastArpTranspose = 0;
                activeAtomic.store (false, std::memory_order_relaxed);
                currentStepAtomic.store (-1, std::memory_order_relaxed);
                stepPhaseAtomic.store (0.0f, std::memory_order_relaxed);
                smoothModOutputs (numSamples);
                return outCount;
            }

            // Transposicion de teclado en modo SEQ: C3 (MIDI 48) = tono original dibujado (0 semitonos)
            const int seqKeyTranspose = (isSeqMode && latchedCount > 0)
                                        ? (static_cast<int> (latchedOrder[static_cast<size_t> (latchedCount - 1)]) - 48)
                                        : 0;

            // 2. Determinar ventana de reloj [blockStart, blockEnd)
            const double bpm = (transport.bpm > 1.0) ? transport.bpm : 120.0;
            const double stepUnit = syncOn ? stepLengthPpq (rateDiv, rateFeel) : 1.0;
            const double unitsPerSample = syncOn
                                          ? ((bpm / 60.0) / sampleRate)
                                          : (freeHz / sampleRate);
            const double blockSpan = static_cast<double> (numSamples) * unitsPerSample;

            double blockStart = 0.0;
            bool jumpedBack = false;

            if (syncOn && transport.isPlaying && transport.hasPpq)
            {
                blockStart = transport.ppqPosition;
                if (! prevHostPlaying || std::abs (blockStart - lastBlockEnd) > 2.0)
                    needsGridReset = true;
                else if (blockStart + 1.0e-4 < lastBlockEnd)
                    jumpedBack = true;
                prevHostPlaying = true;
            }
            else
            {
                if (prevHostPlaying && syncOn && ! transport.isPlaying)
                    needsGridReset = true;
                prevHostPlaying = false;
                if (! prevWasPlaying)
                    freeCursor = 0.0;
                blockStart = freeCursor;
                freeCursor += blockSpan;
            }

            const double blockEnd = blockStart + blockSpan;

            if (jumpedBack || needsGridReset || ! prevWasPlaying)
            {
                if (jumpedBack)
                {
                    releaseActiveNotes (0, outEvents, outCount);
                    stepIndex    = 0;
                    arpCursor    = 0;
                    seqPassCount = 0;
                    oneShotDone  = false;
                }
                if (syncOn && transport.isPlaying && transport.hasPpq)
                {
                    const double gridIdx = std::floor (blockStart / stepUnit);
                    const int intGrid = std::max (0, static_cast<int> (gridIdx));
                    pairIndex    = intGrid & 1;
                    nextEventPos = blockStart;
                    arpCursor    = intGrid;
                    seqPassCount = (numSteps > 0) ? ((intGrid / numSteps) % std::max (1, octaves)) : 0;
                    stepIndex    = (numSteps > 0) ? (intGrid % numSteps) : 0;
                    nextStepPos  = (gridIdx + 1.0) * stepUnit;
                    pairBasePos  = ((intGrid & 1) != 0) ? (gridIdx - 1.0) * stepUnit : gridIdx * stepUnit;
                }
                else
                {
                    pairBasePos  = blockStart;
                    nextStepPos  = blockStart;
                    nextEventPos = blockStart;
                    stepIndex    = 0;
                    arpCursor    = 0;
                    seqPassCount = 0;
                    oneShotDone  = false;
                }
                clipCursorPpq  = 0.0;
                needsGridReset = false;
            }

            prevWasPlaying = true;

            // 3. Modo Playback (.mid drag & drop)
            if (playMode == PlayMode::Playback)
            {
                const MidiClipData* clip = clipSlot.getAudioPtr();
                if (clip != nullptr && clip->noteCount > 0)
                {
                    processPlaybackClip (clip, blockStart, blockEnd, blockSpan, numSamples,
                                         transport.isPlaying && syncOn && transport.hasPpq,
                                         outEvents, outCount);
                    lastBlockEnd = blockEnd;
                    activeAtomic.store (true, std::memory_order_relaxed);
                    smoothModOutputs (numSamples);
                    return outCount;
                }
            }

            // 4. Disparar NoteOff pendientes dentro de este bloque
            flushPendingNoteOffs (blockStart, blockEnd, blockSpan, numSamples, outEvents, outCount);

            // 5. Disparar pasos cuyo inicio caiga dentro de [blockStart, blockEnd)
            const double swingOffset = std::min (swing * 0.5, 0.45) * stepUnit;
            const float defaultSlideFallback = 0.065f;
            int guard = 0;

            while (nextStepPos < blockEnd && guard++ < 16)
            {
                const double rel = (blockSpan > 1.0e-12) ? ((nextStepPos - blockStart) / blockSpan) : 0.0;
                const int sampleOffset = std::clamp (static_cast<int> (std::llround (rel * numSamples)), 0, std::max (0, numSamples - 1));

                flushPendingNoteOffs (blockStart, nextStepPos + 1.0e-9, blockSpan, numSamples, outEvents, outCount);

                if (isSeqMode || ! (playMode == PlayMode::OneShot && oneShotDone))
                {
                    const int playStepIdx = std::clamp (stepIndex, 0, numSteps - 1);
                    const auto& step = pattern.steps[static_cast<size_t> (playStepIdx)];

                    const int peekNextIdx = (playStepIdx + 1) % numSteps;
                    const auto& peekNextStep = pattern.steps[static_cast<size_t> (peekNextIdx)];
                    const bool nextHasSlide  = (isSeqMode || playMode != PlayMode::Random) && peekNextStep.active && peekNextStep.slide;

                    targetVelo1 = step.velo1;
                    targetVelo2 = step.velo2;
                    currentStepAtomic.store (playStepIdx, std::memory_order_relaxed);

                    const double nextStart    = computeNextStepStart (stepUnit, swingOffset);
                    const double stepSpan     = std::max (stepUnit * 0.02, nextStart - nextStepPos);
                    const double baseDuration = std::max (stepUnit * 0.02, stepSpan * gateLen);
                    const double noteEnd      = nextStepPos + baseDuration;

                    const bool passProb      = (step.probability >= 0.999f) || (nextRandomFloat() <= step.probability);
                    const bool prevWasTied   = lastStepWasTie;
                    const bool thisStepTie   = step.active && step.tie;
                    const bool thisStepSlide = step.active && step.slide;
                    const bool holdForNext   = thisStepTie || nextHasSlide;
                    const float effectiveSlideSec = thisStepSlide
                                                    ? ((slideSec > 0.001f) ? slideSec : defaultSlideFallback)
                                                    : ((prevWasTied && slideSec > 0.001f) ? slideSec : -1.0f);

                    if (step.active && passProb)
                    {
                        if (isSeqMode)
                        {
                            const int seqOctShift = (octaves > 1) ? ((seqPassCount % octaves) * 12) : 0;
                            const int totalTranspose = seqKeyTranspose + seqOctShift;
                            emitSeqStep (step, totalTranspose, numSteps, stepUnit, baseDuration,
                                         sampleOffset, nextStepPos, noteEnd,
                                         prevWasTied, holdForNext, thisStepSlide, effectiveSlideSec,
                                         outEvents, outCount);
                        }
                        else
                        {
                            emitArpStep (step, playMode, octaves, sampleOffset, noteEnd,
                                         prevWasTied, holdForNext, thisStepSlide, effectiveSlideSec,
                                         outEvents, outCount);
                        }
                        lastStepWasTie = holdForNext;
                    }
                    else
                    {
                        if (isSeqMode)
                        {
                            if (prevWasTied && activeCount > 0)
                            {
                                for (int i = 0; i < activeCount; ++i)
                                {
                                    if (activeNotes[static_cast<size_t> (i)].tied)
                                    {
                                        activeNotes[static_cast<size_t> (i)].endPos = noteEnd;
                                        activeNotes[static_cast<size_t> (i)].tied   = step.tie;
                                    }
                                }
                                lastStepWasTie = step.tie;
                            }
                            else
                            {
                                lastStepWasTie = false;
                            }
                        }
                        else
                        {
                            if (prevWasTied && activeCount > 0)
                            {
                                for (int i = 0; i < activeCount; ++i)
                                {
                                    activeNotes[static_cast<size_t> (i)].endPos = noteEnd;
                                    activeNotes[static_cast<size_t> (i)].tied   = step.tie;
                                }
                                lastStepWasTie = step.tie;
                            }
                            else
                            {
                                releaseActiveNotes (sampleOffset, outEvents, outCount);
                                lastStepWasTie = false;
                            }
                        }
                    }

                    ++stepIndex;
                    if (stepIndex >= numSteps)
                    {
                        if (! isSeqMode && playMode == PlayMode::OneShot)
                        {
                            oneShotDone = true;
                            stepIndex = numSteps - 1;
                        }
                        else
                        {
                            stepIndex = 0;
                            if (octaves > 1)
                                seqPassCount = (seqPassCount + 1) % octaves;
                        }
                    }
                }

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
            physicalCount    = 0;
            latchedCount     = 0;
            sortedCount      = 0;
            activeCount      = 0;
            stepIndex        = 0;
            arpCursor        = 0;
            seqPassCount     = 0;
            oneShotDone      = false;
            lastStepWasTie   = false;
            lastArpTranspose = 0;
            prevIsSeqMode    = false;
            needsGridReset   = true;
            prevWasPlaying   = false;
            prevHostPlaying  = false;
            freeCursor       = 0.0;
            lastBlockEnd     = 0.0;
            clipCursorPpq    = 0.0;
            modOut           = ArpModOutputs{};
            targetVelo1      = 0.85f;
            targetVelo2      = 0.50f;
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

            // Si la tecla ya estaba en latchedOrder, la movemos al final para reflejar la ultima nota pulsada
            for (int i = 0; i < latchedCount; ++i)
            {
                if (latchedOrder[static_cast<size_t> (i)] == note)
                {
                    for (int j = i; j + 1 < latchedCount; ++j)
                        latchedOrder[static_cast<size_t> (j)] = latchedOrder[static_cast<size_t> (j + 1)];
                    latchedOrder[static_cast<size_t> (latchedCount - 1)] = note;
                    return;
                }
            }
            if (latchedCount < kMaxHeldNotes)
                latchedOrder[static_cast<size_t> (latchedCount++)] = note;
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

        double computeNextStepStart (double stepUnit, double swingOffset) const noexcept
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

        void stopSingleActiveNote (std::uint8_t note, int sampleOffset,
                                   std::array<ArpEvent, kMaxArpEvents>& out, int& count) noexcept
        {
            for (int i = 0; i < activeCount; ++i)
            {
                if (activeNotes[static_cast<size_t> (i)].note == note)
                {
                    ArpEvent off;
                    off.type         = ArpEventType::NoteOff;
                    off.sampleOffset = sampleOffset;
                    off.noteNumber   = note;
                    off.channel      = 0;
                    off.arpIndex     = static_cast<std::uint8_t> (arpIndex + 1);
                    pushEvent (out, count, off);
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
            activeCount = 0;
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

        static int mapIndexForMode (PlayMode mode, int cursor, int total) noexcept
        {
            if (total <= 1)
                return 0;

            switch (mode)
            {
                case PlayMode::Down:
                    return (total - 1) - (cursor % total);

                case PlayMode::UpDown:
                {
                    const int period = 2 * (total - 1);
                    const int p = cursor % period;
                    return (p < total) ? p : (period - p);
                }

                case PlayMode::Converge:
                {
                    const int p = cursor % total;
                    return ((p & 1) == 0) ? (p / 2) : (total - 1 - p / 2);
                }

                case PlayMode::Diverge:
                {
                    const int center = total / 2;
                    const int p = cursor % total;
                    const int offset = (p + 1) / 2;
                    const int idx = ((p & 1) == 0) ? (center - offset) : (center + offset);
                    return std::clamp (idx, 0, total - 1);
                }

                case PlayMode::PinkyUp:
                {
                    const int pairs = std::max (1, total - 1);
                    const int p = cursor % (pairs * 2);
                    return ((p & 1) == 0) ? (p / 2) : (total - 1);
                }

                case PlayMode::Up:
                case PlayMode::AsPlayed:
                case PlayMode::OneShot:
                case PlayMode::Chord:
                case PlayMode::Playback:
                case PlayMode::Random:
                default:
                    return cursor % total;
            }
        }

        int pickNextArpNoteIndex (PlayMode mode, int total) noexcept
        {
            if (total <= 1)
                return 0;
            if (mode == PlayMode::Random)
                return static_cast<int> (nextRandomFloat() * static_cast<float> (total)) % total;
            return mapIndexForMode (mode, arpCursor++, total);
        }

        void emitNoteWithTieSlide (std::uint8_t note, float vel1, float vel2,
                                   int sampleOffset, double endPos,
                                   bool prevTied, bool holdForNext, bool forceSlide, float slideSec,
                                   std::array<ArpEvent, kMaxArpEvents>& out, int& count) noexcept
        {
            if (prevTied && ! forceSlide)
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

            if ((prevTied || forceSlide || slideSec > 0.0f) && activeCount > 0)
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
                if (prevNote != note || forceSlide)
                {
                    ArpEvent leg;
                    leg.type         = ArpEventType::Legato;
                    leg.sampleOffset = sampleOffset;
                    leg.noteNumber   = note;
                    leg.channel      = 1;
                    leg.velocity1    = vel1;
                    leg.velocity2    = vel2;
                    leg.slideTimeSec = (slideSec > 0.001f) ? slideSec : 0.065f;
                    leg.arpIndex     = static_cast<std::uint8_t> (arpIndex + 1);
                    pushEvent (out, count, leg);
                }
                return;
            }

            stopSingleActiveNote (note, sampleOffset, out, count);

            ArpEvent on;
            on.type         = ArpEventType::NoteOn;
            on.sampleOffset = sampleOffset;
            on.noteNumber   = note;
            on.channel      = 1;
            on.velocity1    = vel1;
            on.velocity2    = vel2;
            on.slideTimeSec = slideSec;
            on.arpIndex     = static_cast<std::uint8_t> (arpIndex + 1);
            pushEvent (out, count, on);
            trackActiveNote (note, endPos, holdForNext);
        }

        void emitArpStep (const ArpStep& step, PlayMode mode, int octaves,
                          int sampleOffset, double endPos,
                          bool prevTied, bool holdForNext, bool forceSlide, float slideSec,
                          std::array<ArpEvent, kMaxArpEvents>& out, int& count) noexcept
        {
            const int stepTr = static_cast<int> (step.arpTranspose);

            if (prevTied && ! forceSlide && stepTr == lastArpTranspose && activeCount > 0)
            {
                for (int i = 0; i < activeCount; ++i)
                {
                    activeNotes[static_cast<size_t> (i)].endPos = endPos;
                    activeNotes[static_cast<size_t> (i)].tied   = holdForNext;
                }
                return;
            }

            std::array<std::uint8_t, 128> expanded {};
            const int total = buildExpandedNotes (expanded, octaves, mode == PlayMode::AsPlayed);
            if (total == 0)
                return;

            if (mode == PlayMode::Chord)
            {
                if (prevTied && ! forceSlide && activeCount > 0 && stepTr == lastArpTranspose)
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
                    on.channel      = 1;
                    on.velocity1    = v1;
                    on.velocity2    = step.velo2;
                    on.slideTimeSec = slideSec;
                    on.arpIndex     = static_cast<std::uint8_t> (arpIndex + 1);
                    pushEvent (out, count, on);
                    trackActiveNote (nn, endPos, holdForNext);
                }
                lastArpTranspose = stepTr;
                return;
            }

            const int pick = pickNextArpNoteIndex (mode, total);
            const auto baseNote = expanded[static_cast<size_t> (pick)];
            const auto nn = static_cast<std::uint8_t> (std::clamp (static_cast<int> (baseNote) + stepTr, 0, 127));
            const float v1 = std::clamp (step.velo1 * noteVelocities[baseNote % 128], 0.05f, 1.0f);
            emitNoteWithTieSlide (nn, v1, step.velo2, sampleOffset, endPos,
                                  prevTied, holdForNext, forceSlide, slideSec, out, count);
            lastArpTranspose = stepTr;
        }

        void emitSeqStep (const ArpStep& step, int totalTransposeSemitones, int numSteps,
                          double stepUnit, double baseDuration,
                          int sampleOffset, double stepStartPos, double singleStepEndPos,
                          bool prevTied, bool holdForNext, bool forceSlide, float slideSec,
                          std::array<ArpEvent, kMaxArpEvents>& out, int& count) noexcept
        {
            if (step.noteCount == 0)
            {
                if (prevTied && activeCount > 0)
                {
                    for (int i = 0; i < activeCount; ++i)
                    {
                        if (activeNotes[static_cast<size_t> (i)].tied)
                        {
                            activeNotes[static_cast<size_t> (i)].endPos = singleStepEndPos;
                            activeNotes[static_cast<size_t> (i)].tied   = holdForNext;
                        }
                    }
                }
                return;
            }

            auto calcNoteEnd = [&] (const ArpNoteSlot& s) noexcept
            {
                const int lenSteps = std::clamp (static_cast<int> (s.lengthSteps), 1, numSteps);
                return stepStartPos + static_cast<double> (lenSteps - 1) * stepUnit + baseDuration;
            };

            if (step.noteCount == 1)
            {
                const auto& slot = step.notes[0];
                if (slot.note >= 0)
                {
                    const auto nn = static_cast<std::uint8_t> (std::clamp (static_cast<int> (slot.note) + totalTransposeSemitones, 0, 127));
                    const float v1 = std::clamp (step.velo1 * (static_cast<float> (slot.velocity) / 127.0f), 0.05f, 1.0f);
                    const double thisEnd = calcNoteEnd (slot);
                    emitNoteWithTieSlide (nn, v1, step.velo2,
                                          sampleOffset, thisEnd, prevTied, holdForNext, forceSlide, slideSec, out, count);
                }
                return;
            }

            for (std::uint8_t k = 0; k < step.noteCount; ++k)
            {
                const auto& slot = step.notes[k];
                if (slot.note < 0)
                    continue;
                const auto nn = static_cast<std::uint8_t> (std::clamp (static_cast<int> (slot.note) + totalTransposeSemitones, 0, 127));
                const float v1 = std::clamp (step.velo1 * (static_cast<float> (slot.velocity) / 127.0f), 0.05f, 1.0f);
                const double thisEnd = calcNoteEnd (slot);

                stopSingleActiveNote (nn, sampleOffset, out, count);

                ArpEvent on;
                on.type         = ArpEventType::NoteOn;
                on.sampleOffset = sampleOffset;
                on.noteNumber   = nn;
                on.channel      = 1;
                on.velocity1    = v1;
                on.velocity2    = step.velo2;
                on.slideTimeSec = slideSec;
                on.arpIndex     = static_cast<std::uint8_t> (arpIndex + 1);
                pushEvent (out, count, on);
                trackActiveNote (nn, thisEnd, holdForNext);
            }
        }

        void processPlaybackClip (const MidiClipData* clip,
                                  double blockStart, double blockEnd, double blockSpan, int numSamples,
                                  bool useHostPpq,
                                  std::array<ArpEvent, kMaxArpEvents>& out, int& count) noexcept
        {
            const double len = std::max (0.25, clip->loopLengthPpq);
            const double curStart = useHostPpq ? std::fmod (blockStart, len) : clipCursorPpq;
            const double curEnd   = curStart + blockSpan;

            auto emitWindow = [&] (double wStart, double wEnd, double offsetFromBlockStart)
            {
                for (int i = 0; i < clip->noteCount; ++i)
                {
                    const auto& n = clip->notes[static_cast<size_t> (i)];
                    if (n.startPpq >= wStart && n.startPpq < wEnd)
                    {
                        const double rel = (blockSpan > 1.0e-12) ? ((offsetFromBlockStart + (n.startPpq - wStart)) / blockSpan) : 0.0;
                        ArpEvent on;
                        on.type         = ArpEventType::NoteOn;
                        on.sampleOffset = std::clamp (static_cast<int> (std::llround (rel * numSamples)), 0, std::max (0, numSamples - 1));
                        on.noteNumber   = n.note;
                        on.channel      = 1;
                        on.velocity1    = n.velocity;
                        on.velocity2    = targetVelo2;
                        on.arpIndex     = static_cast<std::uint8_t> (arpIndex + 1);
                        pushEvent (out, count, on);
                        targetVelo1 = n.velocity;
                    }
                    if (n.endPpq >= wStart && n.endPpq < wEnd)
                    {
                        const double rel = (blockSpan > 1.0e-12) ? ((offsetFromBlockStart + (n.endPpq - wStart)) / blockSpan) : 0.0;
                        ArpEvent off;
                        off.type         = ArpEventType::NoteOff;
                        off.sampleOffset = std::clamp (static_cast<int> (std::llround (rel * numSamples)), 0, std::max (0, numSamples - 1));
                        off.noteNumber   = n.note;
                        off.channel      = 0;
                        off.arpIndex     = static_cast<std::uint8_t> (arpIndex + 1);
                        pushEvent (out, count, off);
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
                emitWindow (curStart, len, 0.0);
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

        int    stepIndex        = 0;
        int    arpCursor        = 0;
        int    seqPassCount     = 0;
        int    pairIndex        = 0;
        int    lastArpTranspose = 0;
        bool   oneShotDone      = false;
        bool   lastStepWasTie   = false;
        bool   prevLatch        = false;
        bool   prevIsSeqMode    = false;
        bool   prevWasPlaying   = false;
        bool   prevHostPlaying  = false;
        bool   needsGridReset   = true;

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