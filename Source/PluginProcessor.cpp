#include "PluginProcessor.h"
#include "PluginEditor.h"

X4Processor::X4Processor()
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "STATE", createLayout())
{
    gainDb = apvts.getRawParameterValue ("gain");
    loopOn = apvts.getRawParameterValue ("loop");
}

juce::AudioProcessorValueTreeState::ParameterLayout X4Processor::createLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> p;
    p.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "gain", 1 }, "Gain",
        juce::NormalisableRange<float> (-60.0f, 6.0f, 0.1f), 0.0f));
    p.push_back (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "loop", 1 }, "Loop", false));
    return { p.begin(), p.end() };
}

void X4Processor::prepareToPlay (double sampleRate, int)
{
    hostRate = sampleRate;
}

bool X4Processor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

juce::Result X4Processor::loadSample (const juce::File& file)
{
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (fm.createReaderFor (file));
    if (reader == nullptr)
        return juce::Result::fail ("Unsupported file (use WAV, AIFF or FLAC)");

    // Memory-based limit rather than a time limit. Samples are held in RAM as
    // 32-bit float, mono files as one channel. 400 MB is roughly 17 min of
    // 44.1k stereo, or 35 min of 44.1k mono.
    const int numCh = reader->numChannels == 1 ? 1 : 2;
    const juce::int64 bytes = reader->lengthInSamples * numCh * (juce::int64) sizeof (float);
    constexpr juce::int64 maxBytes = 400LL * 1024 * 1024;
    if (bytes > maxBytes)
    {
        const double mins = (double) reader->lengthInSamples / reader->sampleRate / 60.0;
        return juce::Result::fail ("Too large for memory (" + juce::String (mins, 1)
                                   + " min at this quality)");
    }

    const int n = (int) reader->lengthInSamples;
    juce::AudioBuffer<float> tmp (numCh, n);
    if (! reader->read (&tmp, 0, n, 0, true, true))
        return juce::Result::fail ("Could not read the file");

    {
        const juce::ScopedLock sl (lock);
        sample = std::move (tmp);
        fileRate = reader->sampleRate;
        sampleName = file.getFileName();
        pos = 0.0;
        playing = false;
    }

    apvts.state.setProperty ("samplePath", file.getFullPathName(), nullptr);
    return juce::Result::ok();
}

juce::String X4Processor::getSampleName() const
{
    const juce::ScopedLock sl (lock);
    return sampleName;
}

void X4Processor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    buffer.clear();

    // Scaffold: MIDI note-on retriggers the sample (not sample-accurate yet).
    for (const auto meta : midi)
    {
        const auto msg = meta.getMessage();
        if (msg.isNoteOn())
            triggerFlag = true;
        else if (msg.isAllNotesOff() || msg.isAllSoundOff())
            stopFlag = true;
    }

    const juce::ScopedTryLock tl (lock);
    if (! tl.isLocked() || sample.getNumSamples() == 0)
        return;

    if (stopFlag.exchange (false))
        playing = false;
    if (triggerFlag.exchange (false))
    {
        pos = 0.0;
        playing = true;
    }
    if (! playing)
        return;

    const int total = sample.getNumSamples();
    const double ratio = fileRate / hostRate;
    const bool loop = loopOn->load() > 0.5f;
    const float g = juce::Decibels::decibelsToGain (gainDb->load());
    const int outCh = buffer.getNumChannels();

    for (int i = 0; i < buffer.getNumSamples(); ++i)
    {
        if (pos >= (double) total)
        {
            if (loop)
                pos = std::fmod (pos, (double) total);
            else
            {
                playing = false;
                break;
            }
        }

        const int i0 = (int) pos;
        int i1 = i0 + 1;
        if (i1 >= total)
            i1 = loop ? 0 : i0;
        const float frac = (float) (pos - (double) i0);

        for (int ch = 0; ch < outCh; ++ch)
        {
            const float* src = sample.getReadPointer (juce::jmin (ch, sample.getNumChannels() - 1));
            buffer.getWritePointer (ch)[i] = (src[i0] + (src[i1] - src[i0]) * frac) * g;
        }
        pos += ratio;
    }
}

juce::AudioProcessorEditor* X4Processor::createEditor()
{
    return new X4Editor (*this);
}

void X4Processor::getStateInformation (juce::MemoryBlock& destData)
{
    if (auto xml = apvts.copyState().createXml())
        copyXmlToBinary (*xml, destData);
}

void X4Processor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
        {
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
            const juce::File f (apvts.state.getProperty ("samplePath").toString());
            if (f.existsAsFile())
                (void) loadSample (f);
        }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new X4Processor();
}
