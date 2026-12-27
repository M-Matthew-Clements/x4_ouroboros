#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"
#include <map>

struct X4LookAndFeel : public juce::LookAndFeel_V4
{
    X4LookAndFeel();
    static inline const juce::Colour accent { 0xffff6a13 };
    static inline const juce::Colour card   { 0xff1f2328 };
    static inline const juce::Colour bg     { 0xff15171a };
    int getSliderThumbRadius (juce::Slider& s) override
    {
        return juce::jmax (8, juce::jmin (12, (s.isHorizontal() ? s.getHeight() : s.getWidth()) / 2 - 1));   // bigger grab handle for touch
    }
};

// Master inserts are built (see FxPage / X4Processor::renderInserts) but parked: set to true to show the INSERTS tab again.
static constexpr bool kShowInserts = false;

// A two-item combo box (Off / On, Off / Freeze ...) that behaves and looks like a toggle button: one tap flips it.
// Combos with more items behave as usual, so it can be used anywhere a ComboBox is.
class ToggleCombo : public juce::ComboBox
{
public:
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (getNumItems() == 2) { setSelectedId (getSelectedId() == 2 ? 1 : 2, juce::sendNotificationAsync); return; }
        juce::ComboBox::mouseDown (e);
    }
    void mouseUp (const juce::MouseEvent& e) override { if (getNumItems() != 2) juce::ComboBox::mouseUp (e); }
    bool keyPressed (const juce::KeyPress& k) override
    {
        if (getNumItems() == 2 && (k == juce::KeyPress::spaceKey || k == juce::KeyPress::returnKey))
        {
            setSelectedId (getSelectedId() == 2 ? 1 : 2, juce::sendNotificationAsync);
            return true;
        }
        return juce::ComboBox::keyPressed (k);
    }
    void paint (juce::Graphics& g) override
    {
        const bool two = getNumItems() == 2;
        if (two != hidingText)                                   // the combo's own text label is hidden while we draw the button text
        {
            hidingText = two;
            if (two) setColour (juce::ComboBox::textColourId, juce::Colours::transparentBlack);
            else     removeColour (juce::ComboBox::textColourId);
        }
        if (! two) { juce::ComboBox::paint (g); return; }
        const bool on = getSelectedId() == 2;
        auto r = getLocalBounds().toFloat().reduced (1.0f);
        g.setColour (on ? X4LookAndFeel::accent : juce::Colour (0xff2c323a));
        g.fillRoundedRectangle (r, 6.0f);
        g.setColour (on ? juce::Colours::transparentBlack : juce::Colour (0xff4a525c));
        g.drawRoundedRectangle (r, 6.0f, 1.0f);
        g.setColour (on ? juce::Colours::black : juce::Colour (0xffb8bec6));
        g.setFont (juce::FontOptions (14.0f, juce::Font::bold));
        g.drawText (getText(), getLocalBounds(), juce::Justification::centred);
    }
private:
    bool hidingText = false;
};

// Pushes engine values into combo boxes only when the engine value itself changed.
// (Setting a combo from a timer on every tick overwrote a selection the user had just made,
// because the user's change reaches the engine asynchronously.)
struct ComboSync
{
    std::map<juce::ComboBox*, int> seen;
    void set (juce::ComboBox& b, int id)
    {
        auto it = seen.find (&b);
        if (it != seen.end() && it->second == id)
            return;
        seen[&b] = id;
        if (b.getSelectedId() != id)
            b.setSelectedId (id, juce::dontSendNotification);
    }
    void forget (juce::ComboBox& b) { seen.erase (&b); }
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

    juce::Label title, volLabel, panLabel;
    juce::Slider pan;                    // pan of the scene being edited (stored per scene)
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
// Shape preview of the LFO of the scene being edited.
class LfoView : public juce::Component
{
public:
    explicit LfoView (X4Processor& p) : proc (p) {}
    void paint (juce::Graphics&) override;
private:
    X4Processor& proc;
};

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
    juce::TextButton trimBtn { "Trim" };
    void setPage (int p);
    struct ScRefs
    {
        std::atomic<int>& key; std::atomic<int>& mode;
        std::atomic<float>& th; std::atomic<float>& am; std::atomic<float>& at;
        std::atomic<float>& rl; std::atomic<float>& hd; std::atomic<float>& red;
    };
    ScRefs sc();                                  // sidechain settings of the track scene or of the chosen bus
    ComboSync comboSync;
    juce::ComboBox scTargetBox;
    Knob sendK[kBuses];
    juce::Label sendHint;
    LfoView lfoView;
    juce::ComboBox lTgtBox, lShapeBox, lSyncBox;
    Knob lRate, lDepth;
    juce::Label lfoHint;
    int scTarget = 0;
    juce::TextButton modeBtn[3], stepBtn[16], pageBtn[4];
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

// Full-size page for the four effect buses: two effect slots each, plus return and limiter.
class FxPage : public juce::Component
{
public:
    explicit FxPage (X4Processor&);
    void paint (juce::Graphics&) override;
    void resized() override;
    void refresh();

private:
    struct Knob { juce::Slider s; juce::Label l; };
    struct SlotUI
    {
        juce::Label title;
        juce::ComboBox type, mode;
        juce::TextButton preset { "Presets" };
        ToggleCombo sel[fx::kMaxParams];
        Knob mix, par[fx::kMaxParams];
        int shownType = -1, shownBus = -1;
    };
    void setupKnob (Knob&, const juce::String& name, double lo, double hi, std::function<void (float)>);
    void rebuild (int s);
    void presetMenu (int s);
    void layoutSlot (int s, juce::Rectangle<int> area);

    X4Processor& proc;
    int bus = 0;
    ComboSync comboSync;
    juce::TextButton busBtn[kBuses + 2];                 // buses A-D, INSERTS (index kBuses), MASTER (index kBuses + 1)
    juce::TextButton onBtn[2], hitBtn[2];                // master inserts: switch on / momentary hit
    Knob ret, lim;
    // master section widgets (shown when the MASTER tab is selected)
    Knob mk[fx::kMasterParams];
    ToggleCombo msel[fx::kMasterParams];
    juce::Label mTitle[3];
    ReductionMeter grComp, grLim;
    juce::Rectangle<int> masterArea[3];
    bool masterShown = false, insShown = false;
    void setMasterVisible (bool);
    void layoutMaster (juce::Rectangle<int> r);
    void refreshMaster();
    SlotUI ui[2];
    juce::Rectangle<int> slotArea[2];

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (FxPage)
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

    juce::TextButton transportBtn { "PLAY" }, midiBtn { "MIDI" }, tracksBtn { "TRACKS" }, fxBtn { "FX BUSES" };
    void showPage (int p);
    int pageShown = 0;
    FxPage fxPage;
    juce::Slider bpm, master;
    juce::Label bpmLabel, masterLabel, cpuLabel, statusLabel, hostLabel;
    juce::TextButton syncBtn { "HOST SYNC" };
    MemMeter mem;
    juce::TextButton projBtn { "PROJECT" };
    std::unique_ptr<juce::FileChooser> projChooser;
    juce::File projFile;
    juce::String shownProject;
    juce::uint32 lastAutosaveMs = 0;
    void projectMenu();
    // resample controls (stage 5a)
    juce::TextButton recBtn { "REC" };
    juce::ComboBox recBars, recDest;
    juce::Label recLabel, recInfo;
    ComboSync recSync;
    void recClicked();
    MidiPanel midiPanel;
    TrackEditor trackEditor;
    std::unique_ptr<TrackStrip> strips[kTracks];
    int beat = -1;

    using SliderAtt = juce::AudioProcessorValueTreeState::SliderAttachment;
    std::unique_ptr<SliderAtt> bpmAtt, masterAtt;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (X4Editor)
};
