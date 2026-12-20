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

    juce::Label title;
    juce::ToggleButton longBtn { "LONG" }, loopBtn { "Loop" }, muteBtn { "Mute" };
    juce::TextButton scene[kScenes], loadBtn { "Load" }, clearBtn { "Clear" }, playBtn { "PLAY" };
    juce::ComboBox stretchBox, barsBox;
    juce::Slider pitch, vol;
    juce::Label pitchLabel, volLabel;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::Colour defaultBtn;
    float prog = 0.0f;
    bool isActive = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TrackStrip)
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
    std::unique_ptr<TrackStrip> strips[kTracks];
    int beat = -1;

    using SliderAtt = juce::AudioProcessorValueTreeState::SliderAttachment;
    std::unique_ptr<SliderAtt> bpmAtt, masterAtt;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (X4Editor)
};
