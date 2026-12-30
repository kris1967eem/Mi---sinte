#pragma once
// Carga de carpetas multisample en segundo plano.
#include <juce_audio_formats/juce_audio_formats.h>
#include <functional>
#include "MultisampleCore.h"

class MultisampleLoader
{
public:
    using InstrumentPtr = std::shared_ptr<const msampler::Instrument>;

    MultisampleLoader() = default;
    ~MultisampleLoader()
    {
        stopping = true;
        pool.removeAllJobs (true, 30000);
    }

    // onDone se llama desde el hilo de carga (nullptr = vaciar el instrumento)
    void load (const juce::File& folder, int middleCOctave, std::function<void (InstrumentPtr)> onDone)
    {
        const int id = ++generation;
        setStatus ("Loading...");
        pool.addJob ([this, folder, middleCOctave, onDone, id]
        {
            auto inst = build (folder, middleCOctave, id);
            if (inst != nullptr && ! cancelled (id))
                onDone (inst);
        });
    }

    void clear (std::function<void (InstrumentPtr)> onDone)
    {
        ++generation;
        setStatus ({});
        onDone (nullptr);
    }

    juce::String getStatus() const
    {
        const juce::ScopedLock sl (statusLock);
        return status;
    }

private:
    static constexpr juce::int64 kMaxBytes = 1024LL * 1024LL * 1024LL;

    bool cancelled (int id) const { return stopping.load() || id != generation.load(); }

    void setStatus (const juce::String& s)
    {
        const juce::ScopedLock sl (statusLock);
        status = s;
    }

    InstrumentPtr build (const juce::File& folder, int middleCOctave, int id)
    {
        auto files = folder.findChildFiles (juce::File::findFiles, true, "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
        std::sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b)
        {
            return a.getFullPathName().compareNatural (b.getFullPathName()) < 0;
        });

        juce::AudioFormatManager formats;
        formats.registerBasicFormats();

        auto inst = std::make_shared<msampler::Instrument>();
        inst->name = folder.getFileName().toStdString();
        std::vector<std::string> stems;
        juce::int64 bytes = 0;
        int failed = 0;

        for (const auto& file : files)
        {
            if (cancelled (id))
                return nullptr;

            std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
            if (reader == nullptr || reader->lengthInSamples < 8 || reader->sampleRate <= 0.0
                || reader->lengthInSamples > (juce::int64) (reader->sampleRate * 180.0))
            {
                ++failed;
                continue;
            }

            const int frames = (int) reader->lengthInSamples;
            const int channels = juce::jlimit (1, 2, (int) reader->numChannels);
            bytes += (juce::int64) frames * channels * (juce::int64) sizeof (float) * 7 / 4; // con mipmaps
            if (bytes > kMaxBytes)
            {
                setStatus ("Error: instrument needs more than 1 GB of RAM");
                return nullptr;
            }

            juce::AudioBuffer<float> buffer (channels, frames);
            if (! reader->read (&buffer, 0, frames, 0, true, true))
            {
                ++failed;
                continue;
            }

            msampler::Sample s;
            s.frames = frames;
            s.sampleRate = reader->sampleRate;
            s.mip[0].l.assign (buffer.getReadPointer (0), buffer.getReadPointer (0) + frames);
            if (channels > 1)
                s.mip[0].r.assign (buffer.getReadPointer (1), buffer.getReadPointer (1) + frames);

            // Puntos de bucle del chunk "smpl" del WAV (el final es inclusivo)
            const auto& meta = reader->metadataValues;
            if (meta.getValue ("NumSampleLoops", "0").getIntValue() > 0)
            {
                const int a = meta.getValue ("Loop0Start", "-1").getIntValue();
                const int b = meta.getValue ("Loop0End", "-1").getIntValue() + 1;
                if (a >= 0 && b > a + 8 && b <= frames)
                {
                    s.loopStart = a;
                    s.loopEnd = b;
                }
            }

            msampler::buildMips (s);
            inst->samples.push_back (std::move (s));
            stems.push_back (file.getFileNameWithoutExtension().toStdString());
            setStatus ("Loading " + juce::String ((int) stems.size()) + " / " + juce::String (files.size()));
        }

        auto map = msampler::autoMap (stems, middleCOctave);
        inst->zones = std::move (map.zones);
        if (inst->zones.empty())
        {
            setStatus ("Error: no usable samples in this folder");
            return nullptr;
        }

        juce::String msg = juce::String ((int) inst->zones.size()) + " zones";
        if (map.drumMode)    msg << " (drum map from C1)";
        if (map.ignored > 0) msg << " | " << map.ignored << " without note ignored";
        if (failed > 0)      msg << " | " << failed << " unreadable";
        if (! cancelled (id))
            setStatus (msg);
        return inst;
    }

    std::atomic<int> generation { 0 };
    std::atomic<bool> stopping { false };
    mutable juce::CriticalSection statusLock;
    juce::String status;
    juce::ThreadPool pool { 1 };
};
