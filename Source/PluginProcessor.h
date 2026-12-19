#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <signalsmith-stretch/signalsmith-stretch.h>

constexpr int kTracks = 4;
constexpr int kScenes = 4;

enum StretchMode { StretchOff = 0, Varispeed = 1, TimeStretch = 2 };

// Decoded audio for one scene. Shared so the audio thread never frees it.
struct SampleData
{
    juce::AudioBuffer<float> buf;
    double rate = 44100.0;
    juce::int64 bytes() const { return (juce::int64) buf.getNumChannels() * buf.getNumSamples() * (juce::int64) sizeof (float); }
};

struct Scene
{
    std::shared_ptr<SampleData> data;      // guarded by X4Processor::dataLock
    std::atomic<unsigned> gen { 0 };       // bumped whenever data changes
    juce::String name, path;               // message thread only
    std::atomic<bool> loop { true };
    std::atomic<int> stretch { TimeStretch };
    std::atomic<int> bars { 4 };
    std::atomic<float> pitch { 0.0f };     // semitones
};

struct Track
{
    Scene scenes[kScenes];
    std::atomic<float> volume { 0.8f };
    std::atomic<bool> mute { false }, longTrack { false }, armed { false };
    std::atomic<bool> playing { false };   // written by audio thread
    std::atomic<float> progress { 0.0f };  // 0..1 through the loop (UI only)
    std::atomic<int> cur { 0 }, pend { -1 };
};

class X4Processor : public juce::AudioProcessor
{
public:
    X4Processor();
    ~X4Processor() override;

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

    // ---- UI-facing API (message thread) ----
    void setRunning (bool r) { running = r; }
    bool isRunning() const { return running.load(); }
    void toggleArm (int t) { tracks[t].armed = ! tracks[t].armed.load(); }
    void pickScene (int t, int k);
    int  targetScene (int t) const;            // scene being edited / about to play
    void loadSceneAsync (int t, int k, const juce::File& file, bool guessBars = true);
    void clearScene (int t, int k);

    Track tracks[kTracks];
    juce::AudioProcessorValueTreeState apvts;

    std::atomic<float> cpuLoad { 0.0f }, barPhase { 0.0f };
    std::atomic<juce::int64> bytesUsed { 0 };
    juce::String statusMessage;                // message thread only

    // Sample memory limits (8 GB machine)
    static constexpr juce::int64 totalBudgetBytes = 2048LL * 1024 * 1024;
    static constexpr juce::int64 normalSlotCap    =  120LL * 1024 * 1024;   // ~5 min stereo @44.1k
    static constexpr juce::int64 longSlotCap      =  450LL * 1024 * 1024;   // ~19 min stereo @44.1k

private:
    static constexpr int kChunk = 256;
    static constexpr int kMaxIn = kChunk * 4 + 16;

    struct Voice
    {
        bool active = false, stopping = false, useStretch = false;
        double pos = 0.0, inPosD = 0.0;
        juce::int64 inPosI = 0;
        float fade = 0.0f, lastVol = 0.0f, lastTranspose = 0.0f;
        int startBar = 0;
        const Scene* scene = nullptr;
        unsigned gen = 0;
        juce::AudioBuffer<float> inBuf;
        signalsmith::stretch::SignalsmithStretch<float> stretch;
    };

    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    void onBar (double barLen);
    void startVoice (Voice& v, const Scene& sc, double barLen);
    void renderChunk (float* L, float* R, int n, double barLen);
    void renderResample (Voice& v, const SampleData& d, const Scene& sc, float* o0, float* o1, int n,
                         double barLen, bool& finished);
    void renderStretch (Voice& v, const SampleData& d, const Scene& sc, float* o0, float* o1, int n,
                        double barLen);
    void applyLoaded (int t, int k, std::shared_ptr<SampleData> sd, const juce::String& err,
                      const juce::File& file, bool guessBars);

    juce::CriticalSection dataLock;
    Voice voices[kTracks];
    juce::AudioBuffer<float> trackBuf;
    juce::SmoothedValue<float> masterGain;

    double hostRate = 44100.0;
    double clockPos = 0.0;
    int barCount = 0;
    bool needBar = false, wasRunning = false;
    std::atomic<bool> running { false };

    std::atomic<float>* bpmParam = nullptr;
    std::atomic<float>* masterParam = nullptr;

    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
    std::atomic<int> pendingLoads { 0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (X4Processor)
};
