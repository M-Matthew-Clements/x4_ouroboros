#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"

struct X4LookAndFeel : public juce::LookAndFeel_V4
{
    X4LookAndFeel();
    static inline const juce::Colour accent { 0xffff6a13 };
    static inline const juce::Colour card   { 0xff1f2328 };
    static inline const juce::Colour bg     { 0xff15171a };
};

class MemMeter : public juce::Component
{
public:
    void set (double usedMB, double budgetMB) { used = usedMB; budget = budgetMB; repaint(); }
    void paint (juce::Graphics&) override;
private:
    double used = 0, budget = 1;
};

// Compact performance strip: scenes, play, load, volume.
class TrackStrip : public juce::Component
{
public:
    TrackStrip (X4Processor&, int trackIndex);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override { proc.activeTrack = t; }
    void resized() override;
    void refresh();

private:
    X4Processor& proc;
    const int t;

    juce::Label title, volLabel;
    juce::ToggleButton longBtn { "LONG" }, muteBtn { "Mute" };
    juce::TextButton scene[kScenes], loadBtn { "Load" }, clearBtn { "Clear" }, copyBtn { "Copy" },
        pasteBtn { "Paste" }, playBtn { "PLAY" };
    juce::Slider vol;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::Colour defaultBtn;
    float prog = 0.0f;
    bool isActive = false, activeShown = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TrackStrip)
};

// Waveform of the scene being edited, with draggable region handles and a playhead.
class WaveformView : public juce::Component
{
public:
    explicit WaveformView (X4Processor& p) : proc (p) {}
    void setTrack (int t) { track = t; }
    void update();                             // repaints only when something visible changed
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;

private:
    void dragTo (const juce::MouseEvent&);
    X4Processor& proc;
    int track = 0, dragging = 0;
    juce::uint64 lastSig = 0;
};

// Shows how much the sidechain is currently reducing a track.
class ReductionMeter : public juce::Component
{
public:
    void set (float gain) { if (std::abs (gain - g) > 0.004f) { g = gain; repaint(); } }
    void paint (juce::Graphics&) override;
private:
    float g = 1.0f;
};

// ADSR curve of the scene being edited, plus a live level meter.
class EnvView : public juce::Component
{
public:
    explicit EnvView (X4Processor& p) : proc (p) {}
    void setTrack (int t) { track = t; }
    void update();
    void paint (juce::Graphics&) override;

private:
    X4Processor& proc;
    int track = 0;
    juce::uint64 lastSig = 0;
};

// Detail editor for the active track's current scene.
class TrackEditor : public juce::Component
{
public:
    explicit TrackEditor (X4Processor&);
    void paint (juce::Graphics&) override;
    void resized() override;
    void refresh();

private:
    struct Knob
    {
        juce::Slider s;
        juce::Label l;
    };
    Scene& S();
    int trk() const { return proc.activeTrack.load(); }
    void setupKnob (Knob&, const juce::String& name, double lo, double hi, double step, double skew,
                    std::function<void (float)> onChange);
    void setMode (int m);

    X4Processor& proc;
    WaveformView wave;
    EnvView envView;
    juce::Label title, regionLabel, fitLabel;
    void setPage (int p);
    struct ScRefs
    {
        std::atomic<int>& key; std::atomic<int>& mode;
        std::atomic<float>& th; std::atomic<float>& am; std::atomic<float>& at;
        std::atomic<float>& rl; std::atomic<float>& hd; std::atomic<float>& red;
    };
    ScRefs sc();                                  // sidechain settings of the track scene or of the chosen bus
    void rebuildFx();                             // reconfigure the parameter widgets for the selected effect
    juce::TextButton busBtn[kBuses], slotBtn[2];
    juce::ComboBox fxTypeBox, fxModeBox, scTargetBox, fxSel[10];
    Knob fxMix, fxRet, fxLim, sendK[kBuses], fxPar[10];
    int fxBus = 0, fxSlot = 0, scTarget = 0, fxShownType = -1, fxShownBus = -1, fxShownSlot = -1;
    juce::TextButton modeBtn[3], stepBtn[16], pageBtn[3];
    juce::ToggleButton revBtn { "Rev" };
    juce::ComboBox scKeyBox, scModeBox;
    ReductionMeter scMeter;
    juce::Label scHint, scMeterLabel;
    Knob scTh, scAm, scAt, scRl, scHd;
    int page = 0;
    juce::ComboBox stretchBox, barsBox, ftypeBox, slicesBox, ratioBox;
    juce::ToggleButton syncBtn { "Sync" };
    Knob pitch, atk, dec, sus, rel, cut, res, fenv, fdec;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TrackEditor)
};

class MidiPanel : public juce::Component
{
public:
    explicit MidiPanel (X4Processor&);
    void paint (juce::Graphics&) override;
    void resized() override;
    void refresh();                                   // called from the editor timer while visible
    void shown();
    std::function<void()> onClose;

private:
    X4Processor& proc;
    int selBank = 0;
    int tick = 0;
    juce::uint32 seenMsg = 0, seenPk = 0;
    juce::uint32 pkStamp = 0;

    juce::Label title, bankInfo, prompt, mapInfo, monitor, pickup, inputs, fadeLabel;
    juce::TextButton bank[3], learnPads { "Learn pads" }, learnCtl { "Learn sliders / knobs" },
        learnAll { "Map pads + sliders" }, learnTr { "Learn transport" }, clearBtn { "Clear bank" },
        cancelBtn { "Cancel" }, rescan { "Rescan MIDI" }, closeBtn { "Close" };
    juce::Slider fadeTime;
    juce::ToggleButton hitNowBtn { "Pad hits start instantly (otherwise on the next bar)" };
    using ButtonAtt = juce::AudioProcessorValueTreeState::ButtonAttachment;
    std::unique_ptr<ButtonAtt> hitNowAtt;
    using SliderAtt = juce::AudioProcessorValueTreeState::SliderAttachment;
    std::unique_ptr<SliderAtt> fadeAtt;
    juce::String lastMon;
};

class X4Editor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit X4Editor (X4Processor&);
    ~X4Editor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;

    X4Processor& proc;
    X4LookAndFeel laf;

    juce::TextButton transportBtn { "PLAY" }, midiBtn { "MIDI" };
    juce::Slider bpm, master;
    juce::Label bpmLabel, masterLabel, cpuLabel, statusLabel;
    MemMeter mem;
    MidiPanel midiPanel;
    TrackEditor trackEditor;
    std::unique_ptr<TrackStrip> strips[kTracks];
    int beat = -1;

    using SliderAtt = juce::AudioProcessorValueTreeState::SliderAttachment;
    std::unique_ptr<SliderAtt> bpmAtt, masterAtt;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (X4Editor)
};
