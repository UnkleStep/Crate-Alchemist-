#include "PluginProcessor.h"
#include "PluginEditor.h"

#include <cmath>
#include <set>
#include <thread>

namespace
{
juce::String keyName (const crate::Key& k) { return crate::keyToString (k); }

juce::String safeFileName (juce::String s)
{
    return juce::File::createLegalFileName (s.trim());
}
} // namespace

CrateProcessor::CrateProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
{
    // Each plugin instance writes its drag-out WAVs to its own folder in the
    // temp directory. They are left in place, because some hosts play a
    // dropped file from where it was dropped from.
    exportFolder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                       .getChildFile ("Crate Alchemist Listen")
                       .getChildFile (juce::String::toHexString (juce::Random::getSystemRandom().nextInt64()));
    startTimerHz (10);
}

CrateProcessor::~CrateProcessor()
{
    alive->store (false);
    stopTimer();
    pool.removeAllJobs (true, 20000);
}

bool CrateProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::stereo() && out != juce::AudioChannelSet::mono())
        return false;
    return layouts.getMainInputChannelSet() == out;
}

void CrateProcessor::prepareToPlay (double sampleRate, int)
{
    const bool rateChanged = std::abs (sampleRate - currentSampleRate) > 0.5;
    currentSampleRate = sampleRate;
    audition.prepare (sampleRate);
    if (rateChanged)
    {
        // the loops were rendered for the old rate; the message thread re-renders them
        juce::MessageManager::callAsync ([this, a = alive] { if (a->load()) renderAll(); });
    }
}

// ---------------------------------------------------------------- audio thread

void CrateProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();
    for (int c = getTotalNumInputChannels(); c < getTotalNumOutputChannels(); ++c)
        buffer.clear (c, 0, n);

    bool playing = false;
    double ppq = 0.0, bpm = hostBpm.load();
    if (auto* ph = getPlayHead())
    {
        if (auto pos = ph->getPosition())
        {
            if (auto b = pos->getBpm())
                bpm = *b;
            if (auto p = pos->getPpqPosition())
                ppq = *p;
            playing = pos->getIsPlaying();
        }
    }
    else
    {
        // The standalone app has no host clock: run our own at the last tempo.
        playing = true;
        ppq = freeRunPpq;
        freeRunPpq += n * bpm / (60.0 * currentSampleRate);
    }
    if (bpm > 20.0 && bpm < 400.0)
        hostBpm.store (bpm);
    hostPlaying.store (playing);
    hostPpq.store (ppq);

    // Listen: mono mixdown of what comes in, before the picks are added.
    int state = listenState.load();
    if (state == (int) ListenState::waiting && playing)
        listenState.compare_exchange_strong (state, (int) ListenState::capturing);
    if (listenState.load() == (int) ListenState::capturing && playing)
    {
        audioWriting.store (true);
        if (listenState.load() == (int) ListenState::capturing)
        {
            int w = captureWritten.load();
            const int take = juce::jmin (n, captureTarget - w);
            const int inCh = juce::jmax (1, getTotalNumInputChannels());
            const float scale = 1.0f / (float) inCh;
            for (int i = 0; i < take; ++i)
            {
                float v = 0.0f;
                for (int c = 0; c < inCh && c < buffer.getNumChannels(); ++c)
                    v += buffer.getSample (c, i);
                capture[(size_t) (w + i)] = v * scale;
            }
            w += take;
            captureWritten.store (w);
            if (w >= captureTarget)
                listenState.store ((int) ListenState::analyzing);
        }
        audioWriting.store (false);
    }

    audition.process (buffer, playing, ppq, bpm);
}

// ---------------------------------------------------------------- Listen

void CrateProcessor::startListening (int bars)
{
    cancelListening();
    listenBars = juce::jlimit (1, 32, bars);
    const double bpm = hostBpm.load();
    const double seconds = listenBars * 4.0 * 60.0 / bpm;
    captureTarget = (int) std::ceil (seconds * currentSampleRate);
    capture.assign ((size_t) captureTarget, 0.0f);
    captureWritten.store (0);
    analysisLaunched = false;
    listenState.store ((int) ListenState::waiting);
    setStatus ("Listening for " + juce::String (listenBars) + " bars. Press play if the track isn't running.");
}

void CrateProcessor::cancelListening()
{
    listenState.store ((int) ListenState::idle);
    while (audioWriting.load())
        std::this_thread::yield();
}

float CrateProcessor::getListenProgress() const
{
    return captureTarget > 0 ? (float) captureWritten.load() / (float) captureTarget : 0.0f;
}

void CrateProcessor::finishCapture()
{
    analysisLaunched = true;
    auto mono = std::make_shared<std::vector<float>> (capture.begin(), capture.begin() + captureWritten.load());
    const double sr = currentSampleRate;
    setStatus ("Reading the track...");
    pool.addJob ([this, mono, sr, a = alive]
    {
        // Same path as the web app: mono at 22.05 kHz, then the track reader.
        auto analysis = crate::toAnalysisMono ({ *mono }, sr, 480.0);
        auto profile = std::make_shared<crate::Profile> (crate::analyzeTrack (analysis.data(), analysis.size(), crate::kAnalysisRate));
        juce::MessageManager::callAsync ([this, a, profile]
        {
            if (! a->load())
                return;
            listenState.store ((int) ListenState::idle);
            applyReference (*profile);
        });
    });
}

void CrateProcessor::applyReference (crate::Profile profile)
{
    reference = std::move (profile);
    // The project follows the track: its key, and the host's tempo.
    project.manualKey = crate::Key { reference->key.pc, reference->key.mode };
    rerank (true);
    const auto& f = reference->feel;
    setStatus ("Heard " + keyName (*project.manualKey) + " (" + juce::String (crate::camelot (reference->key.pc, reference->key.mode))
               + "), " + juce::String (f.brightnessLabel) + " and " + juce::String (f.busynessLabel)
               + ", at " + juce::String (hostBpm.load(), 1) + " BPM."
               + (library.rootFolder() == juce::File() ? " Press Samples folder... to hear the picks." : ""));
}

crate::Reference CrateProcessor::makeReference() const
{
    crate::Reference r;
    r.bpm = hostBpm.load();
    if (reference)
    {
        r.pc = reference->key.pc;
        r.mode = reference->key.mode;
        r.feel = reference->feel;
        r.hasFeel = true;
    }
    else if (project.manualKey)
    {
        r.pc = project.manualKey->root;
        r.mode = project.manualKey->mode;
        r.hasFeel = false;
    }
    return r;
}

// ---------------------------------------------------------------- picks

void CrateProcessor::rerank (bool autoPick)
{
    renderedBpm = hostBpm.load();
    project.targetBpm = renderedBpm;
    const auto& lib = library.data();
    if (lib.samples.empty() || (! reference && ! project.manualKey))
    {
        for (auto& r : ranked)
            r.clear();
        sendChangeMessage();
        return;
    }
    const auto ref = makeReference();
    std::set<std::string> taken;
    for (size_t i = 0; i < slots.size() && i < (size_t) numSlots; ++i)
    {
        auto& slot = slots[i];
        if (! slot.enabled)
        {
            ranked[i].clear();
            continue;
        }
        ranked[i] = crate::rankForSlot (slot, project, ref, slots, lib);
        if (autoPick)
        {
            bool stillThere = false;
            for (const auto& m : ranked[i])
                if (m.sample->relPath == slot.pickPath)
                    stillThere = true;
            if (! stillThere || taken.count (slot.pickPath) > 0)
            {
                slot.pickPath.clear();
                for (const auto& m : ranked[i])
                    if (taken.count (m.sample->relPath) == 0)
                    {
                        slot.pickPath = m.sample->relPath;
                        break;
                    }
            }
        }
        if (! slot.pickPath.empty())
            taken.insert (slot.pickPath);
    }
    renderAll();
    sendChangeMessage();
}

void CrateProcessor::choosePick (int i, const std::string& relPath)
{
    slots[(size_t) i].pickPath = relPath;
    // The Keys pick can set the key for Bass, and every pick changes the
    // "already used" notes, so refresh the lists without moving other picks.
    rerank (false);
}

void CrateProcessor::nextPick (int i)
{
    const auto& list = ranked[(size_t) i];
    if (list.empty())
        return;
    std::set<std::string> taken;
    for (int s = 0; s < numSlots; ++s)
        if (s != i && slots[(size_t) s].enabled)
            taken.insert (slots[(size_t) s].pickPath);
    size_t at = 0;
    for (size_t k = 0; k < list.size(); ++k)
        if (list[k].sample->relPath == slots[(size_t) i].pickPath)
            at = k;
    for (size_t step = 1; step <= list.size(); ++step)
    {
        const auto& m = list[(at + step) % list.size()];
        if (taken.count (m.sample->relPath) == 0)
        {
            choosePick (i, m.sample->relPath);
            return;
        }
    }
}

void CrateProcessor::rerollAll()
{
    std::set<std::string> taken;
    for (int s = 0; s < numSlots; ++s)
        if (slots[(size_t) s].enabled && locked[(size_t) s])
            taken.insert (slots[(size_t) s].pickPath);
    bool any = false;
    for (int i = 0; i < numSlots; ++i)
    {
        auto& slot = slots[(size_t) i];
        const auto& list = ranked[(size_t) i];
        if (! slot.enabled || locked[(size_t) i] || list.empty())
            continue;
        size_t at = list.size() - 1;
        for (size_t k = 0; k < list.size(); ++k)
            if (list[k].sample->relPath == slot.pickPath)
                at = k;
        for (size_t step = 1; step <= list.size(); ++step)
        {
            const auto& m = list[(at + step) % list.size()];
            if (taken.count (m.sample->relPath) == 0)
            {
                slot.pickPath = m.sample->relPath;
                any = true;
                break;
            }
        }
        taken.insert (slot.pickPath);
    }
    if (any)
        rerank (false);
}

void CrateProcessor::setSlotEnabled (int i, bool on)
{
    slots[(size_t) i].enabled = on;
    if (! on)
    {
        slots[(size_t) i].pickPath.clear();
        audition.setOn (i, false);
    }
    rerank (true);
}

void CrateProcessor::setProjectKey (std::optional<crate::Key> key)
{
    project.manualKey = key;
    rerank (false);
}

void CrateProcessor::setUnifyKey (bool on)
{
    project.unifyKey = on;
    rerank (false);
}

// ---------------------------------------------------------------- rendering

void CrateProcessor::renderAll()
{
    for (int i = 0; i < numSlots; ++i)
        renderSlot (i);
}

void CrateProcessor::renderSlot (int i)
{
    const int gen = ++renderGen[(size_t) i];
    const auto& slot = slots[(size_t) i];
    const auto* s = slot.pickPath.empty() ? nullptr : library.data().byPath (slot.pickPath);
    if (s == nullptr || ! slot.enabled)
    {
        renderedKey[(size_t) i] = {};
        peaks[(size_t) i].clear();
        audition.setLoop (i, nullptr);
        exportFiles[(size_t) i] = juce::File();
        pickAudio[(size_t) i] = PickAudio::none;
        return;
    }
    const auto file = library.fileFor (s->relPath);
    if (! file.existsAsFile())
    {
        renderedKey[(size_t) i] = {};
        peaks[(size_t) i].clear();
        audition.setLoop (i, nullptr);
        exportFiles[(size_t) i] = juce::File();
        pickAudio[(size_t) i] = library.rootFolder() == juce::File() ? PickAudio::noFolder : PickAudio::notFound;
        sendChangeMessage();
        return;
    }

    crate::RenderRequest rq;
    rq.targetBpm = hostBpm.load();
    rq.sampleBpm = crate::effectiveBpm (*s, rq.targetBpm);
    rq.semitones = crate::slotShift (slot, *s, project, slots, library.data());
    rq.tonal = slot.type != "drums";
    rq.bars = juce::jlimit (1, 16, crate::naturalBars (s->duration, rq.sampleBpm));

    juce::String keyText = s->effKey();
    if (rq.semitones != 0)
        if (auto pk = crate::resolveProjectKey (project, slots, library.data()))
            keyText = keyName (*pk);
    const auto outName = safeFileName (juce::String (slot.label) + " - " + file.getFileNameWithoutExtension() + " "
                                       + juce::String (juce::roundToInt (rq.targetBpm)) + "bpm "
                                       + keyText.replace ("#", "s").replace (" ", "")) + ".wav";
    const auto outFile = exportFolder.getChildFile (outName);
    const double hostRate = currentSampleRate;
    // Same sound, tempo, pitch and rate as what's already playing: keep it.
    const auto renderKey = file.getFullPathName() + "|" + juce::String (rq.targetBpm, 3) + "|" + juce::String (rq.sampleBpm, 3) + "|"
                           + juce::String (rq.semitones) + "|" + juce::String (rq.bars) + "|" + juce::String (hostRate, 1);
    if (renderKey == renderedKey[(size_t) i] && pickAudio[(size_t) i] == PickAudio::ready)
        return;
    renderedKey[(size_t) i] = {};
    pickAudio[(size_t) i] = PickAudio::loading;
    sendChangeMessage();

    pool.addJob ([this, i, gen, file, rq, hostRate, outFile, renderKey, a = alive]
    {
        crate::Channels in;
        double inRate = 0;
        if (! library.readAudio (file, in, inRate))
        {
            juce::MessageManager::callAsync ([this, i, gen, a, file]
            {
                if (! a->load() || gen != renderGen[(size_t) i]) return;
                pickAudio[(size_t) i] = PickAudio::unreadable;
                setStatus ("Couldn't read " + file.getFileName() + ".");
            });
            return;
        }

        // For playback: the host's rate, no end fade, so it loops seamlessly.
        auto play = rq;
        play.outRate = hostRate;
        auto loopCh = crate::renderPick (in, inRate, play, false);
        auto loop = std::make_shared<juce::AudioBuffer<float>> ((int) loopCh.size(), loopCh.empty() ? 0 : (int) loopCh[0].size());
        for (int c = 0; c < loop->getNumChannels(); ++c)
            std::copy (loopCh[(size_t) c].begin(), loopCh[(size_t) c].end(), loop->getWritePointer (c));

        // For drag-out: 44.1 kHz, 24-bit, with the web app's short end fade.
        auto exp = rq;
        exp.outRate = 44100.0;
        auto wav = crate::renderPick (in, inRate, exp, true);
        bool wrote = false;
        if (! wav.empty() && outFile.getParentDirectory().createDirectory())
        {
            outFile.deleteFile();
            std::unique_ptr<juce::FileOutputStream> stream (outFile.createOutputStream());
            if (stream != nullptr)
            {
                juce::WavAudioFormat fmt;
                std::unique_ptr<juce::AudioFormatWriter> writer (fmt.createWriterFor (stream.get(), 44100.0, (unsigned int) wav.size(), 24, {}, 0));
                if (writer != nullptr)
                {
                    stream.release(); // the writer owns it now
                    std::vector<const float*> ptrs;
                    for (auto& ch : wav)
                        ptrs.push_back (ch.data());
                    wrote = writer->writeFromFloatArrays (ptrs.data(), (int) ptrs.size(), (int) wav[0].size());
                }
            }
        }

        // a small outline for the card's waveform
        auto outline = std::make_shared<std::vector<float>> (240, 0.0f);
        if (loop->getNumSamples() > 0)
        {
            const int len = loop->getNumSamples(), step = juce::jmax (1, len / 240);
            float top = 1.0e-6f;
            for (int x = 0; x < 240; ++x)
            {
                float pk = 0.0f;
                for (int k = x * step; k < juce::jmin (len, (x + 1) * step); k += 2)
                    pk = juce::jmax (pk, std::abs (loop->getSample (0, k)));
                (*outline)[(size_t) x] = pk;
                top = juce::jmax (top, pk);
            }
            for (auto& v : *outline)
                v /= top;
        }

        juce::MessageManager::callAsync ([this, i, gen, a, loop, outFile, wrote, outline, renderKey, bars = rq.bars]
        {
            if (! a->load() || gen != renderGen[(size_t) i])
                return;
            const bool ok = loop->getNumSamples() > 0;
            peaks[(size_t) i] = ok ? *outline : std::vector<float>();
            loopBars[(size_t) i] = bars;
            renderedKey[(size_t) i] = ok ? renderKey : juce::String();
            audition.setLoop (i, ok ? std::make_unique<juce::AudioBuffer<float>> (*loop) : nullptr);
            exportFiles[(size_t) i] = wrote ? outFile : juce::File();
            pickAudio[(size_t) i] = ok ? PickAudio::ready : PickAudio::unreadable;
            sendChangeMessage();
        });
    });
}

int CrateProcessor::saveAll (const juce::File& folder)
{
    int n = 0;
    if (! folder.createDirectory())
        return 0;
    for (int i = 0; i < numSlots; ++i)
    {
        const auto& f = exportFiles[(size_t) i];
        if (f.existsAsFile() && f.copyFileTo (folder.getChildFile (f.getFileName())))
            ++n;
    }
    setStatus ("Saved " + juce::String (n) + (n == 1 ? " WAV" : " WAVs") + " to " + folder.getFullPathName() + ".");
    return n;
}

// ---------------------------------------------------------------- library

juce::String CrateProcessor::loadIndex (const juce::File& file)
{
    for (auto& r : ranked)
        r.clear(); // the old matches point into the old library
    const auto err = library.loadIndex (file);
    if (err.isNotEmpty())
    {
        setStatus (err);
        return err;
    }
    setStatus ("Loaded " + juce::String ((int) library.data().samples.size()) + " sounds from " + file.getFileName() + ".");
    rerank (true);
    return {};
}

void CrateProcessor::setSamplesFolder (const juce::File& folder)
{
    library.setRoot (folder);
    scanFolder();
}

void CrateProcessor::scanFolder()
{
    const auto folder = library.rootFolder();
    if (! folder.isDirectory())
        return;
    scanning = true;
    setStatus ("Looking through " + folder.getFileName() + "...");
    renderAll(); // whatever is already found by path can start now
    pool.addJob ([this, folder, a = alive]
    {
        auto names = SampleLibrary::scanNames (folder);
        juce::MessageManager::callAsync ([this, a, folder, names]
        {
            if (! a->load() || library.rootFolder() != folder)
                return;
            library.setNameIndex (names);
            scanning = false;
            const int total = (int) library.data().samples.size();
            if (total > 0)
            {
                const int found = library.countFound();
                setStatus ("Found " + juce::String (found) + " of " + juce::String (total) + " sounds in " + folder.getFileName() + "."
                           + (found == 0 ? " Pick the folder that holds the packs you loaded in the web app." : ""));
            }
            renderAll();
            sendChangeMessage();
        });
    });
}

// ---------------------------------------------------------------- timer and status

void CrateProcessor::timerCallback()
{
    if (getListenState() == ListenState::analyzing && ! analysisLaunched)
        finishCapture();

    // Re-match and re-render when the host's tempo settles somewhere new.
    const double bpm = hostBpm.load();
    if (std::abs (bpm - renderedBpm) > 0.05)
    {
        if (++bpmSteadyTicks >= 5 && std::abs (bpm - lastSeenBpm) < 0.01)
        {
            bpmSteadyTicks = 0;
            rerank (true);
        }
        if (std::abs (bpm - lastSeenBpm) >= 0.01)
            bpmSteadyTicks = 0;
    }
    lastSeenBpm = bpm;
}

void CrateProcessor::setStatus (const juce::String& s)
{
    status = s;
    sendChangeMessage();
}

// ---------------------------------------------------------------- state

void CrateProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    juce::XmlElement xml ("CrateAlchemistListen");
    xml.setAttribute ("version", 1);
    xml.setAttribute ("index", library.indexFile().getFullPathName());
    xml.setAttribute ("root", library.rootFolder().getFullPathName());
    xml.setAttribute ("bars", listenBars);
    xml.setAttribute ("unify", project.unifyKey);
    xml.setAttribute ("key", project.manualKey ? keyName (*project.manualKey) : juce::String());
    xml.setAttribute ("quantize", audition.getQuantize());
    if (reference)
        xml.createNewChildElement ("Reference")->addTextElement (reference->toJson().dump());
    for (int i = 0; i < numSlots; ++i)
    {
        auto* e = xml.createNewChildElement ("Slot");
        e->setAttribute ("i", i);
        e->setAttribute ("enabled", slots[(size_t) i].enabled);
        e->setAttribute ("pick", juce::String (slots[(size_t) i].pickPath));
        e->setAttribute ("on", audition.isOn (i));
        e->setAttribute ("vol", (double) audition.getVolume (i));
        e->setAttribute ("pan", (double) audition.getPan (i));
        e->setAttribute ("solo", audition.isSolo (i));
        e->setAttribute ("locked", locked[(size_t) i]);
    }
    copyXmlToBinary (xml, destData);
}

void CrateProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    std::shared_ptr<juce::XmlElement> xml (getXmlFromBinary (data, sizeInBytes));
    if (xml == nullptr || ! xml->hasTagName ("CrateAlchemistListen"))
        return;
    // Hosts may call this off the message thread, so do the work there.
    juce::MessageManager::callAsync ([this, xml, a = alive]
    {
        if (! a->load())
            return;
        listenBars = xml->getIntAttribute ("bars", 8);
        project.unifyKey = xml->getBoolAttribute ("unify", true);
        audition.setQuantize (xml->getIntAttribute ("quantize", AuditionEngine::beat));
        if (auto k = crate::parseKey (xml->getStringAttribute ("key").toStdString()))
            project.manualKey = *k;
        else
            project.manualKey.reset();
        reference.reset();
        if (auto* r = xml->getChildByName ("Reference"))
        {
            try { reference = crate::Profile::fromJson (crate::Json::parse (r->getAllSubText().toStdString())); }
            catch (const std::exception&) {}
        }
        for (auto* e : xml->getChildWithTagNameIterator ("Slot"))
        {
            const int i = e->getIntAttribute ("i", -1);
            if (i < 0 || i >= numSlots)
                continue;
            slots[(size_t) i].enabled = e->getBoolAttribute ("enabled", slots[(size_t) i].enabled);
            slots[(size_t) i].pickPath = e->getStringAttribute ("pick").toStdString();
            audition.setOn (i, e->getBoolAttribute ("on", false));
            audition.setVolume (i, (float) e->getDoubleAttribute ("vol", 0.8));
            audition.setPan (i, (float) e->getDoubleAttribute ("pan", 0.0));
            audition.setSolo (i, e->getBoolAttribute ("solo", false));
            locked[(size_t) i] = e->getBoolAttribute ("locked", false);
        }
        const juce::File root (xml->getStringAttribute ("root"));
        const juce::File index (xml->getStringAttribute ("index"));
        if (index.existsAsFile() && library.loadIndex (index).isEmpty())
            rerank (true);
        if (root.isDirectory())
        {
            library.setRoot (root);
            scanFolder();
        }
        setStatus (reference ? "Picked up where you left off." : status);
    });
}

juce::AudioProcessorEditor* CrateProcessor::createEditor()
{
    return new CrateEditor (*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new CrateProcessor();
}
