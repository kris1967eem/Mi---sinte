#pragma once
// Carga de muestras en segundo plano y guardado del mapa de zonas.
#include <juce_audio_formats/juce_audio_formats.h>
#include <functional>
#include <map>
#include "MultisampleCore.h"

class MultisampleLoader
{
public:
    using InstrumentPtr = std::shared_ptr<const msampler::Instrument>;
    using SamplePtr = std::shared_ptr<const msampler::Sample>;

    MultisampleLoader() = default;
    ~MultisampleLoader()
    {
        stopping = true;
        pool.removeAllJobs (true, 30000);
    }

    // Los callbacks se llaman desde el hilo de carga
    void load (const juce::File& folder, int middleCOctave, std::function<void (InstrumentPtr)> onDone)
    {
        const int id = ++generation;
        setStatus ("Loading...");
        pool.addJob ([this, folder, middleCOctave, onDone, id]
        {
            auto inst = buildFolder (folder, middleCOctave, id);
            if (inst != nullptr && ! cancelled (id))
                onDone (inst);
        });
    }

    void restore (const juce::String& xml, std::function<void (InstrumentPtr)> onDone, const juce::File& baseDir = {})
    {
        const int id = ++generation;
        setStatus ("Loading...");
        pool.addJob ([this, xml, onDone, id, baseDir]
        {
            auto inst = buildFromXml (xml, id, baseDir);
            if (inst != nullptr && ! cancelled (id))
                onDone (inst);
        });
    }

    // Decodifica archivos sueltos; el procesador los coloca despues con place()
    void add (const juce::Array<juce::File>& files, int, std::function<void (std::vector<SamplePtr>)> onDone)
    {
        const int id = generation.load();
        setStatus ("Loading...");
        pool.addJob ([this, files, onDone, id]
        {
            std::vector<SamplePtr> added;
            juce::int64 bytes = 0;
            for (const auto& f : files)
            {
                if (cancelled (id))
                    return;
                if (auto s = decode (f))
                {
                    bytes += sizeOf (*s);
                    if (bytes > kMaxBytes)
                        break;
                    added.push_back (s);
                }
            }
            if (added.empty())
                setStatus ("Error: no readable audio files");
            else if (! cancelled (id))
                onDone (added);
        });
    }

    // Con nota (nombre o audio): se coloca en su raiz y se reparte el teclado.
    // Sin nota: una tecla por archivo a partir de "key".
    void place (msampler::Instrument& inst, const std::vector<SamplePtr>& added, int key, int middleCOctave)
    {
        juce::int64 bytes = 0;
        for (const auto& s : inst.samples)
            bytes += sizeOf (*s);

        std::vector<msampler::NameInfo> sustain, release;
        std::vector<int> sustainIdx, releaseIdx;
        std::vector<msampler::Zone> loose;
        int placed = 0, nextKey = key;

        for (const auto& s : added)
        {
            if (bytes + sizeOf (*s) > kMaxBytes)
                break;
            const auto stem = juce::File (juce::String::fromUTF8 (s->path.c_str())).getFileNameWithoutExtension().toStdString();
            auto info = msampler::parseName (stem, middleCOctave);
            if (info.note < 0 && ! msampler::looksPercussive (stem))
                info.note = s->detectedRoot;
            if (info.note < 0 && nextKey > 127)
                continue;

            bytes += sizeOf (*s);
            const int index = (int) inst.samples.size();
            inst.samples.push_back (s);
            ++placed;

            if (info.note < 0)
            {
                msampler::Zone z;
                z.sample = index;
                z.rootKey = z.loKey = z.hiKey = nextKey++;
                z.release = info.release;
                loose.push_back (z);
            }
            else
            {
                (info.release ? release : sustain).push_back (info);
                (info.release ? releaseIdx : sustainIdx).push_back (index);
            }
        }

        const int pitched = (int) (sustain.size() + release.size());
        inst.zones.insert (inst.zones.end(), loose.begin(), loose.end());
        for (auto z : msampler::mapInfos (sustain, sustainIdx).zones)
            inst.zones.push_back (z);
        for (auto z : msampler::mapInfos (release, releaseIdx).zones)
        {
            z.release = true;
            inst.zones.push_back (z);
        }
        msampler::distribute (inst.zones);

        if (inst.name.empty())
            inst.name = "Custom";
        juce::String msg = juce::String ((int) inst.zones.size()) + " zones";
        if (pitched > 0)          msg << " | " << pitched << " mapped by root note";
        if (! loose.empty())      msg << " | " << (int) loose.size() << " without note";
        if (placed < (int) added.size()) msg << " | some files did not fit";
        setStatus (msg);
    }

    // Con baseDir las rutas se guardan relativas al archivo del instrumento
    static juce::String toXml (const msampler::Instrument& inst, const juce::File& baseDir = {})
    {
        juce::XmlElement root ("MULTI");
        root.setAttribute ("name", juce::String::fromUTF8 (inst.name.c_str()));
        root.setAttribute ("edited", inst.edited ? 1 : 0);
        root.setAttribute ("velFade", inst.velFade);
        for (const auto& z : inst.zones)
        {
            auto* e = root.createNewChildElement ("Z");
            const auto path = juce::String::fromUTF8 (inst.samples[(size_t) z.sample]->path.c_str());
            e->setAttribute ("file", baseDir == juce::File() ? path : juce::File (path).getRelativePathFrom (baseDir));
            e->setAttribute ("rel", z.release ? 1 : 0);
            e->setAttribute ("auto", z.autoRange ? 1 : 0);
            e->setAttribute ("mode", z.loopMode);
            e->setAttribute ("dir", z.loopDir);
            e->setAttribute ("la", (double) z.loopA);
            e->setAttribute ("lb", (double) z.loopB);
            e->setAttribute ("root", z.rootKey);
            e->setAttribute ("lo", z.loKey);
            e->setAttribute ("hi", z.hiKey);
            e->setAttribute ("vlo", z.loVel);
            e->setAttribute ("vhi", z.hiVel);
            e->setAttribute ("rr", z.rr);
            e->setAttribute ("gain", (double) z.gainDb);
            e->setAttribute ("tune", (double) z.tuneCents);
        }
        return root.toString();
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

    static juce::int64 sizeOf (const msampler::Sample& s)
    {
        juce::int64 n = 0;
        for (const auto& m : s.mip)
            n += (juce::int64) (m.l.size() + m.r.size()) * (juce::int64) sizeof (float);
        return n;
    }

    static SamplePtr decode (const juce::File& file)
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
        if (reader == nullptr || reader->lengthInSamples < 8 || reader->sampleRate <= 0.0
            || reader->lengthInSamples > (juce::int64) (reader->sampleRate * 180.0))
            return nullptr;

        const int frames = (int) reader->lengthInSamples;
        const int channels = juce::jlimit (1, 2, (int) reader->numChannels);
        juce::AudioBuffer<float> buffer (channels, frames);
        if (! reader->read (&buffer, 0, frames, 0, true, true))
            return nullptr;

        auto s = std::make_shared<msampler::Sample>();
        s->path = file.getFullPathName().toStdString();
        s->frames = frames;
        s->sampleRate = reader->sampleRate;
        s->mip[0].l.assign (buffer.getReadPointer (0), buffer.getReadPointer (0) + frames);
        if (channels > 1)
            s->mip[0].r.assign (buffer.getReadPointer (1), buffer.getReadPointer (1) + frames);

        // Puntos de bucle del chunk "smpl" del WAV (el final es inclusivo)
        const auto& meta = reader->metadataValues;
        if (meta.getValue ("NumSampleLoops", "0").getIntValue() > 0)
        {
            const int a = meta.getValue ("Loop0Start", "-1").getIntValue();
            const int b = meta.getValue ("Loop0End", "-1").getIntValue() + 1;
            if (a >= 0 && b > a + 8 && b <= frames)
            {
                s->loopStart = a;
                s->loopEnd = b;
            }
        }
        msampler::buildMips (*s);

        const auto stem = file.getFileNameWithoutExtension().toStdString();
        if (msampler::parseName (stem, 3).note < 0 && ! msampler::looksPercussive (stem))
        {
            // Primero la nota guardada en el WAV; el 60 sin bucle suele ser un valor por defecto
            const int unity = meta.getValue ("MidiUnityNote", "-1").getIntValue();
            const bool trusted = unity >= 0 && unity <= 127
                                 && (unity != 60 || meta.getValue ("NumSampleLoops", "0").getIntValue() > 0);
            s->detectedRoot = trusted ? unity : msampler::detectRoot (s->mip[0].l, s->sampleRate);
        }
        return s;
    }

    InstrumentPtr buildFolder (const juce::File& folder, int middleCOctave, int id)
    {
        auto files = folder.findChildFiles (juce::File::findFiles, true, "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
        std::sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b)
        {
            return a.getFullPathName().compareNatural (b.getFullPathName()) < 0;
        });

        auto inst = std::make_shared<msampler::Instrument>();
        inst->name = folder.getFileName().toStdString();
        std::vector<std::string> stems;
        std::vector<int> detected;
        juce::int64 bytes = 0;
        int failed = 0;

        for (const auto& file : files)
        {
            if (cancelled (id))
                return nullptr;
            auto s = decode (file);
            if (s == nullptr)
            {
                ++failed;
                continue;
            }
            bytes += sizeOf (*s);
            if (bytes > kMaxBytes)
            {
                setStatus ("Error: instrument needs more than 1 GB of RAM");
                return nullptr;
            }
            inst->samples.push_back (s);
            stems.push_back (file.getFileNameWithoutExtension().toStdString());
            detected.push_back (s->detectedRoot);
            setStatus ("Loading " + juce::String ((int) stems.size()) + " / " + juce::String (files.size()));
        }

        auto map = msampler::autoMap (stems, middleCOctave, detected);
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

    InstrumentPtr buildFromXml (const juce::String& xml, int id, const juce::File& baseDir)
    {
        const auto root = juce::parseXML (xml);
        if (root == nullptr || ! root->hasTagName ("MULTI"))
            return nullptr;

        auto inst = std::make_shared<msampler::Instrument>();
        inst->name = root->getStringAttribute ("name").toStdString();
        inst->edited = root->getIntAttribute ("edited") != 0;
        inst->velFade = juce::jlimit (0, 48, root->getIntAttribute ("velFade"));
        juce::int64 bytes = 0;
        std::map<juce::String, int> loaded;
        int missing = 0;

        for (auto* e : root->getChildIterator())
        {
            if (cancelled (id))
                return nullptr;
            const auto path = e->getStringAttribute ("file");
            auto it = loaded.find (path);
            if (it == loaded.end())
            {
                SamplePtr s;
                if (juce::File::isAbsolutePath (path))
                    s = decode (juce::File (path));
                else if (baseDir != juce::File())
                    s = decode (baseDir.getChildFile (path));
                if (s != nullptr)
                {
                    bytes += sizeOf (*s);
                    if (bytes > kMaxBytes)
                    {
                        setStatus ("Error: instrument needs more than 1 GB of RAM");
                        return nullptr;
                    }
                    inst->samples.push_back (s);
                }
                it = loaded.emplace (path, s != nullptr ? (int) inst->samples.size() - 1 : -1).first;
            }
            if (it->second < 0)
            {
                ++missing;
                continue;
            }
            msampler::Zone z;
            z.sample = it->second;
            z.rootKey = e->getIntAttribute ("root", 60);
            z.loKey = e->getIntAttribute ("lo", 0);
            z.hiKey = e->getIntAttribute ("hi", 127);
            z.loVel = e->getIntAttribute ("vlo", 1);
            z.hiVel = e->getIntAttribute ("vhi", 127);
            z.rr = e->getIntAttribute ("rr", 0);
            z.gainDb = (float) e->getDoubleAttribute ("gain", 0.0);
            z.tuneCents = (float) e->getDoubleAttribute ("tune", 0.0);
            z.release = e->getIntAttribute ("rel") != 0;
            z.autoRange = e->getIntAttribute ("auto", 0) != 0;
            z.loopMode = e->getIntAttribute ("mode", 0);
            z.loopDir = e->getIntAttribute ("dir", 0);
            z.loopA = (float) e->getDoubleAttribute ("la", 0.0);
            z.loopB = (float) e->getDoubleAttribute ("lb", 0.0);
            inst->zones.push_back (msampler::clampZone (z));
        }

        inst->missingFiles = missing;
        juce::String msg = juce::String ((int) inst->zones.size()) + " zones";
        if (missing > 0) msg << " | " << missing << " missing files";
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
