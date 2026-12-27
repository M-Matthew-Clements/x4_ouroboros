#include "PluginProcessor.h"
#include "PluginEditor.h"

namespace
{
    // 4-point Catmull-Rom interpolation
    inline float herm (float ym1, float y0, float y1, float y2, float f)
    {
        const float c1 = 0.5f * (y1 - ym1);
        const float c2 = ym1 - 2.5f * y0 + 2.0f * y1 - 0.5f * y2;
        const float c3 = 0.5f * (y2 - ym1) + 1.5f * (y0 - y1);
        return ((c3 * f + c2) * f + c1) * f + y0;
    }

    // interpolate wrapping inside the region [lo, hi) (loops)
    inline float hermLoop (const float* x, int lo, int hi, int i, float f)
    {
        const int rl = hi - lo;
        auto t = [&] (int k) { if (k < lo) k += rl; else if (k >= hi) k -= rl; return x[k]; };
        return herm (t (i - 1), t (i), t (i + 1), t (i + 2), f);
    }

    // interpolate with silence outside the whole buffer (one-shots, shots)
    inline float hermOnce (const float* x, int len, int i, float f)
    {
        auto t = [&] (int k) { return (k < 0 || k >= len) ? 0.0f : x[k]; };
        return herm (t (i - 1), t (i), t (i + 1), t (i + 2), f);
    }

    struct Region { int lo, hi; };
    inline Region regionOf (const Scene& sc, int len)
    {
        int lo = (int) (sc.start.load() * (float) len);
        int hi = (int) (sc.end.load() * (float) len);
        lo = juce::jlimit (0, juce::jmax (0, len - 64), lo);
        hi = juce::jlimit (lo + 64, len, hi);
        return { lo, hi };
    }

    const double kRatios[5] = { 0.25, 0.5, 1.0, 2.0, 4.0 };
}

void x4Log (const juce::String& message)
{
    juce::File::getSpecialLocation (juce::File::tempDirectory)
        .getChildFile ("x4_ouroboros_log.txt")
        .appendText (juce::Time::getCurrentTime().toString (true, true, true, true) + "  " + message + "\n");
}

X4Processor::X4Processor()
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "STATE", createLayout())
{
    for (int k = 0; k < fx::kMasterParams; ++k)
        mst[k] = fx::masterDefs()[k].def;
    juce::SystemStats::setApplicationCrashHandler ([] (void*)
    {
        x4Log ("CRASH. Backtrace:\n" + juce::SystemStats::getStackBacktrace());
    });
    x4Log (juce::String ("---- start, build ") + __DATE__ + " " + __TIME__);
    bpmParam = apvts.getRawParameterValue ("bpm");
    masterParam = apvts.getRawParameterValue ("master");
    fadeParam = apvts.getRawParameterValue ("fadetime");
    hitNowParam = apvts.getRawParameterValue ("hitnow");
    for (auto& v : voices)
        v.inBuf.setSize (2, kMaxIn);
    tracks[0].longTrack = true;
    tracks[1].longTrack = true;
    setFxType (0, 0, fx::Delay);
    setFxType (1, 0, fx::Reverb);
    x4Log ("processor constructed");
}

X4Processor::~X4Processor()
{
    midiIns.clear();
    *alive = false;
    for (int i = 0; i < 500 && pendingLoads.load() > 0; ++i)
        juce::Thread::sleep (10);
}

juce::AudioProcessorValueTreeState::ParameterLayout X4Processor::createLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> p;
    p.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "bpm", 1 }, "BPM", juce::NormalisableRange<float> (40.0f, 220.0f, 0.1f), 96.0f));
    p.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "master", 1 }, "Master",
        juce::NormalisableRange<float> (-60.0f, 6.0f, 0.1f), 0.0f));
    p.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "fadetime", 1 }, "Fade time",
        juce::NormalisableRange<float> (0.1f, 30.0f, 0.1f, 0.5f), 2.0f));
    p.push_back (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "hitnow", 1 }, "Instant pad hits", false));
    return { p.begin(), p.end() };
}

void X4Processor::prepareToPlay (double sampleRate, int)
{
    x4Log ("prepareToPlay sr=" + juce::String (sampleRate));
    hostRate = sampleRate;
    trackBuf.setSize (2, kChunk);
    voiceBuf.setSize (2, kChunk);
    trkOut.setSize (2 * kTracks, kChunk);
    busBuf.setSize (2 * kBuses, kChunk);
    fxTmp.setSize (2, kChunk);
    for (auto& bs : busState)
    {
        for (auto& inst : bs.inst)
            inst.prepare (sampleRate);
        for (int s = 0; s < 2; ++s)
        {
            bs.lastType[s] = 0;
            bs.quiet[s] = 0;
            bs.idle[s] = true;
        }
        bs.limGain = 1.0f;
        bs.limEnv = 0.0f;
        bs.retLast = 0.8f;
        bs.scGain = 1.0f;
        bs.scOpen = false;
        bs.scSince = 1000000;
    }
    midiCollector.reset (sampleRate);
    devMidi.ensureSize (4096);
    masterChain.prepare (sampleRate);
    masterTmp.assign (8192, 0.0f);
    setLatencySamples (masterChain.latency());
    masterGain.reset (sampleRate, 0.02);
    masterGain.setCurrentAndTargetValue (juce::Decibels::decibelsToGain (masterParam->load()));

    for (auto& v : voices)
    {
        v.active = false;
        v.stepsOn = false;
        v.flt.reset();
        for (auto& s : v.shots) s.active = false;
        v.scGain = 1.0f;
        v.stretch.presetCheaper (2, (float) sampleRate);
        v.rs0.assign ((size_t) v.stretch.outputSeekLength (4.0f) + 16, 0.0f);
        v.rs1.assign (v.rs0.size(), 0.0f);
        // Warm-up so the library allocates its internal buffers now, not on the audio thread.
        std::vector<float> dummy ((size_t) v.stretch.outputSeekLength (4.0f) + 16, 0.0f);
        float* p[2] = { dummy.data(), dummy.data() };
        v.stretch.outputSeek (p, v.stretch.outputSeekLength (4.0f));
        v.stretch.reset();
    }
    clockPos = 0.0;
    wasRunning = false;
    x4Log ("prepareToPlay done");
}

bool X4Processor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

// ------------------------------------------------------------------ UI-side

int X4Processor::targetScene (int t) const
{
    const int p = tracks[t].pend.load();
    return p >= 0 ? p : tracks[t].cur.load();
}

void X4Processor::pickScene (int t, int k)
{
    tracks[t].forceMode = 0;
    pickSceneImpl (t, k);
}

void X4Processor::pickSceneImpl (int t, int k)
{
    auto& tr = tracks[t];
    if (tr.pend.load() == k || k == tr.cur.load())
    {
        tr.pend = -1;                   // tapping the pending scene cancels it
        return;
    }
    if (tr.playing.load() && running.load())
        tr.pend = k;                    // switch on the next bar line
    else
    {
        tr.pend = -1;
        tr.cur = k;
    }
}

juce::int64 X4Processor::uniqueBytes (int skipT, int skipK, const SampleData* extra) const
{
    // Pasted scenes share one SampleData, so count each distinct sample once.
    std::vector<const SampleData*> seen;
    juce::int64 total = 0;
    auto add = [&] (const SampleData* d)
    {
        if (d == nullptr || std::find (seen.begin(), seen.end(), d) != seen.end())
            return;
        seen.push_back (d);
        total += d->bytes();
    };
    for (int t = 0; t < kTracks; ++t)
        for (int k = 0; k < kScenes; ++k)
            if (! (t == skipT && k == skipK))
                add (tracks[t].scenes[k].data.get());
    add (extra);
    return total;
}

void X4Processor::loadSceneAsync (int t, int k, const juce::File& file, bool guessBars)
{
    const bool isLong = tracks[t].longTrack.load();
    const juce::int64 slotCap = isLong ? longSlotCap : normalSlotCap;
    const juce::int64 usedOthers = uniqueBytes (t, k);
    auto token = alive;

    statusMessage = "Loading " + file.getFileName() + "...";
    ++pendingLoads;

    juce::Thread::launch ([this, token, t, k, file, isLong, slotCap, usedOthers, guessBars]
    {
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (file));
        std::shared_ptr<SampleData> sd;
        juce::String err;

        if (reader == nullptr)
            err = "Unsupported file (use WAV, AIFF or FLAC)";
        else if (reader->lengthInSamples < 64)
            err = "File is too short";
        else
        {
            const int numCh = reader->numChannels == 1 ? 1 : 2;
            const juce::int64 bytes = reader->lengthInSamples * numCh * (juce::int64) sizeof (float);
            const double mins = (double) reader->lengthInSamples / reader->sampleRate / 60.0;
            if (bytes > slotCap)
                err = "Too big for a " + juce::String (isLong ? "LONG" : "normal") + " track ("
                      + juce::String (mins, 1) + " min). "
                      + (isLong ? "Use a shorter file." : "Use a LONG track or a shorter file.");
            else if (usedOthers + bytes > totalBudgetBytes)
                err = "Sample memory budget is full. Clear a scene first.";
            else
            {
                sd = std::make_shared<SampleData>();
                sd->buf.setSize (numCh, (int) reader->lengthInSamples);
                sd->rate = reader->sampleRate;
                if (! reader->read (&sd->buf, 0, (int) reader->lengthInSamples, 0, true, true))
                {
                    sd = nullptr;
                    err = "Could not read the file";
                }
                else
                {
                    const int total = sd->buf.getNumSamples(), bins = 1000;
                    sd->peaks.assign ((size_t) bins * 2, 0.0f);
                    const float* a = sd->buf.getReadPointer (0);
                    const float* b = numCh > 1 ? sd->buf.getReadPointer (1) : a;
                    for (int k = 0; k < bins; ++k)
                    {
                        const int s0 = (int) ((juce::int64) total * k / bins), s1 = juce::jmax (s0 + 1, (int) ((juce::int64) total * (k + 1) / bins));
                        float mn = 1.0f, mx = -1.0f;
                        for (int i = s0; i < s1 && i < total; ++i)
                        {
                            const float s = 0.5f * (a[i] + b[i]);
                            mn = juce::jmin (mn, s);
                            mx = juce::jmax (mx, s);
                        }
                        sd->peaks[(size_t) k * 2] = mn;
                        sd->peaks[(size_t) k * 2 + 1] = mx;
                    }
                }
            }
        }

        juce::MessageManager::callAsync ([this, token, t, k, sd, err, file, guessBars]
        {
            if (token->load())
                applyLoaded (t, k, sd, err, file, guessBars);
        });
        --pendingLoads;
    });
}

void X4Processor::applyLoaded (int t, int k, std::shared_ptr<SampleData> sd, const juce::String& err,
                               const juce::File& file, bool guessBars)
{
    if (sd == nullptr)
    {
        statusMessage = err;
        return;
    }

    auto& sc = tracks[t].scenes[k];
    if (uniqueBytes (t, k) + sd->bytes() > totalBudgetBytes)
    {
        statusMessage = "Sample memory budget is full. Clear a scene first.";
        return;
    }

    std::shared_ptr<SampleData> oldData;
    {
        const juce::ScopedLock sl (dataLock);
        oldData = std::move (sc.data);
        sc.data = sd;
        sc.gen++;
    }
    bytesUsed = uniqueBytes();
    sc.name = file.getFileNameWithoutExtension();
    sc.path = file.getFullPathName();

    // Guess a sensible bar count from the sample length and current tempo.
    if (guessBars)
    {
    sc.start = 0.0f;
    sc.end = 1.0f;
    sc.stretch = StretchOff;                // new samples start in free play
    const double barSec = 240.0 / (double) bpmNow();
    const double est = ((double) sd->buf.getNumSamples() / sd->rate) / barSec;
    int best = 1;
    double bestDist = 1e9;
    for (int b : { 1, 2, 4, 8, 16 })
    {
        const double d = std::abs (std::log2 (est / (double) b));
        if (d < bestDist) { bestDist = d; best = b; }
    }
    sc.bars = best;
    }

    statusMessage = "Loaded " + sc.name + " into track " + juce::String (t + 1) + ", scene " + juce::String (k + 1);
    // oldData is released here, on the message thread
}

bool X4Processor::startResample (int bars, int destT, int destK)
{
    if (recState.load() != 0)
    {
        statusMessage = "Resample already in progress";
        return false;
    }
    if (! running.load())
    {
        statusMessage = "Press PLAY first: resampling starts on the next bar line";
        return false;
    }
    bars = juce::jlimit (1, 16, bars);
    const double barLen = 240.0 / (double) bpmNow() * hostRate;
    const int target = (int) std::llround (barLen * bars);
    const juce::int64 bytes = (juce::int64) target * 2 * (juce::int64) sizeof (float);
    if (destT >= 0)
    {
        const juce::int64 cap = tracks[destT].longTrack.load() ? longSlotCap : normalSlotCap;
        if (bytes > cap)
        {
            statusMessage = "Take is too big for that track (" + juce::String (bars) + " bars). Use fewer bars or a LONG track.";
            return false;
        }
        if (uniqueBytes (destT, destK) + bytes > totalBudgetBytes)
        {
            statusMessage = "Sample memory budget is full. Clear a scene first.";
            return false;
        }
    }
    std::vector<float> a ((size_t) target + 64, 0.0f), b ((size_t) target + 64, 0.0f);
    {
        const juce::ScopedLock sl (dataLock);
        recBuf[0].swap (a);
        recBuf[1].swap (b);
        recTarget = target;
        recBarsReq = bars;
        recDestT = destT;
        recDestK = destK;
        recLen = 0;
        recSkip = 0;
        recState = 1;
    }
    statusMessage = "Resample armed: " + juce::String (bars) + " bars from the next bar line";
    return true;
}

void X4Processor::cancelResample()
{
    if (recState.load() == 0)
        return;
    {
        const juce::ScopedLock sl (dataLock);
        recState = 0;
        recLen = 0;
    }
    statusMessage = "Resample cancelled";
}

void X4Processor::pollResample()
{
    if (recState.load() != 3)
        return;

    auto sd = std::make_shared<SampleData>();
    sd->buf.setSize (2, recTarget);
    sd->rate = hostRate;
    std::copy (recBuf[0].begin(), recBuf[0].begin() + recTarget, sd->buf.getWritePointer (0));
    std::copy (recBuf[1].begin(), recBuf[1].begin() + recTarget, sd->buf.getWritePointer (1));
    {
        const int total = recTarget, bins = 1000;
        sd->peaks.assign ((size_t) bins * 2, 0.0f);
        const float* a = sd->buf.getReadPointer (0);
        const float* b = sd->buf.getReadPointer (1);
        for (int k = 0; k < bins; ++k)
        {
            const int s0 = (int) ((juce::int64) total * k / bins), s1 = juce::jmax (s0 + 1, (int) ((juce::int64) total * (k + 1) / bins));
            float mn = 1.0f, mx = -1.0f;
            for (int i = s0; i < s1 && i < total; ++i)
            {
                const float s = 0.5f * (a[i] + b[i]);
                mn = juce::jmin (mn, s);
                mx = juce::jmax (mx, s);
            }
            sd->peaks[(size_t) k * 2] = mn;
            sd->peaks[(size_t) k * 2 + 1] = mx;
        }
    }

    // always save to disk, so the scene can be reloaded with the project
    auto dir = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("x4_ouroboros");
    dir.createDirectory();
    auto file = dir.getChildFile ("resample_" + juce::Time::getCurrentTime().formatted ("%Y%m%d_%H%M%S") + "_" + juce::String (recBarsReq) + "bars.wav");
    juce::String saved;
    {
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::FileOutputStream> os (file.createOutputStream());
        if (os != nullptr)
        {
            std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (os.get(), hostRate, 2, 24, {}, 0));
            if (w != nullptr)
            {
                os.release();                       // the writer owns the stream now
                w->writeFromAudioSampleBuffer (sd->buf, 0, recTarget);
                saved = "Saved " + file.getFileName();
            }
        }
        if (saved.isEmpty())
            saved = "Could not write the WAV file";
    }

    const int dt = recDestT, dk = recDestK, bars = recBarsReq;
    {
        const juce::ScopedLock sl (dataLock);
        recState = 0;                                // buffers are free again
        std::vector<float>().swap (recBuf[0]);
        std::vector<float>().swap (recBuf[1]);
    }
    if (dt >= 0)
    {
        applyLoaded (dt, dk, sd, {}, file, false);
        auto& sc = tracks[dt].scenes[dk];
        sc.bars = bars;
        sc.start = 0.0f;
        sc.end = 1.0f;
        sc.stretch = StretchOff;
        sc.loop = true;
        statusMessage = "Resampled " + juce::String (bars) + " bars into track " + juce::String (dt + 1) + ", scene " + juce::String (dk + 1) + ". " + saved;
    }
    else
        statusMessage = "Resampled " + juce::String (bars) + " bars. " + saved + " (Documents/x4_ouroboros)";
}

void X4Processor::clearScene (int t, int k)
{
    auto& sc = tracks[t].scenes[k];
    std::shared_ptr<SampleData> oldData;
    {
        const juce::ScopedLock sl (dataLock);
        oldData = std::move (sc.data);
        sc.gen++;
    }
    bytesUsed = uniqueBytes();
    sc.name = {};
    sc.path = {};
}

void X4Processor::newProject()
{
    running = false;
    for (int t = 0; t < kTracks; ++t)
    {
        auto& tr = tracks[t];
        tr.armed = false;
        tr.mute = false;
        tr.longTrack = false;
        tr.volume = 0.8f;
        tr.pend = -1;
        tr.cur = 0;
        for (int k = 0; k < kScenes; ++k)
        {
            clearScene (t, k);
            Scene fresh;
            tr.scenes[k].copyParamsFrom (fresh);
        }
    }
    for (int b = 0; b <= kBuses; ++b)
    {
        auto& bus = buses[b];
        bus.ret = 0.8f;
        bus.lim = 0.0f;
        bus.scKey = -1;
        bus.scMode = 0;
        bus.scTh = 0.35f; bus.scAm = 0.8f; bus.scAt = 0.1f; bus.scRl = 0.35f; bus.scHd = 0.0f;
        for (int s = 0; s < 2; ++s)
        {
            setFxType (b, s, 0);
            bus.on[s] = false;
            bus.hit[s] = false;
        }
    }
    setFxType (0, 0, fx::Delay);
    setFxType (1, 0, fx::Reverb);
    for (int k = 0; k < fx::kMasterParams; ++k)
        mst[k] = fx::masterDefs()[k].def;
    for (auto* p : getParameters())
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (p))
            rp->setValueNotifyingHost (rp->getDefaultValue());
    projectName = {};
}

juce::File X4Processor::presetFolder (int type)
{
    return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("x4_ouroboros").getChildFile ("presets")
        .getChildFile (juce::String (fx::def (type).name).removeCharacters ("\\/:*?\"<>|"));
}

bool X4Processor::savePreset (int b, int s, const juce::String& rawName)
{
    auto& sl = buses[b].slot[s];
    const int type = sl.type.load();
    const juce::String name = rawName.removeCharacters ("\\/:*?\"<>|").trim();
    if (type == fx::None || name.isEmpty())
        return false;
    auto dir = presetFolder (type);
    dir.createDirectory();
    juce::XmlElement e ("X4Preset");
    e.setAttribute ("effect", fx::def (type).name);
    e.setAttribute ("mode", sl.mode.load());
    e.setAttribute ("mix", (double) sl.mix.load());
    for (int k = 0; k < fx::kMaxParams; ++k)
        e.setAttribute ("p" + juce::String (k), (double) sl.p[k].load());
    const bool ok = e.writeTo (dir.getChildFile (name + ".x4fx"));
    statusMessage = ok ? "Saved preset " + name : "Could not save the preset";
    return ok;
}

bool X4Processor::loadPreset (int b, int s, const juce::File& f)
{
    auto xml = juce::XmlDocument::parse (f);
    if (xml == nullptr || ! xml->hasTagName ("X4Preset"))
    {
        statusMessage = "Not an effect preset";
        return false;
    }
    int type = -1;
    for (int t = 1; t < fx::NumTypes; ++t)
        if (xml->getStringAttribute ("effect") == juce::String (fx::def (t).name))
            type = t;
    if (type < 0)
    {
        statusMessage = "Unknown effect in preset";
        return false;
    }
    auto& sl = buses[b].slot[s];
    if (sl.type.load() != type)
        setFxType (b, s, type);
    const auto& d = fx::def (type);
    for (int k = 0; k < d.numParams; ++k)
        sl.p[k] = juce::jlimit (d.p[k].lo, d.p[k].hi, (float) xml->getDoubleAttribute ("p" + juce::String (k), d.p[k].def));
    sl.mode = juce::jlimit (0, 9, xml->getIntAttribute ("mode", 0));
    sl.mix = juce::jlimit (0.0f, 1.0f, (float) xml->getDoubleAttribute ("mix", 1.0));
    statusMessage = "Loaded preset " + f.getFileNameWithoutExtension();
    return true;
}

juce::File X4Processor::appFolder()
{
    return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("x4_ouroboros");
}

juce::StringArray X4Processor::recentProjects() const
{
    juce::StringArray all, out;
    all.addLines (appFolder().getChildFile ("recent.txt").loadFileAsString());
    for (auto& s : all)
        if (s.isNotEmpty() && juce::File (s).existsAsFile())
            out.add (s);
    return out;
}

void X4Processor::addRecentProject (const juce::File& f)
{
    if (f.getFileName() == "autosave.x4proj")
        return;
    auto list = recentProjects();
    list.removeString (f.getFullPathName());
    list.insert (0, f.getFullPathName());
    while (list.size() > 8)
        list.remove (list.size() - 1);
    appFolder().createDirectory();
    appFolder().getChildFile ("recent.txt").replaceWithText (list.joinIntoString ("\n"));
}

void X4Processor::autosaveIfChanged()
{
    juce::MemoryBlock mb;
    getStateInformation (mb);
    if (mb.getSize() == lastAutosave.getSize() && std::memcmp (mb.getData(), lastAutosave.getData(), mb.getSize()) == 0)
        return;
    if (auto xml = getXmlFromBinary (mb.getData(), (int) mb.getSize()))
    {
        appFolder().createDirectory();
        if (xml->writeTo (appFolder().getChildFile ("autosave.x4proj")))
            lastAutosave = mb;
    }
}

// collectSamples: copy every sample into "<project name> samples" next to the project file and store relative paths,
// so the folder can be moved to another machine.
bool X4Processor::saveProjectTo (const juce::File& f, bool collectSamples)
{
    juce::MemoryBlock mb;
    getStateInformation (mb);
    auto xml = getXmlFromBinary (mb.getData(), (int) mb.getSize());
    if (xml == nullptr)
        return false;
    int copied = 0, failed = 0;
    if (collectSamples)
    {
        const auto dir = f.getParentDirectory().getChildFile (f.getFileNameWithoutExtension() + " samples");
        dir.createDirectory();
        for (auto* te : xml->getChildWithTagNameIterator ("Track"))
            for (auto* se : te->getChildWithTagNameIterator ("Scene"))
            {
                const juce::File src (se->getStringAttribute ("path"));
                if (! src.existsAsFile())
                    continue;
                auto dst = dir.getChildFile (src.getFileName());
                if (dst.existsAsFile() && dst.getSize() != src.getSize())
                    dst = dir.getChildFile ("t" + juce::String (te->getIntAttribute ("i") + 1) + "s" + juce::String (se->getIntAttribute ("k") + 1) + "_" + src.getFileName());
                const bool ok = dst == src || (dst.existsAsFile() && dst.getSize() == src.getSize()) || src.copyFileTo (dst);
                if (ok) { se->setAttribute ("path", dir.getFileName() + "/" + dst.getFileName()); ++copied; }
                else ++failed;
            }
    }
    const bool ok = xml->writeTo (f);
    if (ok)
    {
        projectName = f.getFileNameWithoutExtension();
        addRecentProject (f);
    }
    statusMessage = ! ok ? "Could not write " + f.getFullPathName()
                         : "Saved project " + f.getFileName() + (collectSamples ? " with " + juce::String (copied) + " samples copied" + (failed ? " (" + juce::String (failed) + " could not be copied)" : "") : "");
    return ok;
}

bool X4Processor::loadProjectFrom (const juce::File& f)
{
    auto xml = juce::XmlDocument::parse (f);
    if (xml == nullptr || ! xml->hasTagName ("X4State"))
    {
        statusMessage = "That is not an x4 ouroboros project file";
        return false;
    }
    // resolve sample paths: relative to the project, else the stored absolute path, else by file name next to the project
    const auto dir = f.getParentDirectory();
    juce::StringArray missing;
    for (auto* te : xml->getChildWithTagNameIterator ("Track"))
        for (auto* se : te->getChildWithTagNameIterator ("Scene"))
        {
            const auto stored = se->getStringAttribute ("path");
            if (stored.isEmpty())
                continue;
            juce::File found;
            if (! juce::File::isAbsolutePath (stored) && dir.getChildFile (stored).existsAsFile())
                found = dir.getChildFile (stored);
            else if (juce::File::isAbsolutePath (stored) && juce::File (stored).existsAsFile())
                found = juce::File (stored);
            else
            {
                const auto name = juce::File (stored.replaceCharacter ('\\', '/')).getFileName();
                for (auto cand : { dir.getChildFile (name), dir.getChildFile (f.getFileNameWithoutExtension() + " samples").getChildFile (name) })
                    if (cand.existsAsFile()) { found = cand; break; }
            }
            if (found != juce::File())
                se->setAttribute ("path", found.getFullPathName());
            else
            {
                missing.add (juce::File (stored.replaceCharacter ('\\', '/')).getFileName());
                se->setAttribute ("path", "");
            }
        }
    newProject();
    juce::MemoryBlock mb;
    copyXmlToBinary (*xml, mb);
    setStateInformation (mb.getData(), (int) mb.getSize());
    projectName = f.getFileNameWithoutExtension();
    addRecentProject (f);
    statusMessage = "Opened project " + f.getFileName() + (missing.isEmpty() ? " (samples load in the background)"
        : ". MISSING " + juce::String (missing.size()) + " sample" + (missing.size() > 1 ? "s" : "") + ": " + missing.joinIntoString (", ", 0, 3) + (missing.size() > 3 ? ", ..." : ""));
    return true;
}

void X4Processor::trimScene (int t, int k)
{
    auto& sc = tracks[t].scenes[k];
    auto src = sc.data;
    if (src == nullptr)
    {
        statusMessage = "Nothing to trim: this scene is empty";
        return;
    }
    const int total = src->buf.getNumSamples();
    const int a = juce::jlimit (0, total - 2, (int) std::floor ((double) sc.start.load() * total));
    const int b = juce::jlimit (a + 1, total, (int) std::ceil ((double) sc.end.load() * total));
    if (b - a >= total - 1)
    {
        statusMessage = "Move the start / end handles in first, then press Trim";
        return;
    }
    const int len = b - a;
    auto sd = std::make_shared<SampleData>();
    sd->rate = src->rate;
    sd->buf.setSize (src->buf.getNumChannels(), len);
    for (int c = 0; c < src->buf.getNumChannels(); ++c)
        sd->buf.copyFrom (c, 0, src->buf, c, a, len);
    {
        const int bins = 1000;
        sd->peaks.assign ((size_t) bins * 2, 0.0f);
        for (int kbin = 0; kbin < bins; ++kbin)
        {
            const int s0 = (int) ((juce::int64) len * kbin / bins), s1 = juce::jmax (s0 + 1, (int) ((juce::int64) len * (kbin + 1) / bins));
            float mn = 1.0f, mx = -1.0f;
            for (int i = s0; i < s1 && i < len; ++i)
            {
                float s = 0.0f;
                for (int c = 0; c < sd->buf.getNumChannels(); ++c)
                    s += sd->buf.getSample (c, i);
                s /= (float) sd->buf.getNumChannels();
                mn = juce::jmin (mn, s);
                mx = juce::jmax (mx, s);
            }
            sd->peaks[(size_t) kbin * 2] = mn;
            sd->peaks[(size_t) kbin * 2 + 1] = mx;
        }
    }

    // save the cropped audio so the project can reload it
    auto dir = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("x4_ouroboros");
    dir.createDirectory();
    const juce::String base = sc.name.isNotEmpty() ? sc.name : juce::String ("sample");
    auto file = dir.getChildFile (base.removeCharacters ("\\/:*?\"<>|") + "_trim_" + juce::Time::getCurrentTime().formatted ("%H%M%S") + ".wav");
    bool wrote = false;
    {
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::FileOutputStream> os (file.createOutputStream());
        if (os != nullptr)
        {
            std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (os.get(), src->rate, (unsigned) sd->buf.getNumChannels(), 24, {}, 0));
            if (w != nullptr)
            {
                os.release();
                wrote = w->writeFromAudioSampleBuffer (sd->buf, 0, len);
            }
        }
    }

    std::shared_ptr<SampleData> oldData;
    {
        const juce::ScopedLock sl (dataLock);
        oldData = std::move (sc.data);
        sc.data = sd;
        sc.gen++;
    }
    bytesUsed = uniqueBytes();
    sc.start = 0.0f;
    sc.end = 1.0f;
    if (wrote)
    {
        sc.path = file.getFullPathName();
        sc.name = file.getFileNameWithoutExtension();
    }
    const double barSec = 240.0 / (double) bpmNow();
    const double est = ((double) len / sd->rate) / barSec;
    int best = 1;
    double bestDist = 1.0e9;
    for (int bb : { 1, 2, 4, 8, 16 })
    {
        const double d = std::abs (std::log2 (est / (double) bb));
        if (d < bestDist) { bestDist = d; best = bb; }
    }
    sc.bars = best;
    statusMessage = "Trimmed to " + juce::String ((double) len / sd->rate, 2) + " s" + (wrote ? " (saved " + file.getFileName() + ")" : " (could not save a WAV: this trim will not reload with the project)");
}

void X4Processor::copyScene (int t, int k)
{
    const auto& src = tracks[t].scenes[k];
    clip.copyParamsFrom (src);
    clip.data = src.data;
    clip.name = src.name;
    clip.path = src.path;
    clipValid = true;
    statusMessage = "Copied track " + juce::String (t + 1) + ", scene " + juce::String (k + 1)
                    + (src.data ? " (sample is shared, not duplicated in memory)" : " (empty scene)");
}

void X4Processor::pasteScene (int t, int k)
{
    if (! clipValid)
    {
        statusMessage = "Nothing copied yet. Use Copy on a scene first.";
        return;
    }
    auto& dst = tracks[t].scenes[k];
    if (clip.data != nullptr)
    {
        const juce::int64 cap = tracks[t].longTrack.load() ? longSlotCap : normalSlotCap;
        if (clip.data->bytes() > cap)
        {
            statusMessage = "That sample is too big for a normal track. Make this track LONG first.";
            return;
        }
        if (uniqueBytes (t, k, clip.data.get()) > totalBudgetBytes)
        {
            statusMessage = "Sample memory budget is full. Clear a scene first.";
            return;
        }
    }

    std::shared_ptr<SampleData> oldData;
    {
        const juce::ScopedLock sl (dataLock);
        oldData = std::move (dst.data);
        dst.data = clip.data;
        dst.gen++;
    }
    dst.copyParamsFrom (clip);
    dst.name = clip.name;
    dst.path = clip.path;
    bytesUsed = uniqueBytes();
    statusMessage = "Pasted into track " + juce::String (t + 1) + ", scene " + juce::String (k + 1);
}

// ------------------------------------------------------------------ audio

void X4Processor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    if (! loggedFirstBlock.exchange (true))
        x4Log ("first processBlock, size=" + juce::String (buffer.getNumSamples()));
    const auto t0 = juce::Time::getHighResolutionTicks();
    buffer.clear();

    devMidi.clear();
    midiCollector.removeNextBlockOfMessages (devMidi, buffer.getNumSamples());
    for (const auto meta : midi)
        handleMidi (meta.getMessage(), absSamples + meta.samplePosition);
    for (const auto meta : devMidi)
        handleMidi (meta.getMessage(), absSamples + meta.samplePosition);
    absSamples += buffer.getNumSamples();

    const juce::ScopedTryLock tl (dataLock);
    if (! tl.isLocked())
        return;

    const int total = buffer.getNumSamples();
    float* L = buffer.getWritePointer (0);
    float* R = buffer.getNumChannels() > 1 ? buffer.getWritePointer (1) : L;

    // ---- host sync: follow the host's tempo, play state and bar position (plugin builds only) ----
    bool syncedNow = false;
    effBpm = bpmParam->load();
    if (canHostSync() && hostSyncOn.load())
        if (auto* ph = getPlayHead())
            if (auto pos = ph->getPosition())
                if (auto hb = pos->getBpm())
                {
                    syncedNow = true;
                    const double bpmH = juce::jlimit (20.0, 400.0, *hb);
                    effBpm = (float) bpmH;
                    hostBpmShown = (float) bpmH;
                    const bool playing = pos->getIsPlaying();
                    const double barLenH = 240.0 / bpmH * hostRate;
                    double hostBars = 0.0;
                    bool havePpq = false;
                    if (auto ppq = pos->getPpqPosition())
                    {
                        hostBars = *ppq / 4.0;                       // one "bar" here is always 4 beats
                        havePpq = true;
                    }
                    if (playing && ! running.load())
                    {
                        running = true;
                        if (havePpq)
                        {
                            const double ph0 = hostBars - std::floor (hostBars);
                            clockPos = ph0 * barLenH;
                            barCount = 0;
                            needBar = ph0 * barLenH < 8.0;           // joined mid-bar: wait for the next bar line
                            wasRunning = true;                       // suppress the default restart below
                        }
                    }
                    else if (! playing && running.load())
                        running = false;
                    else if (playing && havePpq && running.load() && ! needBar)
                    {
                        // keep locked: only correct real jumps (host loop, locate), not rounding drift
                        const double ph0 = hostBars - std::floor (hostBars);
                        double diff = ph0 * barLenH - clockPos;
                        if (diff > 0.5 * barLenH) diff -= barLenH;
                        if (diff < -0.5 * barLenH) diff += barLenH;
                        if (std::abs (diff) > 0.02 * hostRate)
                        {
                            clockPos = ph0 * barLenH;
                            if (clockPos < 8.0)
                                needBar = true;
                        }
                    }
                }
    hostSynced = syncedNow;
    {
        const double barLenB = 240.0 / (double) bpmNow() * hostRate;
        blockBeat0 = running.load() ? (double) (barCount - 1) * 4.0 + clockPos / barLenB * 4.0 : fxFreeBeat;
    }

    const bool run = running.load();
    if (run && ! wasRunning)
    {
        clockPos = 0.0;
        barCount = 0;
        needBar = true;
    }
    if (! run && wasRunning)
        for (auto& v : voices)
        {
            if (v.active)
                v.stopping = true;
            v.stepsOn = false;
            for (auto& s : v.shots)
                if (s.active && s.env.stage != 4 && s.env.stage != 0)
                {
                    s.env.stage = 4;
                    s.env.relDec = s.env.level / (float) (0.02 * hostRate);
                }
        }
    wasRunning = run;

    const double barLen = 240.0 / (double) bpmNow() * hostRate;
    masterGain.setTargetValue (juce::Decibels::decibelsToGain (masterParam->load()));

    nBarStarts = 0;
    int done = 0;
    while (done < total)
    {
        int n = juce::jmin (kChunk, total - done);
        if (run)
        {
            if (needBar)
            {
                needBar = false;
                if (nBarStarts < 16)
                    barStarts[nBarStarts++] = done;
                onBar (barLen);
            }
            const int toBar = juce::jmax (1, (int) std::ceil (barLen - clockPos));
            n = juce::jmin (n, toBar);
        }

        renderChunk (L + done, R + done, n, barLen);

        if (run)
        {
            clockPos += n;
            if (clockPos >= barLen - 1.0e-9)
            {
                clockPos = juce::jmax (0.0, clockPos - barLen);
                needBar = true;
            }
        }
        done += n;
    }
    barPhase = run ? (float) juce::jlimit (0.0, 0.9999, clockPos / barLen) : 0.0f;

    for (int i = 0; i < total; ++i)
    {
        const float g = masterGain.getNextValue();
        L[i] *= g;
        if (R != L)
            R[i] *= g;
    }
    {
        float pv[fx::kMasterParams];
        for (int k = 0; k < fx::kMasterParams; ++k)
            pv[k] = mst[k].load();
        if ((int) masterTmp.size() < total)
            masterTmp.assign ((size_t) total, 0.0f);
        float* R2 = R;
        if (R == L)
        {
            std::copy (L, L + total, masterTmp.begin());
            R2 = masterTmp.data();
        }
        renderInserts (L, R2, total);
        float gc = 0.0f, gl = 0.0f;
        masterChain.process (L, R2, total, pv, gc, gl);
        mstGrComp = mstGrComp.load() * 0.8f + gc * 0.2f;
        mstGrLim = mstGrLim.load() * 0.8f + gl * 0.2f;
    }
    for (int i = 0; i < total; ++i)
    {
        L[i] = juce::jlimit (-1.0f, 1.0f, L[i]);
        if (R != L)
            R[i] = juce::jlimit (-1.0f, 1.0f, R[i]);
    }

    // resample recorder: the take starts at the first bar line, delayed by the master chain's latency so the loop is bar-aligned
    {
        int st = recState.load();
        if (st == 1 && nBarStarts > 0)
        {
            recSkip = barStarts[0] + masterChain.latency();
            recLen = 0;
            st = 2;
            recState = 2;
        }
        if (st == 2)
        {
            const int skip = juce::jmin (recSkip, total);
            recSkip -= skip;
            const int pos = recLen.load();
            const int cnt = juce::jmax (0, juce::jmin (total - skip, recTarget - pos));
            if (cnt > 0)
            {
                std::copy (L + skip, L + skip + cnt, recBuf[0].begin() + pos);
                std::copy (R + skip, R + skip + cnt, recBuf[1].begin() + pos);
            }
            recLen = pos + cnt;
            if (pos + cnt >= recTarget)
                recState = 3;
        }
    }

    const double used = juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0);
    const float load = (float) (used / ((double) total / hostRate));
    cpuLoad = cpuLoad.load() * 0.9f + load * 0.1f;
}

namespace
{
    inline void gateOff (Env& e, float relSamples)
    {
        if (e.stage == 0 || e.stage == 4)
            return;
        e.stage = 4;
        e.relDec = e.level / juce::jmax (1.0f, relSamples);
    }

    inline float envNext (Env& e, const EnvP& p)
    {
        switch (e.stage)
        {
            case 1: e.level += p.atkInc; if (e.level >= 1.0f) { e.level = 1.0f; e.stage = 2; } break;
            case 2: e.level -= p.decDec; if (e.level <= p.sus) { e.level = p.sus; e.stage = 3; } break;
            case 3: e.level = p.sus; break;
            case 4: e.level -= e.relDec; if (e.level <= 0.0f) { e.level = 0.0f; e.stage = 0; } break;
            default: e.level = 0.0f; break;
        }
        return e.level;
    }
}

EnvP X4Processor::makeEnvP (const Scene& sc, double sr)
{
    EnvP p;
    p.sus = juce::jlimit (0.0f, 1.0f, sc.sus.load());
    p.atkInc = 1.0f / (float) (juce::jmax (0.002f, sc.atk.load()) * sr);
    p.decDec = (1.0f - p.sus) / (float) (juce::jmax (0.005f, sc.dec.load()) * sr);
    return p;
}

void X4Processor::onBar (double barLen)
{
    ++barCount;
    for (int t = 0; t < kTracks; ++t)
    {
        auto& tr = tracks[t];
        auto& v = voices[t];

        bool changed = false;
        const int p = tr.pend.exchange (-1);
        if (p >= 0 && p != tr.cur.load())
        {
            tr.cur = p;
            changed = true;
        }

        auto& sc = tr.scenes[tr.cur.load()];
        const SampleData* d = sc.data.get();
        if (! tr.armed.load() || d == nullptr)
        {
            if (v.active)
                v.stopping = true;
            v.stepsOn = false;
            continue;
        }

        if (sc.mode.load() == 1)                    // steps scene: the loop voice (if any) ends at the bar line
        {
            if (v.active)
                v.stopping = true;
            if (! v.stepsOn)
            {
                v.stepsOn = true;
                v.stepBar0 = barCount;
            }
            continue;
        }
        v.stepsOn = false;

        const bool sameScene = v.active && ! v.stopping && ! changed && v.scene == &sc && v.gen == sc.gen.load();
        if (! sameScene || v.useStretch != wantsStretch (v, tr, sc, *d, barLen)
            || (v.useStretch && v.reversed != sc.rev.load()))
            startVoice (v, tr, sc, barLen);        // also re-evaluates stretch vs varispeed vs free play
        else if (effLoop (tr, sc) && sc.stretch.load() != StretchOff && ! v.useStretch
                 && (barCount - v.startBar) % juce::jmax (1, sc.bars.load()) == 0)
        {
            const auto reg = regionOf (sc, d->buf.getNumSamples());      // re-lock the loop to the grid
            v.pos = sc.rev.load() ? (double) reg.hi - 1.0e-6 : (double) reg.lo;
        }
    }
}

bool X4Processor::effLoop (const Track& tr, const Scene& sc)
{
    const int f = tr.forceMode.load();
    return f == 1 ? false : f == 2 ? true : sc.loop.load();
}

void X4Processor::startVoice (Voice& v, const Track& tr, const Scene& sc, double barLen)
{
    const SampleData& d = *sc.data;
    const int len = d.buf.getNumSamples();
    const auto reg = regionOf (sc, len);
    v.active = true;
    v.stopping = false;
    v.env = Env { 1, 0.0f, 0.0f };
    const bool rev = sc.rev.load();
    v.reversed = rev;
    v.pos = rev ? (double) reg.hi - 1.0e-6 : (double) reg.lo;
    v.startBar = barCount;
    v.scene = &sc;
    v.gen = sc.gen.load();
    v.useStretch = false;
    v.fenvLevel = 1.0f;

    if (wantsStretch (v, tr, sc, d, barLen))
    {
        const int rl = reg.hi - reg.lo;
        const double r = (double) rl / ((double) juce::jmax (1, sc.bars.load()) * barLen);
        const float transpose = (float) (d.rate / hostRate * std::pow (2.0, (sc.pitch.load() + v.lfoSemi) / 12.0));
        v.stretch.setTransposeFactor (transpose);
        v.lastTranspose = transpose;
        const int L = v.stretch.outputSeekLength ((float) r);
        const float* c0 = d.buf.getReadPointer (0) + reg.lo;
        const float* c1 = d.buf.getNumChannels() > 1 ? d.buf.getReadPointer (1) + reg.lo : c0;
        if (rev)                                    // the stream is the region played backwards
        {
            for (int j = 0; j < L; ++j)
            {
                v.rs0[(size_t) j] = c0[rl - 1 - j];
                v.rs1[(size_t) j] = c1[rl - 1 - j];
            }
            const float* rsrc[2] = { v.rs0.data(), v.rs1.data() };
            v.stretch.outputSeek (rsrc, L);
        }
        else
        {
            const float* src[2] = { c0, c1 };
            v.stretch.outputSeek (src, L);
        }
        v.inPosI = L;
        v.inPosD = (double) L;
        v.useStretch = true;
    }
}

bool X4Processor::wantsStretch (Voice& v, const Track& tr, const Scene& sc, const SampleData& d, double barLen)
{
    if (! effLoop (tr, sc) || sc.stretch.load() != TimeStretch)
        return false;
    const auto reg = regionOf (sc, d.buf.getNumSamples());
    const int rl = reg.hi - reg.lo;
    const double r = (double) rl / ((double) juce::jmax (1, sc.bars.load()) * barLen);
    return r >= 0.25 && r <= 4.0 && v.stretch.outputSeekLength ((float) r) < rl;
}

void X4Processor::spawnShot (Voice& v, const Scene& sc, const SampleData& d, int slice, int delay)
{
    Shot* s = nullptr;
    for (auto& c : v.shots)
        if (! c.active) { s = &c; break; }
    if (s == nullptr)                                   // all busy: steal the quietest
    {
        s = &v.shots[0];
        for (auto& c : v.shots)
            if (c.env.level < s->env.level)
                s = &c;
    }

    const int len = d.buf.getNumSamples();
    const auto reg = regionOf (sc, len);
    const int ns = juce::jlimit (1, 16, sc.slices.load());
    const double sg = (double) (reg.hi - reg.lo) / ns;
    const bool rev = sc.rev.load();
    const int src = rev ? ns - 1 - slice : slice;       // reversed: last slice first, each played backwards
    const double rate = d.rate / hostRate * std::pow (2.0, (sc.pitch.load() + v.lfoSemi) / 12.0);

    s->d = &d;
    s->sc = &sc;
    s->gen = sc.gen.load();
    s->from = (double) reg.lo + src * sg;
    s->span = sg;
    s->rev = rev;
    s->pos = rev ? s->from + sg - 1.0e-6 : s->from;
    s->rate = rev ? -rate : rate;
    s->relSamples = (float) (juce::jmax (0.008f, sc.rel.load()) * hostRate);
    s->relElapsed = juce::jmax (0.5 * sg, sg - (double) s->relSamples * rate);
    s->delay = delay;
    s->ep = makeEnvP (sc, hostRate);
    s->env = Env { 1, 0.0f, 0.0f };
    s->active = true;
    v.fenvLevel = 1.0f;
}

void X4Processor::renderShot (Shot& s, float* b0, float* b1, int n)
{
    if (s.sc->gen.load() != s.gen || s.sc->data.get() != s.d)
    {
        s.active = false;                               // its sample was replaced or cleared
        return;
    }
    const int len = s.d->buf.getNumSamples();
    const float* c0 = s.d->buf.getReadPointer (0);
    const float* c1 = s.d->buf.getNumChannels() > 1 ? s.d->buf.getReadPointer (1) : c0;

    for (int i = 0; i < n; ++i)
    {
        if (s.delay > 0)
        {
            --s.delay;
            continue;
        }
        const double el = s.rev ? (s.from + s.span - s.pos) : (s.pos - s.from);
        if (el >= s.span)
        {
            s.active = false;
            return;
        }
        if (s.env.stage != 4 && el >= s.relElapsed)
            gateOff (s.env, s.relSamples);
        const float e = envNext (s.env, s.ep);
        const int i0 = (int) s.pos;
        const float f = (float) (s.pos - (double) i0);
        b0[i] += hermOnce (c0, len, i0, f) * e;
        b1[i] += hermOnce (c1, len, i0, f) * e;
        s.pos += s.rate;
        if (s.env.stage == 0)
        {
            s.active = false;
            return;
        }
    }
}

void X4Processor::lfoPrepare (Voice& v, const Scene& sc, int n, double barLen)
{
    static const float dr[3] = { 1.0f, 1.0f, 1.0f }, rr[3] = { 1.0f, 1.0f, 1.0f };   // ranges retired: depth and rate cover the full span
    static const double beats[8] = { 0.0, 16.0, 8.0, 4.0, 2.0, 1.0, 0.5, 0.25 };
    v.lfoAmt = sc.ldepth.load() * dr[juce::jlimit (0, 2, sc.ldr.load())];
    v.lfoSemi = 0.0f;
    v.lfoEnd = 0.0f;
    if (v.lfoAmt < 1.0e-4f)
    {
        v.lfoOn = false;
        return;
    }
    v.lfoOn = true;
    const int sy = juce::jlimit (0, 7, sc.lsync.load());
    if (sy > 0)
    {
        v.lfoInc = (double) bpmNow() / 60.0 / beats[sy] / hostRate;
        v.lfoPh = ((double) (barCount - 1) * 4.0 + clockPos / barLen * 4.0) / beats[sy];
    }
    else
    {
        v.lfoInc = (double) sc.lrate.load() * rr[juce::jlimit (0, 2, sc.lrange.load())] / hostRate;
        v.lfoPh += v.lfoAdv;
    }
    v.lfoAdv = (double) n * v.lfoInc;

    const int shape = sc.lshape.load();
    const int cyc = (int) std::floor (v.lfoPh);
    if (cyc != v.lfoCycle)
    {
        v.lfoCycle = cyc;
        v.rndA = v.rndB;
        v.lfoRng ^= v.lfoRng << 13; v.lfoRng ^= v.lfoRng >> 17; v.lfoRng ^= v.lfoRng << 5;
        v.rndB = (float) (v.lfoRng & 0xFFFFFFu) / 8388608.0f - 1.0f;
    }
    const int tgt = sc.ltgt.load();
    if (tgt == 2)
        v.lfoSemi = lfoShapeAt (v.lfoPh + 0.5 * v.lfoAdv, shape, v.rndA, v.rndB) * v.lfoAmt * v.lfoAmt * 12.0f;
    else if (tgt >= 3)
        v.lfoEnd = lfoShapeAt (v.lfoPh + v.lfoAdv, shape, v.rndA, v.rndB);
}

void X4Processor::applyFilter (Voice& v, const Scene& sc, float* b0, float* b1, int n)
{
    const int type = sc.ftype.load();
    const float cutT = sc.cut.load(), res = juce::jlimit (0.5f, 18.0f, sc.res.load()), fe = sc.fenv.load();
    v.cutSm += (cutT - v.cutSm) * 0.25f;
    v.fenvLevel *= std::exp (-(float) n / (juce::jmax (0.02f, sc.fdec.load()) * (float) hostRate));

    const bool lfoF = v.lfoOn && sc.ltgt.load() == 0;
    const int lshape = sc.lshape.load();
    const bool bypass = ! lfoF && fe < 0.001f && ((type == 0 && v.cutSm > 0.985f) || (type == 1 && v.cutSm < 0.015f));
    if (bypass)
    {
        v.flt.reset();
        return;
    }
    for (int off = 0; off < n; off += 32)
    {
        const int m = juce::jmin (32, n - off);
        float oct = fe * 5.0f * v.fenvLevel;
        if (lfoF)
            oct += lfoShapeAt (v.lfoPh + (double) off * v.lfoInc, lshape, v.rndA, v.rndB) * v.lfoAmt * 3.0f;
        const float fc = 20.0f * std::pow (1000.0f, v.cutSm) * std::pow (2.0f, oct);
        v.flt.setup (fc, res, hostRate);
        for (int i = off; i < off + m; ++i)
        {
            b0[i] = v.flt.process (0, b0[i], type);
            b1[i] = v.flt.process (1, b1[i], type);
        }
    }
}

void X4Processor::renderChunk (float* L, float* R, int n, double barLen)
{
    const bool run = running.load();
    float* tb0 = trackBuf.getWritePointer (0);
    float* tb1 = trackBuf.getWritePointer (1);
    float* vb0 = voiceBuf.getWritePointer (0);
    float* vb1 = voiceBuf.getWritePointer (1);
    float keyPk[kTracks] = {};
    bool live[kTracks] = {};
    busBuf.clear();

    for (int t = 0; t < kTracks; ++t)
    {
        auto& tr = tracks[t];
        auto& v = voices[t];
        float* o0 = trkOut.getWritePointer (2 * t);
        float* o1 = trkOut.getWritePointer (2 * t + 1);

        // pad request: start this scene right now instead of waiting for the bar line
        const int sn = tr.startNow.exchange (-1);
        if (sn >= 0 && sn < kScenes)
        {
            auto& ns = tr.scenes[sn];
            tr.cur = sn;
            tr.pend = -1;
            if (ns.data != nullptr && ns.mode.load() == 0)
            {
                tr.armed = true;
                startVoice (v, tr, ns, barLen);
            }
        }

        const Scene& sc = tr.scenes[tr.cur.load()];
        const SampleData* d = sc.data.get();
        lfoPrepare (v, sc, n, barLen);
        {
            const double pm = v.lfoPh + 0.5 * v.lfoAdv;
            tr.lfoActive = v.lfoOn;
            tr.lfoVal = v.lfoOn ? lfoShapeAt (pm, sc.lshape.load(), v.rndA, v.rndB) : 0.0f;
            tr.lfoPhase = (float) (pm - std::floor (pm));
            tr.lfoRA = v.rndA;
            tr.lfoRB = v.rndB;
        }

        juce::FloatVectorOperations::clear (tb0, n);
        juce::FloatVectorOperations::clear (tb1, n);

        // ---- loop / one-shot voice (keeps playing its own scene until the next bar line) ----
        bool finished = false, oneShot = false;
        if (v.active)
        {
            const Scene* vs = v.scene;
            const SampleData* vd = vs != nullptr ? vs->data.get() : nullptr;
            if (vd == nullptr || vs->gen.load() != v.gen)
                v.active = false;
            else
            {
                if (! tr.armed.load())
                    v.stopping = true;
                const bool loop = effLoop (tr, *vs);
                oneShot = ! loop;
                if (v.useStretch)
                    renderStretch (v, *vd, *vs, vb0, vb1, n, barLen);
                else
                    renderResample (v, *vd, *vs, loop, vb0, vb1, n, barLen, finished);

                const EnvP ep = makeEnvP (*vs, hostRate);
                const float relS = (float) (juce::jmax (0.008f, vs->rel.load()) * hostRate);
                for (int i = 0; i < n; ++i)
                {
                    if (v.stopping)
                        gateOff (v.env, relS);
                    const float e = envNext (v.env, ep);
                    tb0[i] += vb0[i] * e;
                    tb1[i] += vb1[i] * e;
                    if (v.stopping && v.env.stage == 0)
                    {
                        v.active = false;
                        break;
                    }
                }
            }
        }

        {
            float lvl = v.active ? v.env.level : 0.0f;
            for (auto& s : v.shots)
                if (s.active)
                    lvl = juce::jmax (lvl, s.env.level);
            tr.envLevel = lvl;
            if (v.active && v.scene != nullptr && v.scene->data)
            {
                const Scene& vs = *v.scene;
                const bool lp = effLoop (tr, vs);
                const int stt = vs.stretch.load();
                const auto reg = regionOf (vs, v.scene->data->buf.getNumSamples());
                tr.fitRatio = (float) ((double) (reg.hi - reg.lo) / ((double) juce::jmax (1, vs.bars.load()) * barLen));
                tr.engaged = ! lp || stt == StretchOff ? 0 : v.useStretch ? 2 : stt == TimeStretch ? 3 : 1;
            }
        }

        // ---- steps scheduler ----
        const bool stepsRun = run && tr.armed.load() && sc.mode.load() == 1 && d != nullptr && v.stepsOn;
        if (stepsRun)
        {
            const double ratio = kRatios[juce::jlimit (0, 4, sc.ratioIdx.load())];
            const double perBar = 16.0 * ratio, stepLen = barLen / perBar;
            const double barsElapsed = sc.sync.load() ? (double) (barCount - 1) : (double) (barCount - v.stepBar0);
            const double phase0 = barsElapsed * perBar + clockPos / stepLen;
            const double phase1 = phase0 + (double) n / stepLen;
            const unsigned mask = sc.stepMask.load();
            const int ns = juce::jlimit (1, 16, sc.slices.load());
            for (auto m = (juce::int64) std::ceil (phase0 - 1.0e-9); (double) m < phase1 - 1.0e-9; ++m)
            {
                const int step = (int) (m % 16);
                if (mask & (1u << step))
                {
                    const int off = juce::jlimit (0, n - 1, (int) std::lround (((double) m - phase0) * stepLen));
                    spawnShot (v, sc, *d, (int) (m % ns), off);
                }
            }
            tr.stepIndex = (int) ((juce::int64) std::floor (phase1 - 1.0e-9) % 16);
        }
        else
            tr.stepIndex = -1;

        bool shotsActive = false;
        for (auto& s : v.shots)
            if (s.active)
            {
                renderShot (s, tb0, tb1, n);
                shotsActive = shotsActive || s.active;
            }

        // fades and volume run even when idle so levels never jump
        const float fdTarget = tr.fadeTarget.load();
        const float fdStep = 1.0f / (float) (juce::jmax (0.05f, fadeParam->load()) * hostRate);

        if (v.active || shotsActive)
        {
            applyFilter (v, sc, tb0, tb1, n);
            const float vol = tr.mute.load() ? 0.0f : tr.volume.load();
            const float v0 = v.lastVol;
            float pk = 0.0f;
            const bool lfoV = v.lfoOn && sc.ltgt.load() == 1;
            const float lfoAmtV = juce::jmin (1.0f, v.lfoAmt);
            const int lfoSh = sc.lshape.load();
            for (int i = 0; i < n; ++i)
            {
                if (v.fd < fdTarget)      v.fd = juce::jmin (fdTarget, v.fd + fdStep);
                else if (v.fd > fdTarget) v.fd = juce::jmax (fdTarget, v.fd - fdStep);
                float g = (v0 + (vol - v0) * (float) (i + 1) / (float) n) * v.fd;
                if (lfoV)
                    g *= 1.0f - lfoAmtV * 0.5f * (1.0f - lfoShapeAt (v.lfoPh + (double) i * v.lfoInc, lfoSh, v.rndA, v.rndB));
                o0[i] = tb0[i] * g;
                o1[i] = tb1[i] * g;
                pk = juce::jmax (pk, std::abs (o0[i]), std::abs (o1[i]));
            }
            v.lastVol = vol;
            keyPk[t] = pk;
            live[t] = true;
        }
        else
        {
            v.flt.reset();
            v.lastVol = tr.mute.load() ? 0.0f : tr.volume.load();
            const float ramp = fdStep * (float) n;
            if (v.fd < fdTarget)      v.fd = juce::jmin (fdTarget, v.fd + ramp);
            else if (v.fd > fdTarget) v.fd = juce::jmax (fdTarget, v.fd - ramp);
        }

        if (finished && oneShot)
        {
            v.active = false;
            tr.armed = false;            // one-shots disarm when they finish
        }

        tr.playing = v.active || stepsRun;
        if (v.active && v.scene != nullptr && v.scene->data)
        {
            const int len = v.scene->data->buf.getNumSamples();
            const auto reg = regionOf (*v.scene, len);
            const int rl = juce::jmax (1, reg.hi - reg.lo);
            const double p = v.useStretch ? (double) reg.lo + (double) (v.reversed ? rl - 1 - (int) (v.inPosI % rl)
                                                                                    : (int) (v.inPosI % rl))
                                          : v.pos;
            tr.progress = (float) juce::jlimit (0.0, 1.0, p / (double) len);
        }
        else if (stepsRun && barLen > 0.0)
            tr.progress = (float) juce::jlimit (0.0, 1.0, clockPos / barLen);
    }

    // ---- sidechain (duck / gate from another track) and mix ----
    for (int t = 0; t < kTracks; ++t)
    {
        auto& tr = tracks[t];
        auto& v = voices[t];
        const Scene& sc = tr.scenes[tr.cur.load()];
        const int key = sc.scKey.load();
        float target = 1.0f, coef = 1.0f - std::exp (-1.0f / (float) (0.02 * hostRate));

        if (key >= 0 && key < kTracks && key != t)
        {
            const float db = 20.0f * std::log10 (juce::jmax (keyPk[key], 1.0e-6f));
            const float th = sc.scTh.load() * 60.0f - 60.0f;
            const bool over = db > (v.scOpen ? th - 3.0f : th);
            v.scSince = over ? 0 : juce::jmin (v.scSince + n, 1000000);
            const bool open = over || (double) v.scSince < (double) sc.scHd.load() * 0.3 * hostRate;
            v.scOpen = open;
            const float am = sc.scAm.load();
            target = sc.scMode.load() == 0 ? (open ? 1.0f - am : 1.0f) : (open ? 1.0f : 1.0f - am);
            const float ms = open ? 1.0f + sc.scAt.load() * 99.0f : 20.0f + sc.scRl.load() * 780.0f;
            coef = 1.0f - std::exp (-1.0f / (ms / 3000.0f * (float) hostRate));
        }
        else
        {
            v.scOpen = false;
            v.scSince = 1000000;
        }

        float sendNow[kBuses];
        for (int b = 0; b < kBuses; ++b)
            sendNow[b] = sc.send[b].load();
        if (v.lfoOn && sc.ltgt.load() >= 3 && sc.ltgt.load() <= 6)
        {
            const int b = juce::jlimit (0, kBuses - 1, sc.ltgt.load() - 3);
            sendNow[b] = juce::jlimit (0.0f, 1.0f, sendNow[b] + v.lfoEnd * v.lfoAmt * 0.5f);
        }

        float panNow = sc.pan.load();
        if (v.lfoOn && sc.ltgt.load() == 7)
            panNow += v.lfoEnd * juce::jmin (1.0f, v.lfoAmt);
        panNow = juce::jlimit (-1.0f, 1.0f, panNow);
        const float pgL = panNow > 0.0f ? std::cos (panNow * juce::MathConstants<float>::halfPi) : 1.0f;
        const float pgR = panNow < 0.0f ? std::cos (-panNow * juce::MathConstants<float>::halfPi) : 1.0f;

        if (! live[t])
        {
            v.panGL = pgL;
            v.panGR = pgR;
            v.scGain += (target - v.scGain) * juce::jmin (1.0f, coef * (float) n);
            for (int b = 0; b < kBuses; ++b)
                v.sendLast[b] = sendNow[b];
        }
        else
        {
            const float* o0 = trkOut.getReadPointer (2 * t);
            const float* o1 = trkOut.getReadPointer (2 * t + 1);
            for (int i = 0; i < n; ++i)
            {
                v.scGain += (target - v.scGain) * coef;
                const float fp = (float) (i + 1) / (float) n;
                const float a = o0[i] * v.scGain * (v.panGL + (pgL - v.panGL) * fp), b = o1[i] * v.scGain * (v.panGR + (pgR - v.panGR) * fp);
                L[i] += a;
                R[i] += b;
                const float fr = (float) (i + 1) / (float) n;
                for (int bus = 0; bus < kBuses; ++bus)
                {
                    const float s = v.sendLast[bus] + (sendNow[bus] - v.sendLast[bus]) * fr;
                    if (s > 0.0f)
                    {
                        busBuf.getWritePointer (2 * bus)[i] += a * s;
                        busBuf.getWritePointer (2 * bus + 1)[i] += b * s;
                    }
                }
            }
            for (int b = 0; b < kBuses; ++b)
                v.sendLast[b] = sendNow[b];
            v.panGL = pgL;
            v.panGR = pgR;
        }
        tr.scReduction = v.scGain;
    }

    renderBuses (L, R, n, keyPk);
}

void X4Processor::runFx (fx::Instance& in, int type, const float* a0, const float* a1, float* w0, float* w1, int n, int mode,
                         const float* pv, double beat0, double bpm)
{
    if (type == fx::Delay)
        in.delay.process (a0, a1, w0, w1, n, mode, pv, bpm);
    else if (type == fx::Reverb)
        in.reverb.process (a0, a1, w0, w1, n, mode, pv);
    else if (type == fx::Chorus)
        in.chorus.process (a0, a1, w0, w1, n, mode, pv);
    else if (type == fx::Distort)
        in.dist.process (a0, a1, w0, w1, n, mode, pv);
    else if (type == fx::Lofi)
        in.lofi.process (a0, a1, w0, w1, n, mode, pv);
    else if (type == fx::Tremolo)
        in.trem.process (a0, a1, w0, w1, n, mode, pv, beat0, bpm);
    else if (type == fx::Slicer)
        in.slicer.process (a0, a1, w0, w1, n, mode, pv, beat0, bpm);
    else if (type == fx::Granular)
        in.gran.process (a0, a1, w0, w1, n, mode, pv, beat0, bpm);
}

// Master inserts: two effects in series on the whole mix, before the master EQ / compressor / limiter.
// A slot is heard while it is switched ON or its HIT button is held; the wet amount ramps over each chunk so there are no clicks.
void X4Processor::renderInserts (float* L, float* R, int total)
{
    FxBus& bus = buses[kBuses];
    BusState& st = busState[kBuses];
    const double bpm = (double) bpmNow();
    double beat = blockBeat0;
    float* w0 = fxTmp.getWritePointer (0);
    float* w1 = fxTmp.getWritePointer (1);
    for (int done = 0; done < total;)
    {
        const int n = juce::jmin (kChunk, total - done);
        float* a0 = L + done;
        float* a1 = R + done;
        for (int s = 0; s < 2; ++s)
        {
            FxSlot& sl = bus.slot[s];
            const int type = sl.type.load();
            if (type != st.lastType[s])
            {
                st.inst[s].reset();
                st.lastType[s] = type;
                st.idle[s] = true;
                insMix[s] = 0.0f;
            }
            if (type == fx::None)
                continue;
            const bool active = bus.on[s].load() || bus.hit[s].load();
            const float target = active ? juce::jlimit (0.0f, 1.0f, sl.mix.load()) : 0.0f;
            if (! active && insMix[s] < 1.0e-4f)
            {
                insMix[s] = 0.0f;
                st.idle[s] = true;                              // asleep until it is switched on again
                continue;
            }
            if (st.idle[s])
            {
                st.inst[s].reset();                             // a fresh start each time, like a momentary hit
                st.idle[s] = false;
            }
            float pv[fx::kMaxParams];
            for (int k = 0; k < fx::kMaxParams; ++k)
                pv[k] = sl.p[k].load();
            runFx (st.inst[s], type, a0, a1, w0, w1, n, sl.mode.load(), pv, beat, bpm);
            const float m0 = insMix[s], step = (target - m0) / (float) n;
            for (int i = 0; i < n; ++i)
            {
                const float m = m0 + step * (float) (i + 1);
                a0[i] = a0[i] * (1.0f - m) + w0[i] * m;
                a1[i] = a1[i] * (1.0f - m) + w1[i] * m;
            }
            insMix[s] = target;
        }
        done += n;
        beat += (double) n * bpm / 60.0 / hostRate;
    }
}

void X4Processor::renderBuses (float* L, float* R, int n, const float* keyPk)
{
    const double bpm = (double) bpmNow();
    // musical position (beats) at the start of this chunk, for synced effects; free-runs when the transport is stopped
    double beat0;
    if (running.load())
        beat0 = (double) (barCount - 1) * 4.0 + clockPos / (240.0 / bpm * hostRate) * 4.0;
    else
    {
        beat0 = fxFreeBeat;
        fxFreeBeat += (double) n * bpm / 60.0 / hostRate;
    }
    float* w0 = fxTmp.getWritePointer (0);
    float* w1 = fxTmp.getWritePointer (1);

    for (int b = 0; b < kBuses; ++b)
    {
        FxBus& bus = buses[b];
        BusState& st = busState[b];
        float* a0 = busBuf.getWritePointer (2 * b);
        float* a1 = busBuf.getWritePointer (2 * b + 1);
        auto peakOf = [&]
        {
            float pk = 0.0f;
            for (int i = 0; i < n; ++i)
                pk = juce::jmax (pk, std::abs (a0[i]), std::abs (a1[i]));
            return pk;
        };
        float peak = peakOf();

        for (int s = 0; s < 2; ++s)
        {
            FxSlot& sl = bus.slot[s];
            const int type = sl.type.load();
            if (type != st.lastType[s])
            {
                st.inst[s].reset();
                st.lastType[s] = type;
                st.idle[s] = false;
                st.quiet[s] = 0;
            }
            if (type == fx::None)
                continue;
            if (st.idle[s] && peak < 1.0e-5f)
                continue;                                  // asleep: nothing coming in and the tail is gone
            st.idle[s] = false;

            float pv[fx::kMaxParams];
            for (int k = 0; k < fx::kMaxParams; ++k)
                pv[k] = sl.p[k].load();
            const int mode = sl.mode.load();
            runFx (st.inst[s], type, a0, a1, w0, w1, n, mode, pv, beat0, bpm);

            const float mix = juce::jlimit (0.0f, 1.0f, sl.mix.load());
            float wp = 0.0f;
            for (int i = 0; i < n; ++i)
            {
                wp = juce::jmax (wp, std::abs (w0[i]), std::abs (w1[i]));
                a0[i] = a0[i] * (1.0f - mix) + w0[i] * mix;
                a1[i] = a1[i] * (1.0f - mix) + w1[i] * mix;
            }
            if (peak < 1.0e-5f && wp < 1.0e-6f)
            {
                if (++st.quiet[s] > 20)                    // ~100 ms of silence in and out: put it to sleep
                {
                    st.idle[s] = true;
                    st.inst[s].reset();
                    st.quiet[s] = 0;
                }
            }
            else
                st.quiet[s] = 0;
            peak = peakOf();
        }

        // limiter: ceiling comes down from -1 dBFS to -19 dBFS as the amount goes up
        const float lim = bus.lim.load();
        if (lim > 0.001f)
        {
            const float ceilAmp = std::pow (10.0f, (-1.0f - lim * 18.0f) / 20.0f);
            const float aAtk = 1.0f - std::exp (-1.0f / (float) (0.0005 * hostRate));
            const float aRel = 1.0f - std::exp (-1.0f / (float) (0.08 * hostRate));
            for (int i = 0; i < n; ++i)
            {
                const float a = juce::jmax (std::abs (a0[i]), std::abs (a1[i]));
                const float target = a > ceilAmp ? ceilAmp / a : 1.0f;
                st.limGain += (target - st.limGain) * (target < st.limGain ? aAtk : aRel);
                a0[i] *= st.limGain;
                a1[i] *= st.limGain;
            }
        }
        else
            st.limGain = 1.0f;

        // sidechain on the bus return (same behaviour as on tracks)
        float target = 1.0f, coef = 1.0f - std::exp (-1.0f / (float) (0.02 * hostRate));
        const int key = bus.scKey.load();
        if (key >= 0 && key < kTracks)
        {
            const float db = 20.0f * std::log10 (juce::jmax (keyPk[key], 1.0e-6f));
            const float th = bus.scTh.load() * 60.0f - 60.0f;
            const bool over = db > (st.scOpen ? th - 3.0f : th);
            st.scSince = over ? 0 : juce::jmin (st.scSince + n, 1000000);
            const bool open = over || (double) st.scSince < (double) bus.scHd.load() * 0.3 * hostRate;
            st.scOpen = open;
            const float am = bus.scAm.load();
            target = bus.scMode.load() == 0 ? (open ? 1.0f - am : 1.0f) : (open ? 1.0f : 1.0f - am);
            const float ms = open ? 1.0f + bus.scAt.load() * 99.0f : 20.0f + bus.scRl.load() * 780.0f;
            coef = 1.0f - std::exp (-1.0f / (ms / 3000.0f * (float) hostRate));
        }
        else
        {
            st.scOpen = false;
            st.scSince = 1000000;
        }

        const float ret = bus.ret.load();
        const float r0 = st.retLast;
        for (int i = 0; i < n; ++i)
        {
            st.scGain += (target - st.scGain) * coef;
            const float g = (r0 + (ret - r0) * (float) (i + 1) / (float) n) * st.scGain;
            L[i] += a0[i] * g;
            R[i] += a1[i] * g;
        }
        st.retLast = ret;
        bus.scReduction = st.scGain;
    }
}

void X4Processor::setFxType (int b, int s, int type)
{
    type = juce::jlimit (0, fx::NumTypes - 1, type);
    auto& sl = buses[b].slot[s];
    const auto& d = fx::def (type);
    for (int k = 0; k < fx::kMaxParams; ++k)
        sl.p[k] = k < d.numParams ? d.p[k].def : 0.0f;
    sl.mode = 0;
    sl.mix = (b == kBuses && (type == fx::Delay || type == fx::Reverb || type == fx::Chorus || type == fx::Granular)) ? 0.5f : 1.0f;
    sl.type = type;
}

void X4Processor::renderResample (Voice& v, const SampleData& d, const Scene& sc, bool loop, float* o0, float* o1,
                                  int n, double barLen, bool& finished)
{
    const int len = d.buf.getNumSamples();
    const auto reg = regionOf (sc, len);
    const int lo = reg.lo, hi = reg.hi, rl = hi - lo;
    const float* c0 = d.buf.getReadPointer (0);
    const float* c1 = d.buf.getNumChannels() > 1 ? d.buf.getReadPointer (1) : c0;
    const bool rev = sc.rev.load();

    double rate = d.rate / hostRate;
    if (loop && sc.stretch.load() != StretchOff)      // varispeed, or time-stretch that is out of range
        rate = (double) rl / ((double) juce::jmax (1, sc.bars.load()) * barLen);
    rate *= std::pow (2.0, (sc.pitch.load() + v.lfoSemi) / 12.0);
    const double step = rev ? -rate : rate;

    if (loop && (v.pos < (double) lo || v.pos >= (double) hi))          // region was moved under the playhead
        v.pos = (double) lo + std::fmod (std::fmod (v.pos - (double) lo, (double) rl) + (double) rl, (double) rl);

    for (int i = 0; i < n; ++i)
    {
        if (! rev && v.pos >= (double) hi)
        {
            if (loop)
                v.pos = (double) lo + std::fmod (v.pos - (double) lo, (double) rl);
            else
            {
                finished = true;
                for (; i < n; ++i)
                    o0[i] = o1[i] = 0.0f;
                return;
            }
        }
        else if (rev && v.pos < (double) lo)
        {
            if (loop)
            {
                v.pos = (double) hi - std::fmod ((double) lo - v.pos, (double) rl);
                if (v.pos >= (double) hi)
                    v.pos = (double) hi - 1.0e-6;
            }
            else
            {
                finished = true;
                for (; i < n; ++i)
                    o0[i] = o1[i] = 0.0f;
                return;
            }
        }
        const int i0 = (int) v.pos;
        const float f = (float) (v.pos - (double) i0);
        if (loop)
        {
            o0[i] = hermLoop (c0, lo, hi, i0, f);
            o1[i] = hermLoop (c1, lo, hi, i0, f);
        }
        else
        {
            o0[i] = hermOnce (c0, len, i0, f);
            o1[i] = hermOnce (c1, len, i0, f);
        }
        v.pos += step;
    }
}

void X4Processor::renderStretch (Voice& v, const SampleData& d, const Scene& sc, float* o0, float* o1,
                                 int n, double barLen)
{
    const int len = d.buf.getNumSamples();
    const auto reg = regionOf (sc, len);
    const int rl = reg.hi - reg.lo;
    const float* c0 = d.buf.getReadPointer (0) + reg.lo;
    const float* c1 = d.buf.getNumChannels() > 1 ? d.buf.getReadPointer (1) + reg.lo : c0;

    const double r = juce::jlimit (0.25, 4.0, (double) rl / ((double) juce::jmax (1, sc.bars.load()) * barLen));
    const float transpose = (float) (d.rate / hostRate * std::pow (2.0, (sc.pitch.load() + v.lfoSemi) / 12.0));
    if (transpose != v.lastTranspose)
    {
        v.stretch.setTransposeFactor (transpose);
        v.lastTranspose = transpose;
    }

    v.inPosD += (double) n * r;
    auto target = (juce::int64) v.inPosD;
    int inN = (int) (target - v.inPosI);
    if (inN > kMaxIn)
    {
        inN = kMaxIn;
        target = v.inPosI + inN;
    }

    float* i0 = v.inBuf.getWritePointer (0);
    float* i1 = v.inBuf.getWritePointer (1);
    const bool rev = v.reversed;
    int idx = (int) (v.inPosI % rl);
    for (int j = 0; j < inN; ++j)
    {
        const int s = rev ? rl - 1 - idx : idx;
        i0[j] = c0[s];
        i1[j] = c1[s];
        if (++idx >= rl)
            idx = 0;
    }

    float* ins[2] = { i0, i1 };
    float* outs[2] = { o0, o1 };
    v.stretch.process (ins, inN, outs, n);

    v.inPosI = target;
    while (v.inPosI >= rl)
    {
        v.inPosI -= rl;
        v.inPosD -= (double) rl;
    }
}

// ------------------------------------------------------------------ MIDI

const char* X4Processor::controlName (int bank, int k)
{
    static const char* n[3][4] = {
        { "Volume (slider 1)", "Pitch (slider 2)", "Start (knob 1)", "End (knob 2)" },
        { "Bus A send (slider 1)", "Bus B send (slider 2)", "Filter cutoff (knob 1)", "Resonance (knob 2)" },
        { "Bus C send (slider 1)", "Bus D send (slider 2)", "LFO rate (knob 1)", "LFO depth (knob 2)" } };
    return n[bank][k];
}

bool X4Processor::isDuplicate (juce::uint32 key, juce::int64 t)
{
    // The standalone wrapper and our own MIDI inputs can both deliver the same message.
    const juce::int64 window = (juce::int64) (0.025 * hostRate);
    for (auto& e : recent)
        if (e.key == key && t - e.t >= 0 && t - e.t < window)
            return true;
    recent[recentPos] = { key, t };
    recentPos = (recentPos + 1) & 7;
    return false;
}

void X4Processor::handleMidi (const juce::MidiMessage& m, juce::int64 t)
{
    if (m.getRawDataSize() < 3)
        return;
    const auto* d = m.getRawData();
    const int st = d[0] & 0xF0, d1 = d[1] & 0x7F, d2 = d[2] & 0x7F;
    if (st != 0x80 && st != 0x90 && st != 0xB0)
        return;
    if (isDuplicate ((juce::uint32) ((st << 16) | (d1 << 8) | d2), t))
        return;

    lastMsg = (st << 16) | (d1 << 8) | d2;
    lastMsgSeq++;

    const bool press = (st == 0x90 || st == 0xB0) && d2 > 0;
    if (learnKind.load() != 0)
    {
        if (press)
        {
            int s1, n1, s2, n2;
            learnFifo.prepareToWrite (1, s1, n1, s2, n2);
            if (n1 > 0)
                learnBuf[s1] = (st << 8) | d1;
            learnFifo.finishedWrite (n1 + n2);
        }
        return;
    }

    auto trIndex = [this] (int key)
    {
        for (int i = 0; i < 3; ++i)
            if (midiMap.tr[i].load() == key)
                return i;
        return -1;
    };

    if (st == 0xB0)
    {
        const int k = trIndex (1000 + d1);
        if (k >= 0)
        {
            if (d2 > 0)
                transportAction (k);
            return;
        }
        ccIn (d1, d2);
    }
    else if (st == 0x90 && d2 > 0)
    {
        const int k = trIndex (d1);
        if (k >= 0)
        {
            transportAction (k);
            return;
        }
        padHit (d1);
    }
}

void X4Processor::transportAction (int k)
{
    if (k == 0)
        running = ! running.load();
    else
        tracks[activeTrack.load()].fadeTarget = k == 1 ? 1.0f : 0.0f;
}

void X4Processor::padHit (int note)
{
    for (int q = 0; q < 3; ++q)
    {
        const int n0 = midiMap.pads[q].n.load();
        if (n0 < 0)
            continue;
        const int sc = midiMap.pads[q].sc.load(), row = midiMap.pads[q].row.load();
        for (int r = 0; r < kTracks; ++r)
            for (int c = 0; c < kScenes; ++c)
                if (note == n0 + r * row + c * sc)
                {
                    viewBank = q;
                    padAct (q, r, c);
                    return;
                }
    }
}

void X4Processor::padAct (int q, int r, int c)
{
    activeTrack = r;
    auto& tr = tracks[r];
    if (q == 0)                                   // bank 1: select
    {
        tr.forceMode = 0;
        pickSceneImpl (r, c);
        return;
    }
    if (tr.pend.load() == c)                      // pressing a pending scene cancels it
    {
        tr.pend = -1;
        return;
    }
    const bool same = c == tr.cur.load() && tr.pend.load() < 0;
    const bool instant = hitNowParam->load() > 0.5f;
    if (q == 1)                                   // bank 2: select + hit (play once / stop)
    {
        tr.forceMode = 1;
        if (! same)
        {
            tr.pend = -1;
            tr.cur = c;
            tr.armed = true;
            if (instant)
                tr.startNow = c;
        }
        else
        {
            const bool nowArmed = ! tr.armed.load();
            tr.armed = nowArmed;
            if (nowArmed && instant)
                tr.startNow = c;
        }
        return;
    }
    tr.forceMode = 2;                             // bank 3: select + loop (play / stop)
    if (same)
    {
        const bool nowArmed = ! tr.armed.load();
        tr.armed = nowArmed;
        if (nowArmed && instant)
            tr.startNow = c;
    }
    else if (instant && ! tr.playing.load())      // a playing track still switches on the bar line
    {
        tr.pend = -1;
        tr.cur = c;
        tr.armed = true;
        tr.startNow = c;
    }
    else
    {
        pickSceneImpl (r, c);
        tr.armed = true;
    }
}

bool X4Processor::getNorm (int t, int q, int k, float& out)
{
    auto& tr = tracks[t];
    auto& sc = tr.scenes[targetScene (t)];
    if (q == 0)
    {
        if (k == 0) { out = juce::jlimit (0.0f, 1.0f, tr.volume.load() / 1.2f); return true; }
        if (k == 1) { out = juce::jlimit (0.0f, 1.0f, (sc.pitch.load() + 24.0f) / 48.0f); return true; }
        if (k == 2) { out = sc.start.load(); return true; }
        out = sc.end.load();
        return true;
    }
    if ((q == 1 || q == 2) && k < 2) { out = sc.send[(q - 1) * 2 + k].load(); return true; }
    if (q == 1 && k == 2) { out = sc.cut.load(); return true; }
    if (q == 1 && k == 3) { out = juce::jlimit (0.0f, 1.0f, (sc.res.load() - 0.5f) / 17.5f); return true; }
    if (q == 2 && k == 2) { out = juce::jlimit (0.0f, 1.0f, std::log (sc.lrate.load() / 0.05f) / std::log (400.0f)); return true; }
    if (q == 2 && k == 3) { out = sc.ldepth.load(); return true; }
    return false;                                 // sends / LFO arrive with the effects stage
}

void X4Processor::setNorm (int t, int q, int k, float x)
{
    auto& tr = tracks[t];
    auto& sc = tr.scenes[targetScene (t)];
    if (q == 0)
    {
        if (k == 0)      tr.volume = x * 1.2f;
        else if (k == 1) sc.pitch = (float) juce::roundToInt (x * 48.0f - 24.0f);
        else if (k == 2) sc.start = juce::jmin (x, sc.end.load() - 0.01f);
        else             sc.end = juce::jmax (x, sc.start.load() + 0.01f);
    }
    else if ((q == 1 || q == 2) && k < 2)
        sc.send[(q - 1) * 2 + k] = x;
    else if (q == 1 && k == 2)
        sc.cut = x;
    else if (q == 1 && k == 3)
        sc.res = 0.5f + x * 17.5f;
    else if (q == 2 && k == 2)
        sc.lrate = 0.05f * std::pow (400.0f, x);
    else if (q == 2 && k == 3)
        sc.ldepth = x;
}

void X4Processor::ccIn (int cc, int value)
{
    int fq = -1, fk = -1;
    for (int q = 0; q < 3 && fq < 0; ++q)
        for (int k = 0; k < 4; ++k)
            if (midiMap.cc[q][k].load() == cc)
            {
                fq = q;
                fk = k;
                break;
            }
    if (fq < 0)
        return;
    viewBank = fq;

    const int t = activeTrack.load();
    if (t != pkTrack)
    {
        for (auto& a : pk) for (auto& b : a) for (auto& e : b) e = PK();
        pkTrack = t;
    }
    float cur = 0.0f;
    if (! getNorm (t, fq, fk, cur))
        return;

    // Soft takeover: the control only takes over once it reaches or crosses the current value.
    const float x = (float) value / 127.0f;
    PK& p = pk[fq][fk][t];
    if (! p.init)
    {
        p.init = true;
        p.c = false;
        p.last = x;
        p.app = cur;
    }
    if (p.c && std::abs (cur - p.app) > 0.02f)
        p.c = false;
    if (! p.c && (std::abs (x - cur) <= 0.02f || ((p.last - cur) * (x - cur) <= 0.0f && p.last != x)))
        p.c = true;
    p.last = x;

    if (p.c)
    {
        p.app = x;
        setNorm (t, fq, fk, x);
        if (pkInfo.load() != 0)
        {
            pkInfo = 0;
            pkInfoSeq++;
        }
    }
    else
    {
        pkInfo = (1 << 30) | (fq << 24) | (fk << 20) | (juce::roundToInt (x * 100.0f) << 10) | juce::roundToInt (cur * 100.0f);
        pkInfoSeq++;
    }
}

// ---- learn (message thread) ----

void X4Processor::startLearn (int kind, int bank, bool chain)
{
    learnKindMsg = kind;
    learnBank = bank;
    learnChain = chain;
    learnCount = 0;
    learnFifo.reset();
    learnKind = kind;
    static const char* padPrompts[3] = { "Press the pad for track 1, scene 1", "Press the pad for track 1, scene 2",
                                         "Press the pad for track 2, scene 1" };
    static const char* trPrompts[3] = { "Press the button for Play / Stop", "Press the button for Fade in",
                                        "Press the button for Fade out" };
    learnPrompt = "[Bank " + juce::String (bank + 1) + "] "
                  + (kind == LearnPads ? juce::String (padPrompts[0])
                     : kind == LearnControls ? "Move " + juce::String (controlName (bank, 0))
                                             : juce::String (trPrompts[0]));
}

void X4Processor::cancelLearn()
{
    learnKind = 0;
    learnKindMsg = 0;
    learnChain = false;
    learnPrompt = "Learn cancelled.";
}

void X4Processor::clearBank (int bank)
{
    midiMap.pads[bank].n = -1;
    for (int k = 0; k < 4; ++k)
        midiMap.cc[bank][k] = -1;
    learnPrompt = "Bank " + juce::String (bank + 1) + " cleared.";
}

void X4Processor::pollLearn()
{
    while (learnKindMsg != 0 && learnFifo.getNumReady() > 0)
    {
        int s1, n1, s2, n2;
        learnFifo.prepareToRead (1, s1, n1, s2, n2);
        const int v = n1 > 0 ? learnBuf[s1] : 0;
        learnFifo.finishedRead (n1 + n2);
        learnFeed (v);
    }
}

void X4Processor::learnFeed (int v)
{
    const int st = v >> 8, d1 = v & 0xFF;
    const int need = learnKindMsg == LearnControls ? 4 : 3;
    int key = d1;
    if (learnKindMsg == LearnPads)
    {
        if (st != 0x90)
            return;
    }
    else if (learnKindMsg == LearnControls)
    {
        if (st != 0xB0)
            return;
    }
    else
        key = st == 0x90 ? d1 : 1000 + d1;

    for (int i = 0; i < learnCount; ++i)
        if (learnTmp[i] == key)
            return;
    learnTmp[learnCount++] = key;

    if (learnCount < need)
    {
        static const char* padPrompts[3] = { "Press the pad for track 1, scene 1", "Press the pad for track 1, scene 2",
                                             "Press the pad for track 2, scene 1" };
        static const char* trPrompts[3] = { "Press the button for Play / Stop", "Press the button for Fade in",
                                            "Press the button for Fade out" };
        learnPrompt = "[Bank " + juce::String (learnBank + 1) + "] "
                      + (learnKindMsg == LearnPads ? juce::String (padPrompts[learnCount])
                         : learnKindMsg == LearnControls ? "Move " + juce::String (controlName (learnBank, learnCount))
                                                         : juce::String (trPrompts[learnCount]));
        return;
    }
    learnFinish();
}

void X4Processor::learnFinish()
{
    learnKind = 0;
    const int kind = learnKindMsg;
    learnKindMsg = 0;
    if (kind == LearnPads)
    {
        auto& P = midiMap.pads[learnBank];
        P.sc = learnTmp[1] - learnTmp[0];
        P.row = learnTmp[2] - learnTmp[0];
        P.n = learnTmp[0];
        learnPrompt = "Pads mapped for bank " + juce::String (learnBank + 1) + ".";
        if (learnChain)
        {
            startLearn (LearnControls, learnBank, false);
            return;
        }
    }
    else if (kind == LearnControls)
    {
        for (int k = 0; k < 4; ++k)
            midiMap.cc[learnBank][k] = learnTmp[k];
        learnPrompt = "Sliders and knobs mapped for bank " + juce::String (learnBank + 1) + ".";
    }
    else
    {
        for (int i = 0; i < 3; ++i)
            midiMap.tr[i] = learnTmp[i];
        learnPrompt = "Transport mapped (shared by all banks).";
    }
    learnChain = false;
}

juce::String X4Processor::describeMapping (int bank) const
{
    juce::String s;
    const auto& P = midiMap.pads[bank];
    if (P.n.load() < 0)
        s << "Pads: not mapped\n";
    else
        s << "Pads: note " << P.n.load() << " is track 1 scene 1  (+" << P.sc.load() << " per scene, +"
          << P.row.load() << " per track)\n";

    s << "Controls: ";
    for (int k = 0; k < 4; ++k)
    {
        const int cc = midiMap.cc[bank][k].load();
        s << (k ? "   " : "") << (k < 2 ? "slider " : "knob ") << (k % 2 + 1) << " = "
          << (cc < 0 ? juce::String ("-") : "CC " + juce::String (cc));
    }
    s << "\nTransport (all banks): ";
    static const char* names[3] = { "Play/Stop", "Fade in", "Fade out" };
    for (int i = 0; i < 3; ++i)
    {
        const int key = midiMap.tr[i].load();
        s << (i ? "   " : "") << names[i] << " = "
          << (key < 0 ? juce::String ("-") : key >= 1000 ? "CC " + juce::String (key - 1000)
                                                        : "note " + juce::String (key));
    }
    return s;
}

// ---- MIDI inputs (standalone only) ----

void X4Processor::refreshMidiInputs()
{
    if (wrapperType != wrapperType_Standalone)
        return;
    const auto devices = juce::MidiInput::getAvailableDevices();

    for (int i = (int) midiIns.size(); --i >= 0;)
    {
        bool present = false;
        for (auto& d : devices)
            present = present || d.identifier == midiIns[(size_t) i]->getIdentifier();
        if (! present)
            midiIns.erase (midiIns.begin() + i);
    }
    for (auto& d : devices)
    {
        bool open = false;
        for (auto& m : midiIns)
            open = open || m->getIdentifier() == d.identifier;
        if (open)
            continue;
        if (auto in = juce::MidiInput::openDevice (d.identifier, &midiCb))
        {
            in->start();
            midiIns.push_back (std::move (in));
        }
    }
}

juce::StringArray X4Processor::midiInputNames() const
{
    juce::StringArray n;
    for (auto& m : midiIns)
        n.add (m->getName());
    return n;
}

// ------------------------------------------------------------------ state

juce::AudioProcessorEditor* X4Processor::createEditor()
{
    x4Log ("createEditor");
    auto* e = new X4Editor (*this);
    x4Log ("editor created");
    return e;
}

void X4Processor::getStateInformation (juce::MemoryBlock& destData)
{
    juce::XmlElement xml ("X4State");
    xml.setAttribute ("hostSync", (int) hostSyncOn.load());
    if (auto p = apvts.copyState().createXml())
        xml.addChildElement (p.release());

    for (int t = 0; t < kTracks; ++t)
    {
        auto& tr = tracks[t];
        auto* te = xml.createNewChildElement ("Track");
        te->setAttribute ("i", t);
        te->setAttribute ("vol", (double) tr.volume.load());
        te->setAttribute ("mute", (int) tr.mute.load());
        te->setAttribute ("long", (int) tr.longTrack.load());
        for (int k = 0; k < kScenes; ++k)
        {
            auto& sc = tr.scenes[k];
            auto* se = te->createNewChildElement ("Scene");
            se->setAttribute ("k", k);
            se->setAttribute ("path", sc.path);
            se->setAttribute ("loop", (int) sc.loop.load());
            se->setAttribute ("stretch", sc.stretch.load());
            se->setAttribute ("bars", sc.bars.load());
            se->setAttribute ("pitch", (double) sc.pitch.load());
            se->setAttribute ("mode", sc.mode.load());
            se->setAttribute ("start", (double) sc.start.load());
            se->setAttribute ("end", (double) sc.end.load());
            se->setAttribute ("slices", sc.slices.load());
            se->setAttribute ("ratio", sc.ratioIdx.load());
            se->setAttribute ("sync", (int) sc.sync.load());
            se->setAttribute ("mask", (int) sc.stepMask.load());
            se->setAttribute ("atk", (double) sc.atk.load());
            se->setAttribute ("dec", (double) sc.dec.load());
            se->setAttribute ("sus", (double) sc.sus.load());
            se->setAttribute ("rel", (double) sc.rel.load());
            se->setAttribute ("ftype", sc.ftype.load());
            se->setAttribute ("cut", (double) sc.cut.load());
            se->setAttribute ("res", (double) sc.res.load());
            se->setAttribute ("fenv", (double) sc.fenv.load());
            se->setAttribute ("fdec", (double) sc.fdec.load());
            se->setAttribute ("rev", (int) sc.rev.load());
            se->setAttribute ("pan", (double) sc.pan.load());
            se->setAttribute ("ltgt", sc.ltgt.load());
            se->setAttribute ("lshape", sc.lshape.load());
            se->setAttribute ("lsync", sc.lsync.load());
            se->setAttribute ("lrange", sc.lrange.load());
            se->setAttribute ("ldr", sc.ldr.load());
            se->setAttribute ("lrate", (double) sc.lrate.load());
            se->setAttribute ("ldepth", (double) sc.ldepth.load());
            for (int b = 0; b < kBuses; ++b)
                se->setAttribute ("send" + juce::String (b), (double) sc.send[b].load());
            se->setAttribute ("sckey", sc.scKey.load());
            se->setAttribute ("scmode", sc.scMode.load());
            se->setAttribute ("scth", (double) sc.scTh.load());
            se->setAttribute ("scam", (double) sc.scAm.load());
            se->setAttribute ("scat", (double) sc.scAt.load());
            se->setAttribute ("scrl", (double) sc.scRl.load());
            se->setAttribute ("schd", (double) sc.scHd.load());
        }
    }
    {
        auto* me = xml.createNewChildElement ("Master");
        for (int k = 0; k < fx::kMasterParams; ++k)
            me->setAttribute (fx::masterDefs()[k].key, (double) mst[k].load());
    }
    auto* be = xml.createNewChildElement ("Buses");
    for (int b = 0; b <= kBuses; ++b)
    {
        auto& bus = buses[b];
        auto* e = be->createNewChildElement ("Bus");
        e->setAttribute ("i", b);
        e->setAttribute ("ret", (double) bus.ret.load());
        e->setAttribute ("lim", (double) bus.lim.load());
        e->setAttribute ("sckey", bus.scKey.load());
        e->setAttribute ("scmode", bus.scMode.load());
        e->setAttribute ("scth", (double) bus.scTh.load());
        e->setAttribute ("scam", (double) bus.scAm.load());
        e->setAttribute ("scat", (double) bus.scAt.load());
        e->setAttribute ("scrl", (double) bus.scRl.load());
        e->setAttribute ("schd", (double) bus.scHd.load());
        for (int s = 0; s < 2; ++s)
        {
            auto& sl = bus.slot[s];
            const juce::String q = "s" + juce::String (s);
            e->setAttribute (q + "on", (int) bus.on[s].load());
            e->setAttribute (q + "type", sl.type.load());
            e->setAttribute (q + "mode", sl.mode.load());
            e->setAttribute (q + "mix", (double) sl.mix.load());
            for (int k = 0; k < fx::kMaxParams; ++k)
                e->setAttribute (q + "p" + juce::String (k), (double) sl.p[k].load());
        }
    }

    auto* me = xml.createNewChildElement ("Midi");
    for (int q = 0; q < 3; ++q)
    {
        me->setAttribute ("pn" + juce::String (q), midiMap.pads[q].n.load());
        me->setAttribute ("psc" + juce::String (q), midiMap.pads[q].sc.load());
        me->setAttribute ("prow" + juce::String (q), midiMap.pads[q].row.load());
        for (int k = 0; k < 4; ++k)
            me->setAttribute ("cc" + juce::String (q) + "_" + juce::String (k), midiMap.cc[q][k].load());
        me->setAttribute ("tr" + juce::String (q), midiMap.tr[q].load());
    }
    copyXmlToBinary (xml, destData);
}

void X4Processor::setStateInformation (const void* data, int sizeInBytes)
{
    x4Log ("setStateInformation bytes=" + juce::String (sizeInBytes));
    auto xml = getXmlFromBinary (data, sizeInBytes);
    if (xml == nullptr || ! xml->hasTagName ("X4State"))
        return;

    hostSyncOn = xml->getIntAttribute ("hostSync", 1) != 0;
    effBpm = bpmParam->load();
    if (auto* a = xml->getChildByName (apvts.state.getType().toString()))
        apvts.replaceState (juce::ValueTree::fromXml (*a));

    if (auto* me = xml->getChildByName ("Master"))
        for (int k = 0; k < fx::kMasterParams; ++k)
        {
            const auto& d = fx::masterDefs()[k];
            mst[k] = juce::jlimit (d.lo, d.hi, (float) me->getDoubleAttribute (d.key, d.def));
        }

    if (auto* be = xml->getChildByName ("Buses"))
        for (auto* e : be->getChildWithTagNameIterator ("Bus"))
        {
            const int b = e->getIntAttribute ("i", -1);
            if (b < 0 || b > kBuses)
                continue;
            auto& bus = buses[b];
            bus.ret = (float) e->getDoubleAttribute ("ret", 0.8);
            bus.lim = (float) e->getDoubleAttribute ("lim", 0.0);
            bus.scKey = juce::jlimit (-1, kTracks - 1, e->getIntAttribute ("sckey", -1));
            bus.scMode = juce::jlimit (0, 1, e->getIntAttribute ("scmode", 0));
            bus.scTh = (float) e->getDoubleAttribute ("scth", 0.35);
            bus.scAm = (float) e->getDoubleAttribute ("scam", 0.8);
            bus.scAt = (float) e->getDoubleAttribute ("scat", 0.1);
            bus.scRl = (float) e->getDoubleAttribute ("scrl", 0.35);
            bus.scHd = (float) e->getDoubleAttribute ("schd", 0.0);
            for (int s = 0; s < 2; ++s)
            {
                auto& sl = bus.slot[s];
                const juce::String q = "s" + juce::String (s);
                const int type = juce::jlimit (0, fx::NumTypes - 1, e->getIntAttribute (q + "type", 0));
                for (int k = 0; k < fx::kMaxParams; ++k)
                    sl.p[k] = (float) e->getDoubleAttribute (q + "p" + juce::String (k), 0.0);
                sl.mode = juce::jlimit (0, 9, e->getIntAttribute (q + "mode", 0));
                bus.on[s] = b == kBuses && e->getIntAttribute (q + "on", 0) != 0;
                sl.mix = (float) e->getDoubleAttribute (q + "mix", 1.0);
                sl.type = type;
            }
        }

    if (auto* me = xml->getChildByName ("Midi"))
        for (int q = 0; q < 3; ++q)
        {
            midiMap.pads[q].n = me->getIntAttribute ("pn" + juce::String (q), -1);
            midiMap.pads[q].sc = me->getIntAttribute ("psc" + juce::String (q), 1);
            midiMap.pads[q].row = me->getIntAttribute ("prow" + juce::String (q), 4);
            for (int k = 0; k < 4; ++k)
                midiMap.cc[q][k] = me->getIntAttribute ("cc" + juce::String (q) + "_" + juce::String (k), -1);
            midiMap.tr[q] = me->getIntAttribute ("tr" + juce::String (q), -1);
        }

    for (auto* te : xml->getChildWithTagNameIterator ("Track"))
    {
        const int t = te->getIntAttribute ("i", -1);
        if (t < 0 || t >= kTracks)
            continue;
        auto& tr = tracks[t];
        tr.volume = (float) te->getDoubleAttribute ("vol", 0.8);
        tr.mute = te->getIntAttribute ("mute", 0) != 0;
        tr.longTrack = te->getIntAttribute ("long", 0) != 0;

        for (auto* se : te->getChildWithTagNameIterator ("Scene"))
        {
            const int k = se->getIntAttribute ("k", -1);
            if (k < 0 || k >= kScenes)
                continue;
            auto& sc = tr.scenes[k];
            sc.loop = se->getIntAttribute ("loop", 1) != 0;
            sc.stretch = juce::jlimit (0, 2, se->getIntAttribute ("stretch", StretchOff));
            sc.bars = juce::jlimit (1, 16, se->getIntAttribute ("bars", 4));
            sc.pitch = (float) se->getDoubleAttribute ("pitch", 0.0);
            sc.mode = juce::jlimit (0, 1, se->getIntAttribute ("mode", 0));
            sc.start = (float) se->getDoubleAttribute ("start", 0.0);
            sc.end = (float) se->getDoubleAttribute ("end", 1.0);
            sc.slices = juce::jlimit (1, 16, se->getIntAttribute ("slices", 1));
            sc.ratioIdx = juce::jlimit (0, 4, se->getIntAttribute ("ratio", 2));
            sc.sync = se->getIntAttribute ("sync", 1) != 0;
            sc.stepMask = (unsigned) se->getIntAttribute ("mask", 0x1111);
            sc.atk = (float) se->getDoubleAttribute ("atk", 0.0);
            sc.dec = (float) se->getDoubleAttribute ("dec", 0.3);
            sc.sus = (float) se->getDoubleAttribute ("sus", 1.0);
            sc.rel = (float) se->getDoubleAttribute ("rel", 0.05);
            sc.ftype = juce::jlimit (0, 2, se->getIntAttribute ("ftype", 0));
            sc.cut = (float) se->getDoubleAttribute ("cut", 1.0);
            sc.res = (float) se->getDoubleAttribute ("res", 0.7);
            sc.fenv = (float) se->getDoubleAttribute ("fenv", 0.0);
            sc.fdec = (float) se->getDoubleAttribute ("fdec", 0.3);
            sc.rev = se->getIntAttribute ("rev", 0) != 0;
            sc.pan = juce::jlimit (-1.0f, 1.0f, (float) se->getDoubleAttribute ("pan", 0.0));
            sc.ltgt = juce::jlimit (0, 7, se->getIntAttribute ("ltgt", 0));
            sc.lshape = juce::jlimit (0, 5, se->getIntAttribute ("lshape", 0));
            sc.lsync = juce::jlimit (0, 7, se->getIntAttribute ("lsync", 0));
            sc.lrange = juce::jlimit (0, 2, se->getIntAttribute ("lrange", 1));
            sc.ldr = juce::jlimit (0, 2, se->getIntAttribute ("ldr", 1));
            sc.lrate = (float) se->getDoubleAttribute ("lrate", 1.0);
            sc.ldepth = (float) se->getDoubleAttribute ("ldepth", 0.0);
            for (int b = 0; b < kBuses; ++b)
                sc.send[b] = (float) se->getDoubleAttribute ("send" + juce::String (b), 0.0);
            sc.scKey = juce::jlimit (-1, kTracks - 1, se->getIntAttribute ("sckey", -1));
            sc.scMode = juce::jlimit (0, 1, se->getIntAttribute ("scmode", 0));
            sc.scTh = (float) se->getDoubleAttribute ("scth", 0.35);
            sc.scAm = (float) se->getDoubleAttribute ("scam", 0.8);
            sc.scAt = (float) se->getDoubleAttribute ("scat", 0.1);
            sc.scRl = (float) se->getDoubleAttribute ("scrl", 0.35);
            sc.scHd = (float) se->getDoubleAttribute ("schd", 0.0);

            const juce::File f (se->getStringAttribute ("path"));
            if (f.existsAsFile())
                loadSceneAsync (t, k, f, false);
        }
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new X4Processor();
}
