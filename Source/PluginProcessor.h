#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>

// Stage 0 scaffold: one sample slot, trigger / stop / loop / gain.
// Later stages grow this into four tracks, sequencer, envelopes, FX.
class X4Processor : public juce::AudioProcessor
{
public:
    X4Processor();
    ~X4Processor() override = default;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    using juce::AudioProcessor::processBlock;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "x4_ouroboros"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    // Message-thread calls
    juce::Result loadSample (const juce::File& file);
    juce::String getSampleName() const;

    // Any-thread calls
    void trigger() { triggerFlag = true; }
    void stop()    { stopFlag = true; }

    juce::AudioProcessorValueTreeState apvts;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();

    mutable juce::CriticalSection lock;   // guards the sample data below
    juce::AudioBuffer<float> sample;
    double fileRate = 44100.0;
    juce::String sampleName;

    double hostRate = 44100.0;
    double pos = 0.0;
    bool playing = false;

    std::atomic<bool> triggerFlag { false }, stopFlag { false };
    std::atomic<float>* gainDb = nullptr;
    std::atomic<float>* loopOn = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (X4Processor)
};
