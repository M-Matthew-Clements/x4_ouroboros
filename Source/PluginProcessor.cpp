#include "PluginProcessor.h"
#include "PluginEditor.h"

namespace
{
    inline float tap (const float* x, int len, int i, bool loop)
    {
        if (loop)
        {
            if (i < 0)    i += len;
            else if (i >= len) i -= len;
            return x[i];
        }
        return (i < 0 || i >= len) ? 0.0f : x[i];
    }

    // 4-point Catmull-Rom interpolation
    inline float hermite (const float* x, int len, int i, float f, bool loop)
    {
        const float ym1 = tap (x, len, i - 1, loop), y0 = tap (x, len, i, loop);
        const float y1  = tap (x, len, i + 1, loop), y2 = tap (x, len, i + 2, loop);
        const float c1 = 0.5f * (y1 - ym1);
        const float c2 = ym1 - 2.5f * y0 + 2.0f * y1 - 0.5f * y2;
        const float c3 = 0.5f * (y2 - ym1) + 1.5f * (y0 - y1);
        return ((c3 * f + c2) * f + c1) * f + y0;
    }
}

X4Processor::X4Processor()
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "STATE", createLayout())
{
    bpmParam = apvts.getRawParameterValue ("bpm");
    masterParam = apvts.getRawParameterValue ("master");
    for (auto& v : voices)
        v.inBuf.setSize (2, kMaxIn);
    tracks[0].longTrack = true;
    tracks[1].longTrack = true;
}

X4Processor::~X4Processor()
{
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
    return { p.begin(), p.end() };
}

void X4Processor::prepareToPlay (double sampleRate, int)
{
    hostRate = sampleRate;
    trackBuf.setSize (2, kChunk);
    masterGain.reset (sampleRate, 0.02);
    masterGain.setCurrentAndTargetValue (juce::Decibels::decibelsToGain (masterParam->load()));

    for (auto& v : voices)
    {
        v.active = false;
        v.stretch.presetDefault (2, (float) sampleRate);
        // Warm-up so the library allocates its internal buffers now, not on the audio thread.
        std::vector<float> dummy ((size_t) v.stretch.outputSeekLength (4.0f) + 16, 0.0f);
        float* p[2] = { dummy.data(), dummy.data() };
        v.stretch.outputSeek (p, v.stretch.outputSeekLength (4.0f));
        v.stretch.reset();
    }
    clockPos = 0.0;
    wasRunning = false;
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
    auto& tr = tracks[t];
    if (k == tr.cur.load())      { tr.pend = -1; return; }
    if (tr.playing.load() && running.load())
        tr.pend = k;                    // switch on the next bar line
    else
    {
        tr.pend = -1;
        tr.cur = k;
    }
}

void X4Processor::loadSceneAsync (int t, int k, const juce::File& file, bool guessBars)
{
    const bool isLong = tracks[t].longTrack.load();
    const juce::int64 slotCap = isLong ? longSlotCap : normalSlotCap;
    const juce::int64 existing = tracks[t].scenes[k].data ? tracks[t].scenes[k].data->bytes() : 0;
    const juce::int64 usedOthers = bytesUsed.load() - existing;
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
    const juce::int64 old = sc.data ? sc.data->bytes() : 0;
    if (bytesUsed.load() - old + sd->bytes() > totalBudgetBytes)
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
    bytesUsed += sd->bytes() - old;
    sc.name = file.getFileNameWithoutExtension();
    sc.path = file.getFullPathName();

    // Guess a sensible bar count from the sample length and current tempo.
    if (guessBars)
    {
    const double barSec = 240.0 / (double) bpmParam->load();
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

void X4Processor::clearScene (int t, int k)
{
    auto& sc = tracks[t].scenes[k];
    std::shared_ptr<SampleData> oldData;
    {
        const juce::ScopedLock sl (dataLock);
        oldData = std::move (sc.data);
        sc.gen++;
    }
    if (oldData)
        bytesUsed -= oldData->bytes();
    sc.name = {};
    sc.path = {};
}

// ------------------------------------------------------------------ audio

void X4Processor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const auto t0 = juce::Time::getHighResolutionTicks();
    buffer.clear();

    const juce::ScopedTryLock tl (dataLock);
    if (! tl.isLocked())
        return;

    const int total = buffer.getNumSamples();
    float* L = buffer.getWritePointer (0);
    float* R = buffer.getNumChannels() > 1 ? buffer.getWritePointer (1) : L;

    const bool run = running.load();
    if (run && ! wasRunning)
    {
        clockPos = 0.0;
        barCount = 0;
        needBar = true;
    }
    if (! run && wasRunning)
        for (auto& v : voices)
            if (v.active)
                v.stopping = true;
    wasRunning = run;

    const double barLen = 240.0 / (double) bpmParam->load() * hostRate;
    masterGain.setTargetValue (juce::Decibels::decibelsToGain (masterParam->load()));

    int done = 0;
    while (done < total)
    {
        int n = juce::jmin (kChunk, total - done);
        if (run)
        {
            if (needBar)
            {
                needBar = false;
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
        L[i] = juce::jlimit (-1.0f, 1.0f, L[i] * g);
        if (R != L)
            R[i] = juce::jlimit (-1.0f, 1.0f, R[i] * g);
    }

    const double used = juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0);
    const float load = (float) (used / ((double) total / hostRate));
    cpuLoad = cpuLoad.load() * 0.9f + load * 0.1f;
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
            continue;
        }

        if (! v.active || v.stopping || changed || v.scene != &sc || v.gen != sc.gen.load())
            startVoice (v, sc, barLen);
        else if (sc.loop.load() && sc.stretch.load() == Varispeed
                 && (barCount - v.startBar) % juce::jmax (1, sc.bars.load()) == 0)
            v.pos = 0.0;                 // re-lock the loop to the grid
    }
}

void X4Processor::startVoice (Voice& v, const Scene& sc, double barLen)
{
    const SampleData& d = *sc.data;
    const int len = d.buf.getNumSamples();
    v.active = true;
    v.stopping = false;
    v.fade = 0.0f;
    v.pos = 0.0;
    v.startBar = barCount;
    v.scene = &sc;
    v.gen = sc.gen.load();
    v.useStretch = false;

    if (sc.loop.load() && sc.stretch.load() == TimeStretch)
    {
        const double r = (double) len / ((double) juce::jmax (1, sc.bars.load()) * barLen);
        if (r >= 0.25 && r <= 4.0)
        {
            const float transpose = (float) (d.rate / hostRate * std::pow (2.0, sc.pitch.load() / 12.0));
            v.stretch.setTransposeFactor (transpose);
            v.lastTranspose = transpose;
            const int L = v.stretch.outputSeekLength ((float) r);
            if (L < len)
            {
                const float* c0 = d.buf.getReadPointer (0);
                const float* c1 = d.buf.getNumChannels() > 1 ? d.buf.getReadPointer (1) : c0;
                const float* src[2] = { c0, c1 };
                v.stretch.outputSeek (src, L);
                v.inPosI = L;
                v.inPosD = (double) L;
                v.useStretch = true;
            }
        }
    }
}

void X4Processor::renderChunk (float* L, float* R, int n, double barLen)
{
    for (int t = 0; t < kTracks; ++t)
    {
        auto& tr = tracks[t];
        auto& v = voices[t];
        if (! v.active)
        {
            tr.playing = false;
            continue;
        }

        const Scene& sc = tr.scenes[tr.cur.load()];
        const SampleData* d = sc.data.get();
        if (d == nullptr || v.scene != &sc || v.gen != sc.gen.load())
        {
            v.active = false;
            tr.playing = false;
            continue;
        }
        if (! tr.armed.load())
            v.stopping = true;

        float* o0 = trackBuf.getWritePointer (0);
        float* o1 = trackBuf.getWritePointer (1);
        bool finished = false;
        if (v.useStretch)
            renderStretch (v, *d, sc, o0, o1, n, barLen);
        else
            renderResample (v, *d, sc, o0, o1, n, barLen, finished);

        const float vol = tr.mute.load() ? 0.0f : tr.volume.load();
        const float fadeUp = 1.0f / (float) (0.002 * hostRate);
        const float fadeDn = 1.0f / (float) (0.008 * hostRate);
        const float v0 = v.lastVol;
        for (int i = 0; i < n; ++i)
        {
            if (v.stopping)
                v.fade = juce::jmax (0.0f, v.fade - fadeDn);
            else if (v.fade < 1.0f)
                v.fade = juce::jmin (1.0f, v.fade + fadeUp);
            const float g = (v0 + (vol - v0) * (float) (i + 1) / (float) n) * v.fade;
            L[i] += o0[i] * g;
            R[i] += o1[i] * g;
        }
        v.lastVol = vol;

        const int len = d->buf.getNumSamples();
        if (v.stopping && v.fade <= 0.0f)
            v.active = false;
        if (finished)
        {
            v.active = false;
            tr.armed = false;            // one-shots disarm when they finish
        }
        tr.playing = v.active;
        const double p = v.useStretch ? (double) (v.inPosI % len) : v.pos;
        tr.progress = (float) juce::jlimit (0.0, 1.0, p / (double) len);
    }
}

void X4Processor::renderResample (Voice& v, const SampleData& d, const Scene& sc, float* o0, float* o1,
                                  int n, double barLen, bool& finished)
{
    const int len = d.buf.getNumSamples();
    const float* c0 = d.buf.getReadPointer (0);
    const float* c1 = d.buf.getNumChannels() > 1 ? d.buf.getReadPointer (1) : c0;
    const bool loop = sc.loop.load();

    double rate = d.rate / hostRate;
    if (loop && sc.stretch.load() == Varispeed)
        rate = (double) len / ((double) juce::jmax (1, sc.bars.load()) * barLen);
    rate *= std::pow (2.0, sc.pitch.load() / 12.0);

    for (int i = 0; i < n; ++i)
    {
        if (v.pos >= (double) len)
        {
            if (loop)
                v.pos = std::fmod (v.pos, (double) len);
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
        o0[i] = hermite (c0, len, i0, f, loop);
        o1[i] = hermite (c1, len, i0, f, loop);
        v.pos += rate;
    }
}

void X4Processor::renderStretch (Voice& v, const SampleData& d, const Scene& sc, float* o0, float* o1,
                                 int n, double barLen)
{
    const int len = d.buf.getNumSamples();
    const float* c0 = d.buf.getReadPointer (0);
    const float* c1 = d.buf.getNumChannels() > 1 ? d.buf.getReadPointer (1) : c0;

    const double r = juce::jlimit (0.25, 4.0, (double) len / ((double) juce::jmax (1, sc.bars.load()) * barLen));
    const float transpose = (float) (d.rate / hostRate * std::pow (2.0, sc.pitch.load() / 12.0));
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
    int idx = (int) (v.inPosI % len);
    for (int j = 0; j < inN; ++j)
    {
        i0[j] = c0[idx];
        i1[j] = c1[idx];
        if (++idx >= len)
            idx = 0;
    }

    float* ins[2] = { i0, i1 };
    float* outs[2] = { o0, o1 };
    v.stretch.process (ins, inN, outs, n);

    v.inPosI = target;
    while (v.inPosI >= len)
    {
        v.inPosI -= len;
        v.inPosD -= (double) len;
    }
}

// ------------------------------------------------------------------ state

juce::AudioProcessorEditor* X4Processor::createEditor()
{
    return new X4Editor (*this);
}

void X4Processor::getStateInformation (juce::MemoryBlock& destData)
{
    juce::XmlElement xml ("X4State");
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
        }
    }
    copyXmlToBinary (xml, destData);
}

void X4Processor::setStateInformation (const void* data, int sizeInBytes)
{
    auto xml = getXmlFromBinary (data, sizeInBytes);
    if (xml == nullptr || ! xml->hasTagName ("X4State"))
        return;

    if (auto* a = xml->getChildByName (apvts.state.getType().toString()))
        apvts.replaceState (juce::ValueTree::fromXml (*a));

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
            sc.stretch = juce::jlimit (0, 2, se->getIntAttribute ("stretch", TimeStretch));
            sc.bars = juce::jlimit (1, 16, se->getIntAttribute ("bars", 4));
            sc.pitch = (float) se->getDoubleAttribute ("pitch", 0.0);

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
