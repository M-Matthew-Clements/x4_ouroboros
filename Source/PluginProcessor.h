#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_devices/juce_audio_devices.h>
#include <signalsmith-stretch/signalsmith-stretch.h>
#include "Fx.h"

// Writes a line to %TEMP%\x4_ouroboros_log.txt (startup diagnostics).
void x4Log (const juce::String& message);

constexpr int kTracks = 4;
constexpr int kScenes = 4;
constexpr int kBuses = 4;

enum StretchMode { StretchOff = 0, Varispeed = 1, TimeStretch = 2 };

// Decoded audio for one scene. Shared so the audio thread never frees it.
struct SampleData
{
    juce::AudioBuffer<float> buf;
    double rate = 44100.0;
    std::vector<float> peaks;              // min/max pairs for the waveform display
    juce::int64 bytes() const { return (juce::int64) buf.getNumChannels() * buf.getNumSamples() * (juce::int64) sizeof (float); }
};

struct Env { int stage = 0; float level = 0.0f, relDec = 0.0f; };   // 0 idle, 1 attack, 2 decay, 3 sustain, 4 release
struct EnvP { float atkInc = 1.0f, decDec = 0.0f, sus = 1.0f; };

struct Scene
{
    std::shared_ptr<SampleData> data;      // guarded by X4Processor::dataLock
    std::atomic<unsigned> gen { 0 };       // bumped whenever data changes
    juce::String name, path;               // message thread only
    std::atomic<bool> loop { true };
    std::atomic<int> stretch { StretchOff };       // free play by default
    std::atomic<int> bars { 4 };
    std::atomic<float> pitch { 0.0f };     // semitones

    // stage 3
    std::atomic<int> mode { 0 };           // 0 = loop / one-shot, 1 = steps
    std::atomic<float> start { 0.0f }, end { 1.0f };      // region, fraction of the sample
    std::atomic<int> slices { 1 }, ratioIdx { 2 };
    std::atomic<bool> sync { true };
    std::atomic<unsigned> stepMask { 0x1111u };            // 16 steps, bit n = step n
    std::atomic<float> atk { 0.0f }, dec { 0.3f }, sus { 1.0f }, rel { 0.05f };
    std::atomic<int> ftype { 0 };          // 0 low-pass, 1 high-pass, 2 band-pass
    std::atomic<float> cut { 1.0f }, res { 0.7f }, fenv { 0.0f }, fdec { 0.3f };

    // stage 3b
    std::atomic<bool> rev { false };
    std::atomic<int> scKey { -1 }, scMode { 0 };           // key track (-1 = off), 0 duck / 1 gate
    std::atomic<float> scTh { 0.35f }, scAm { 0.8f }, scAt { 0.1f }, scRl { 0.35f }, scHd { 0.0f };

    // stage 4c: LFO
    std::atomic<int> ltgt { 0 };           // 0 filter, 1 volume, 2 pitch, 3..6 send A-D, 7 pan
    std::atomic<int> lshape { 0 };         // 0 sine, 1 triangle, 2 square, 3 saw, 4 smooth random, 5 sample & hold
    std::atomic<int> lsync { 0 };          // 0 free (Hz), 1..7 = 4 bars, 2 bars, 1 bar, 1/2, 1/4, 1/8, 1/16 (locked to the bar clock)
    std::atomic<int> lrange { 1 }, ldr { 1 };   // rate range (slow / normal / fast), depth range (low / normal / high)
    std::atomic<float> lrate { 1.0f }, ldepth { 0.0f };

    std::atomic<float> pan { 0.0f };           // -1 left .. +1 right (balance law: the far side is untouched, the near side fades out)
    std::atomic<float> send[kBuses];           // per-scene send levels to buses A-D
    Scene() { for (auto& s : send) s = 0.0f; }

    void copyParamsFrom (const Scene& o)
    {
        for (int i = 0; i < kBuses; ++i) send[i] = o.send[i].load();
        pan = o.pan.load();
        loop = o.loop.load(); stretch = o.stretch.load(); bars = o.bars.load(); pitch = o.pitch.load();
        mode = o.mode.load(); start = o.start.load(); end = o.end.load(); slices = o.slices.load();
        ratioIdx = o.ratioIdx.load(); sync = o.sync.load(); stepMask = o.stepMask.load();
        atk = o.atk.load(); dec = o.dec.load(); sus = o.sus.load(); rel = o.rel.load();
        ftype = o.ftype.load(); cut = o.cut.load(); res = o.res.load(); fenv = o.fenv.load(); fdec = o.fdec.load();
        rev = o.rev.load(); scKey = o.scKey.load(); scMode = o.scMode.load(); scTh = o.scTh.load();
        scAm = o.scAm.load(); scAt = o.scAt.load(); scRl = o.scRl.load(); scHd = o.scHd.load();
        ltgt = o.ltgt.load(); lshape = o.lshape.load(); lsync = o.lsync.load(); lrange = o.lrange.load();
        ldr = o.ldr.load(); lrate = o.lrate.load(); ldepth = o.ldepth.load();
    }
};

// LFO waveform at phase ph (cycles). a / b are the previous / current random values for shapes 4 and 5.
inline float lfoShapeAt (double ph, int shape, float a, float b)
{
    const float f = (float) (ph - std::floor (ph));
    switch (shape)
    {
        case 0:  return std::sin (6.2831853f * f);
        case 1:  return f < 0.5f ? 4.0f * f - 1.0f : 3.0f - 4.0f * f;
        case 2:  return f < 0.5f ? 1.0f : -1.0f;
        case 3:  return 2.0f * f - 1.0f;
        case 4:  { const float s = f * f * (3.0f - 2.0f * f); return a + (b - a) * s; }
        default: return b;
    }
}

// One effect in a bus. Parameters are stored in real units (see fx::def).
struct FxSlot
{
    std::atomic<int> type { 0 }, mode { 0 };
    std::atomic<float> mix { 1.0f };
    std::atomic<float> p[fx::kMaxParams];
    FxSlot() { for (auto& a : p) a = 0.0f; }
};

struct FxBus
{
    FxSlot slot[2];                              // effect 1 feeds effect 2
    std::atomic<float> ret { 0.8f }, lim { 0.0f };
    std::atomic<int> scKey { -1 }, scMode { 0 };
    std::atomic<float> scTh { 0.35f }, scAm { 0.8f }, scAt { 0.1f }, scRl { 0.35f }, scHd { 0.0f };
    std::atomic<float> scReduction { 1.0f };
    std::atomic<bool> on[2], hit[2];             // master inserts only: switched on / held down (momentary)
    FxBus() { for (auto& a : on) a = false; for (auto& a : hit) a = false; }
};

struct Track
{
    Scene scenes[kScenes];
    std::atomic<float> volume { 0.8f };
    std::atomic<bool> mute { false }, longTrack { false }, armed { false };
    std::atomic<bool> playing { false };   // written by audio thread
    std::atomic<float> progress { 0.0f };  // 0..1 through the loop (UI only)
    std::atomic<int> cur { 0 }, pend { -1 };
    std::atomic<int> forceMode { 0 };      // 0 = scene setting, 1 = hit (one-shot), 2 = loop (set by pads)
    std::atomic<float> fadeTarget { 1.0f };
    std::atomic<int> stepIndex { -1 };     // current step (steps mode), for the UI
    std::atomic<int> engaged { 0 };        // loop voice path: 0 free play, 1 varispeed, 2 time-stretch, 3 stretch out of range
    std::atomic<float> fitRatio { 1.0f };  // source samples per output sample needed to fit the bars
    std::atomic<float> envLevel { 0.0f };  // live envelope level for the UI
    std::atomic<float> scReduction { 1.0f };   // sidechain gain (1 = untouched)
    std::atomic<int> startNow { -1 };      // pad request: start this scene immediately
    std::atomic<float> lfoVal { 0.0f }, lfoPhase { 0.0f }, lfoRA { 0.0f }, lfoRB { 0.0f };   // live LFO state for the UI
    std::atomic<bool> lfoActive { false };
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
    std::atomic<bool> hostSyncOn { true };           // user switch (plugin builds only)
    std::atomic<float> hostBpmShown { 0.0f };
    float bpmNow() const { return effBpm.load(); }
    bool isHostSynced() const { return hostSynced.load(); }
    bool canHostSync() const { return wrapperType != wrapperType_Standalone; }
    bool isRunning() const { return running.load(); }
    void toggleArm (int t) { tracks[t].forceMode = 0; tracks[t].armed = ! tracks[t].armed.load(); }
    void pickScene (int t, int k);
    int  targetScene (int t) const;            // scene being edited / about to play
    void loadSceneAsync (int t, int k, const juce::File& file, bool guessBars = true);
    void clearScene (int t, int k);
    void trimScene (int t, int k);
    // ---- projects ----
    void newProject();                         // everything back to defaults (transport stopped, all scenes cleared)
    bool saveProjectTo (const juce::File&, bool collectSamples = false);
    bool loadProjectFrom (const juce::File&);
    juce::StringArray recentProjects() const;              // newest first, only files that still exist
    void addRecentProject (const juce::File&);
    void autosaveIfChanged();                              // quietly writes Documents/x4_ouroboros/autosave.x4proj when the state changed
    juce::MemoryBlock lastAutosave;
    static juce::File appFolder();                         // Documents/x4_ouroboros
    juce::String projectName;                  // message thread only; shown in the UI
    // ---- effect presets (one slot: type, mode, mix and all parameters) ----
    static juce::File presetFolder (int type);             // Documents/x4_ouroboros/presets/<effect name>
    bool savePreset (int bus, int slot, const juce::String& name);
    bool loadPreset (int bus, int slot, const juce::File&);             // crop the sample to the start/end region (saved as a new WAV so it reloads)
    void copyScene (int t, int k);
    void pasteScene (int t, int k);
    bool clipboardFilled() const { return clipValid; }

    // ---- resample (stage 5a): records the final output for N bars, from the next bar line ----
    // destT < 0 saves a WAV only; otherwise the take is also loaded into that track/scene. Always saved to Documents/x4_ouroboros.
    bool startResample (int bars, int destT, int destK);
    void cancelResample();
    void pollResample();                       // message thread: finishes a completed take
    int  resampleState() const { return recState.load(); }       // 0 idle, 1 waiting for the bar, 2 recording, 3 finishing
    float resampleProgress() const { return recTarget > 0 ? (float) recLen.load() / (float) recTarget : 0.0f; }
    int  resampleBars() const { return recBarsReq; }

    // ---- MIDI mapping (Starry Pad) ----
    struct PadMap { std::atomic<int> n { -1 }, sc { 1 }, row { 4 }; };
    struct MidiMap
    {
        PadMap pads[3];
        std::atomic<int> cc[3][4];
        std::atomic<int> tr[3];         // note n -> n, controller c -> 1000 + c, unset -> -1
        MidiMap()
        {
            for (auto& a : cc) for (auto& b : a) b = -1;
            for (auto& t : tr) t = -1;
        }
    };
    enum LearnKind { LearnNone = 0, LearnPads, LearnControls, LearnTransport };

    MidiMap midiMap;
    void startLearn (int kind, int bank, bool chain = false);
    void cancelLearn();
    void pollLearn();                       // call regularly from the message thread
    void clearBank (int bank);
    int  learnKindUI() const { return learnKindMsg; }
    void refreshMidiInputs();               // standalone only: opens every MIDI input
    juce::StringArray midiInputNames() const;
    juce::String describeMapping (int bank) const;
    static const char* controlName (int bank, int k);
    juce::String learnPrompt;               // message thread only
    juce::int64 uniqueBytes (int skipT = -1, int skipK = -1, const SampleData* extra = nullptr) const;

    std::atomic<int> activeTrack { 0 }, viewBank { 0 };
    std::atomic<int> lastMsg { 0 }, pkInfo { 0 };
    std::atomic<juce::uint32> lastMsgSeq { 0 }, pkInfoSeq { 0 };

    Track tracks[kTracks];
    FxBus buses[kBuses + 1];                  // 0..3 = send buses, [kBuses] = the two master inserts (not a send bus)
    // master section (stage 4d): EQ, compressor, limiter; values in real units, defaults from fx::masterDefs()
    std::atomic<float> mst[fx::kMasterParams];
    std::atomic<float> mstGrComp { 0.0f }, mstGrLim { 0.0f };       // gain reduction in dB (<= 0) for the UI
    void setFxType (int bus, int slot, int type);     // resets that slot to the effect's defaults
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


    // Zero-delay-feedback (TPT) state-variable filter: stays stable while the cutoff is modulated.
    struct Svf
    {
        float ic1[2] = { 0, 0 }, ic2[2] = { 0, 0 };
        float a1 = 0, a2 = 0, a3 = 0, k = 1;
        void reset() { ic1[0] = ic1[1] = ic2[0] = ic2[1] = 0.0f; }
        void setup (float fc, float q, double sr)
        {
            const float g = std::tan (juce::MathConstants<float>::pi * juce::jmin (fc, (float) (0.45 * sr)) / (float) sr);
            k = 1.0f / q;
            a1 = 1.0f / (1.0f + g * (g + k));
            a2 = g * a1;
            a3 = g * a2;
        }
        inline float process (int ch, float x, int type)
        {
            const float v3 = x - ic2[ch];
            const float v1 = a1 * ic1[ch] + a2 * v3;
            const float v2 = ic2[ch] + a2 * ic1[ch] + a3 * v3;
            ic1[ch] = 2.0f * v1 - ic1[ch];
            ic2[ch] = 2.0f * v2 - ic2[ch];
            return type == 0 ? v2 : type == 1 ? x - k * v1 - v2 : k * v1;
        }
    };

    // A triggered slice of a sample (steps mode). Several can overlap.
    struct Shot
    {
        bool active = false;
        const SampleData* d = nullptr;
        const Scene* sc = nullptr;
        unsigned gen = 0;
        double pos = 0.0, from = 0.0, span = 0.0, rate = 1.0, relElapsed = 0.0;
        bool rev = false;
        float relSamples = 1.0f;
        int delay = 0;
        Env env;
        EnvP ep;
    };

    struct Voice
    {
        bool active = false, stopping = false, useStretch = false, stepsOn = false;
        double pos = 0.0, inPosD = 0.0;
        juce::int64 inPosI = 0;
        float lastVol = 0.0f, lastTranspose = 0.0f, fd = 1.0f;
        float cutSm = 1.0f, fenvLevel = 0.0f, scGain = 1.0f;
        float sendLast[kBuses] = { 0, 0, 0, 0 };
        float panGL = 1.0f, panGR = 1.0f;       // current pan gains (ramped per chunk)
        bool lfoOn = false;                      // stage 4c LFO state (audio thread)
        double lfoPh = 0.0, lfoInc = 0.0, lfoAdv = 0.0;
        float lfoAmt = 0.0f, lfoSemi = 0.0f, lfoEnd = 0.0f, rndA = 0.0f, rndB = 0.0f;
        int lfoCycle = -1;
        unsigned lfoRng = 2463534242u;
        bool scOpen = false, reversed = false;
        int scSince = 1000000;
        std::vector<float> rs0, rs1;            // reversed pre-roll for time-stretch
        int startBar = 0, stepBar0 = 0;
        const Scene* scene = nullptr;
        unsigned gen = 0;
        Env env;
        Svf flt;
        Shot shots[8];
        juce::AudioBuffer<float> inBuf;
        signalsmith::stretch::SignalsmithStretch<float> stretch;
    };

    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    void onBar (double barLen);
    void startVoice (Voice& v, const Track& tr, const Scene& sc, double barLen);
    void spawnShot (Voice& v, const Scene& sc, const SampleData& d, int slice, int delay);
    void renderShot (Shot& s, float* b0, float* b1, int n);
    void applyFilter (Voice& v, const Scene& sc, float* b0, float* b1, int n);
    void lfoPrepare (Voice& v, const Scene& sc, int n, double barLen);
    static EnvP makeEnvP (const Scene& sc, double sr);
    bool wantsStretch (Voice& v, const Track& tr, const Scene& sc, const SampleData& d, double barLen);
    static bool effLoop (const Track& tr, const Scene& sc);
    void pickSceneImpl (int t, int k);
    void renderChunk (float* L, float* R, int n, double barLen);
    void renderResample (Voice& v, const SampleData& d, const Scene& sc, bool loop, float* o0, float* o1, int n,
                         double barLen, bool& finished);
    void renderStretch (Voice& v, const SampleData& d, const Scene& sc, float* o0, float* o1, int n,
                        double barLen);
    void applyLoaded (int t, int k, std::shared_ptr<SampleData> sd, const juce::String& err,
                      const juce::File& file, bool guessBars);

    juce::CriticalSection dataLock;
    Voice voices[kTracks];
    juce::AudioBuffer<float> trackBuf, voiceBuf, trkOut, busBuf, fxTmp;

    struct BusState
    {
        fx::Instance inst[2];
        int lastType[2] = { 0, 0 }, quiet[2] = { 0, 0 };
        bool idle[2] = { true, true };
        float limGain = 1.0f, limEnv = 0.0f, retLast = 0.8f, scGain = 1.0f;
        bool scOpen = false;
        int scSince = 1000000;
    };
    BusState busState[kBuses + 1];
    float insMix[2] = { 0.0f, 0.0f };
    double blockBeat0 = 0.0;
    void renderInserts (float* L, float* R, int total);
    static void runFx (fx::Instance&, int type, const float* i0, const float* i1, float* w0, float* w1, int n, int mode, const float* pv, double beat0, double bpm);
    void renderBuses (float* L, float* R, int n, const float* keyPk);
    juce::SmoothedValue<float> masterGain;
    fx::MasterChain masterChain;
    std::vector<float> masterTmp;

    // resample recorder (stage 5a). Buffers are swapped in under dataLock while idle; the audio thread only writes in state 2.
    std::atomic<int> recState { 0 }, recLen { 0 };
    std::vector<float> recBuf[2];
    int recTarget = 0, recSkip = 0, recBarsReq = 0, recDestT = -1, recDestK = -1;
    int barStarts[16] = {}, nBarStarts = 0;

    double hostRate = 44100.0;
    double clockPos = 0.0, fxFreeBeat = 0.0;
    int barCount = 0;
    bool needBar = false, wasRunning = false;
    std::atomic<bool> running { false };

    std::atomic<float>* bpmParam = nullptr;
    std::atomic<bool> hostSynced { false };          // true while the host is giving us tempo and transport
    std::atomic<float> effBpm { 96.0f };             // tempo actually in use: host tempo when synced, else the BPM parameter
    std::atomic<float>* masterParam = nullptr;
    std::atomic<float>* fadeParam = nullptr;
    std::atomic<float>* hitNowParam = nullptr;
    Scene clip;
    bool clipValid = false;

    // ---- MIDI internals ----
    void handleMidi (const juce::MidiMessage& m, juce::int64 t);
    void padHit (int note);
    void padAct (int bank, int row, int col);
    void ccIn (int cc, int value);
    void transportAction (int k);
    bool getNorm (int t, int bank, int k, float& out);
    void setNorm (int t, int bank, int k, float x);
    bool isDuplicate (juce::uint32 key, juce::int64 t);
    void learnFeed (int v);
    void learnFinish();

    struct MidiCb : public juce::MidiInputCallback
    {
        explicit MidiCb (X4Processor& o) : owner (o) {}
        void handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage& m) override
        {
            owner.midiCollector.addMessageToQueue (m);
        }
        X4Processor& owner;
    };
    juce::MidiMessageCollector midiCollector;
    MidiCb midiCb { *this };
    std::vector<std::unique_ptr<juce::MidiInput>> midiIns;
    juce::MidiBuffer devMidi;

    struct PK { bool init = false, c = false; float last = 0.0f, app = 0.0f; };
    PK pk[3][4][kTracks];
    int pkTrack = -1;
    struct Recent { juce::uint32 key = 0; juce::int64 t = -1000000; };
    Recent recent[8];
    int recentPos = 0;
    juce::int64 absSamples = 0;

    std::atomic<int> learnKind { 0 };
    juce::AbstractFifo learnFifo { 64 };
    int learnBuf[64] = {};
    int learnKindMsg = 0, learnBank = 0, learnCount = 0, learnTmp[4] = {};
    bool learnChain = false;

    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
    std::atomic<int> pendingLoads { 0 };
    std::atomic<bool> loggedFirstBlock { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (X4Processor)
};
