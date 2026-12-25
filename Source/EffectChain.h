#pragma once

#include <array>
#include <atomic>
#include <memory>

#include "DelayModule.h"
#include "ChorusModule.h"
#include "PhaserModule.h"
#include "FlangerModule.h"
#include "RingModModule.h"
#include "DistortionModule.h"
#include "EqModule.h"
#include "EffectModule.h"
#include "ReverbModule.h"
#include "CompressorModule.h"
#include "StutterModule.h"
#include "FxSequencer.h"

// ============================================================================
//  EffectChain
//  La cadena de efectos global: 9 posiciones cuyo ORDEN puede cambiar el usuario.
//
//    - El orden en que se procesan los modulos es exactamente el orden guardado en 'order'.
//      La interfaz lee ese mismo orden: lo que se ve es lo que suena.
//    - El orden se guarda como un unico valor atomico de 64 bits: el hilo de audio lo lee sin
//      bloqueos y nunca ve un orden a medias.
//    - Cambio de orden sin clics: la salida baja a cero en 5 ms con el orden antiguo, se cambia el
//      orden y sube en otros 5 ms con el nuevo. Los modulos conservan su estado interno.
//    - Los modulos aun no implementados (nullptr) se saltan: la senal pasa sin tocarse.
//    - Un modulo apagado se limita a volver enseguida (cada uno gestiona su propio ON/OFF).
//    - process() no reserva memoria ni usa bloqueos.
// ============================================================================
class EffectChain
{
public:
    explicit EffectChain (juce::AudioProcessorValueTreeState& apvts)
    {
        modules[(size_t) EffectId::Distortion] = std::make_unique<DistortionModule> (apvts);
        modules[(size_t) EffectId::Equalizer] = std::make_unique<EqModule> (apvts);
        modules[(size_t) EffectId::Chorus] = std::make_unique<ChorusModule> (apvts);
        modules[(size_t) EffectId::Phaser] = std::make_unique<PhaserModule> (apvts);
        modules[(size_t) EffectId::Flanger] = std::make_unique<FlangerModule> (apvts);
        modules[(size_t) EffectId::RingMod] = std::make_unique<RingModModule> (apvts);
        modules[(size_t) EffectId::Delay] = std::make_unique<DelayModule> (apvts);
        modules[(size_t) EffectId::Reverb] = std::make_unique<ReverbModule> (apvts);
        modules[(size_t) EffectId::Compressor] = std::make_unique<CompressorModule> (apvts);
        modules[(size_t) EffectId::Stutter] = std::make_unique<StutterModule> (apvts);
        sequencer = std::make_unique<FxSequencer> (apvts);
        orderPacked.store (EffectOrderUtil::pack (EffectOrderUtil::getDefault()));
    }

    FxSequencer& getSequencer() noexcept { return *sequencer; }

    void setLastNotePtr (const std::atomic<float>* notePtr) noexcept
    {
        if (auto* delay = dynamic_cast<DelayModule*> (modules[(size_t) EffectId::Delay].get()))
            delay->setLastNotePtr (notePtr);
        if (auto* rm = dynamic_cast<RingModModule*> (modules[(size_t) EffectId::RingMod].get()))
            rm->setLastNotePtr (notePtr);
    }

    void setTransport (double ppq, bool playing) noexcept
    {
        sequencer->setTransport (ppq, playing);
        if (auto* st = dynamic_cast<StutterModule*> (modules[(size_t) EffectId::Stutter].get()))
            st->setTransport (ppq, playing);
    }

    void setKeyTrigger (int sample) noexcept
    {
        sequencer->setKeyTrigger (sample);
        if (auto* st = dynamic_cast<StutterModule*> (modules[(size_t) EffectId::Stutter].get()))
            st->setKeyTrigger (sample);
    }

    const std::atomic<float>* getCompressorGrPtr() const noexcept
    {
        if (auto* cm = dynamic_cast<const CompressorModule*> (modules[(size_t) EffectId::Compressor].get()))
            return cm->getGainReductionPtr();
        return nullptr;
    }

    const std::atomic<float>* getCompressorInPtr() const noexcept
    {
        if (auto* cm = dynamic_cast<const CompressorModule*> (modules[(size_t) EffectId::Compressor].get()))
            return cm->getInputLevelPtr();
        return nullptr;
    }

    // Registra un modulo en su posicion de identificador (para efectos nuevos y para pruebas).
    // Llamar antes de prepare().
    void setModule (EffectId id, std::unique_ptr<IEffect> module)
    {
        modules[(size_t) id] = std::move (module);
    }

    bool isImplemented (EffectId id) const noexcept { return modules[(size_t) id] != nullptr; }

    // --- Hilo de mensajes / prepareToPlay -------------------------------------------------

    void prepare (double newSampleRate, int maxBlockSize)
    {
        sampleRate = newSampleRate;
        rampSamples = std::max (1, (int) std::lround (0.005 * sampleRate));

        for (auto& m : modules)
            if (m != nullptr)
                m->prepare (sampleRate, maxBlockSize);

        activeOrder = getOrder();
        pendingOrder = activeOrder;
        phase = Phase::Stable;
        counter = 0;

    }

    void reset()
    {
        for (auto& m : modules)
            if (m != nullptr)
                m->reset();

        phase = Phase::Stable;
        counter = 0;
        activeOrder = getOrder();
        pendingOrder = activeOrder;
    }

    // Cambia el orden de la cadena (se ignora si no es una permutacion valida). Seguro desde cualquier hilo.
    void setOrder (const EffectOrder& order) noexcept
    {
        if (EffectOrderUtil::isValid (order))
            orderPacked.store (EffectOrderUtil::pack (order), std::memory_order_release);
    }

    void resetOrder() noexcept { setOrder (EffectOrderUtil::getDefault()); }

    EffectOrder getOrder() const noexcept
    {
        const auto o = EffectOrderUtil::unpack (orderPacked.load (std::memory_order_acquire));
        return EffectOrderUtil::isValid (o) ? o : EffectOrderUtil::getDefault();
    }

    // --- Hilo de audio ----------------------------------------------------------------------
    void processSingleEffect (juce::AudioBuffer<float>& buffer, EffectId id, double bpm) noexcept
    {
        const int total = buffer.getNumSamples();
        if (total <= 0 || buffer.getNumChannels() < 2)
            return;

        IEffect* module = modules[(size_t) id].get();
        if (module != nullptr)
            module->process (buffer, bpm);
    }

    void process (juce::AudioBuffer<float>& buffer, double bpm) noexcept
    {
        processWithMask (buffer, 0x03FFu, bpm);
    }

    void processWithMask (juce::AudioBuffer<float>& buffer, std::uint16_t effectMask, double bpm) noexcept
    {
        const int total = buffer.getNumSamples();
        if (total <= 0 || buffer.getNumChannels() < 2 || effectMask == 0)
        {
            prevMask = 0;
            return;
        }

        const std::uint16_t newlyEnabled = (std::uint16_t) (effectMask & ~prevMask);
        if (newlyEnabled != 0)
        {
            for (size_t id = 0; id < (size_t) kNumEffects; ++id)
                if ((newlyEnabled & (1u << id)) != 0 && modules[id] != nullptr)
                    modules[id]->reset();
        }
        prevMask = effectMask;

        const EffectOrder requested = getOrder();
        if (phase == Phase::Stable)
        {
            if (requested != activeOrder)
            {
                pendingOrder = requested;
                phase = Phase::FadeOut;
                counter = rampSamples;
            }
        }
        else
        {
            pendingOrder = requested;
        }

        float* channels[2] = { buffer.getWritePointer (0), buffer.getWritePointer (1) };

        int pos = 0;
        while (pos < total)
        {
            int len = total - pos;

            if (phase != Phase::Stable)
                len = std::min (len, counter);

            processSegment (channels, pos, len, effectMask, bpm);

            if (phase == Phase::FadeOut)
            {
                for (int i = 0; i < len; ++i)
                {
                    const float g = (float) (counter - i) / (float) rampSamples;
                    channels[0][pos + i] *= g;
                    channels[1][pos + i] *= g;
                }
            }
            else if (phase == Phase::FadeIn)
            {
                for (int i = 0; i < len; ++i)
                {
                    const float g = (float) (rampSamples - counter + i) / (float) rampSamples;
                    channels[0][pos + i] *= g;
                    channels[1][pos + i] *= g;
                }
            }

            pos += len;

            if (phase == Phase::FadeOut)
            {
                counter -= len;
                if (counter <= 0)
                {
                    activeOrder = pendingOrder;
                    phase = Phase::FadeIn;
                    counter = rampSamples;
                }
            }
            else if (phase == Phase::FadeIn)
            {
                counter -= len;
                if (counter <= 0)
                {
                    phase = Phase::Stable;
                    counter = 0;
                }
            }
        }
    }

private:
    std::unique_ptr<FxSequencer> sequencer;
    enum class Phase { Stable, FadeOut, FadeIn };

    void processSegment (float* const* channels, int start, int len, std::uint16_t effectMask, double bpm) noexcept
    {
        if (len <= 0)
            return;

        juce::AudioBuffer<float> view (channels, 2, start, len);

        for (size_t i = 0; i < activeOrder.size(); ++i)
        {
            const size_t id = activeOrder[i];
            if ((effectMask & (1u << id)) == 0)
                continue;

            IEffect* module = modules[id].get();
            if (module == nullptr)
                continue;

            module->process (view, bpm);
        }
    }

    std::array<std::unique_ptr<IEffect>, (size_t) kNumEffects> modules;
    std::atomic<std::uint64_t> orderPacked { 0 };

    double sampleRate = 44100.0;
    int rampSamples = 220;

    // Estado del hilo de audio
    EffectOrder activeOrder = EffectOrderUtil::getDefault();
    EffectOrder pendingOrder = EffectOrderUtil::getDefault();
    Phase phase = Phase::Stable;
    int counter = 0;
    std::uint16_t prevMask = 0;
};