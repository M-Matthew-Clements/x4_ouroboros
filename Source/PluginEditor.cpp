#include "PluginEditor.h"

static const int kBarOptions[5] = { 1, 2, 4, 8, 16 };

X4LookAndFeel::X4LookAndFeel()
{
    setColourScheme (LookAndFeel_V4::getMidnightColourScheme());
    setColour (juce::ResizableWindow::backgroundColourId, bg);
    setColour (juce::Slider::thumbColourId, accent);
    setColour (juce::Slider::trackColourId, accent.withAlpha (0.55f));
    setColour (juce::ToggleButton::tickColourId, accent);
    setColour (juce::TextButton::buttonOnColourId, accent);
    setColour (juce::TextButton::textColourOnId, juce::Colours::black);
    setColour (juce::TextButton::buttonColourId, juce::Colour (0xff2c323a));
}

void MemMeter::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (juce::Colour (0xff2c323a));
    g.fillRoundedRectangle (r, 4.0f);
    const float frac = (float) juce::jlimit (0.0, 1.0, used / budget);
    g.setColour (frac > 0.9f ? juce::Colours::red : frac > 0.7f ? juce::Colours::gold : X4LookAndFeel::accent);
    g.fillRoundedRectangle (r.withWidth (r.getWidth() * frac), 4.0f);
    g.setColour (juce::Colours::white);
    g.setFont (juce::FontOptions (14.0f));
    g.drawText ("Samples " + juce::String ((int) used) + " / " + juce::String ((int) budget) + " MB",
                getLocalBounds(), juce::Justification::centred);
}

// ------------------------------------------------------------------ TrackStrip

TrackStrip::TrackStrip (X4Processor& p, int idx) : proc (p), t (idx)
{
    defaultBtn = juce::Colour (0xff2c323a);

    title.setText ("TRACK " + juce::String (t + 1), juce::dontSendNotification);
    title.setFont (juce::FontOptions (16.0f, juce::Font::bold));
    addMouseListener (this, true);
    addAndMakeVisible (title);

    for (auto* c : std::initializer_list<juce::Component*> { &longBtn, &loopBtn, &muteBtn, &loadBtn, &clearBtn, &playBtn,
                                                              &stretchBox, &barsBox, &pitch, &vol, &pitchLabel, &volLabel })
        addAndMakeVisible (*c);
    for (auto& s : scene)
        addAndMakeVisible (s);

    pitchLabel.setText ("Pitch", juce::dontSendNotification);
    volLabel.setText ("Vol", juce::dontSendNotification);

    stretchBox.addItem ("Stretch: Off", 1);
    stretchBox.addItem ("Varispeed", 2);
    stretchBox.addItem ("Time-stretch", 3);
    for (int i = 0; i < 5; ++i)
        barsBox.addItem (juce::String (kBarOptions[i]) + (kBarOptions[i] == 1 ? " bar" : " bars"), i + 1);

    pitch.setSliderStyle (juce::Slider::LinearHorizontal);
    pitch.setRange (-24.0, 24.0, 1.0);
    pitch.setDoubleClickReturnValue (true, 0.0);
    pitch.setTextBoxStyle (juce::Slider::TextBoxRight, false, 56, 26);
    pitch.setTextValueSuffix (" st");
    vol.setSliderStyle (juce::Slider::LinearHorizontal);
    vol.setRange (0.0, 1.2, 0.01);
    vol.setDoubleClickReturnValue (true, 0.8);
    vol.setTextBoxStyle (juce::Slider::TextBoxRight, false, 48, 26);

    for (int k = 0; k < kScenes; ++k)
    {
        scene[k].onClick = [this, k] { proc.pickScene (t, k); };
    }

    playBtn.setClickingTogglesState (false);
    playBtn.onClick = [this] { proc.toggleArm (t); };
    longBtn.onClick = [this] { proc.tracks[t].longTrack = longBtn.getToggleState(); };
    muteBtn.onClick = [this] { proc.tracks[t].mute = muteBtn.getToggleState(); };
    vol.onValueChange = [this] { proc.tracks[t].volume = (float) vol.getValue(); };

    loopBtn.onClick = [this]
    {
        proc.tracks[t].forceMode = 0;
        proc.tracks[t].scenes[proc.targetScene (t)].loop = loopBtn.getToggleState();
    };
    stretchBox.onChange = [this] { proc.tracks[t].scenes[proc.targetScene (t)].stretch = stretchBox.getSelectedId() - 1; };
    barsBox.onChange = [this]
    {
        const int id = barsBox.getSelectedId();
        if (id >= 1 && id <= 5)
            proc.tracks[t].scenes[proc.targetScene (t)].bars = kBarOptions[id - 1];
    };
    pitch.onValueChange = [this] { proc.tracks[t].scenes[proc.targetScene (t)].pitch = (float) pitch.getValue(); };

    clearBtn.onClick = [this] { proc.clearScene (t, proc.targetScene (t)); };
    loadBtn.onClick = [this]
    {
        const int k = proc.targetScene (t);
        chooser = std::make_unique<juce::FileChooser> ("Load into track " + juce::String (t + 1) + ", scene "
                                                           + juce::String (k + 1),
                                                       juce::File(), "*.wav;*.aif;*.aiff;*.flac");
        juce::Component::SafePointer<TrackStrip> safe (this);
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [safe, k] (const juce::FileChooser& fc)
                              {
                                  const auto f = fc.getResult();
                                  if (safe != nullptr && f != juce::File())
                                      safe->proc.loadSceneAsync (safe->t, k, f);
                              });
    };
}

void TrackStrip::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat().reduced (2.0f);
    g.setColour (X4LookAndFeel::card);
    g.fillRoundedRectangle (r, 8.0f);
    if (isActive)
    {
        g.setColour (X4LookAndFeel::accent.withAlpha (0.8f));
        g.drawRoundedRectangle (r, 8.0f, 2.0f);
    }
    auto bar = r.reduced (12.0f, 0.0f).removeFromBottom (10.0f).reduced (0, 3);
    g.setColour (juce::Colour (0xff2c323a));
    g.fillRoundedRectangle (bar, 2.0f);
    g.setColour (X4LookAndFeel::accent);
    g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * prog), 2.0f);
}

void TrackStrip::resized()
{
    auto r = getLocalBounds().reduced (10, 8);
    r.removeFromBottom (10);
    auto top = r.removeFromTop (r.getHeight() / 2).reduced (0, 2);
    auto bot = r.reduced (0, 2);

    title.setBounds (top.removeFromLeft (92));
    longBtn.setBounds (top.removeFromLeft (78));
    clearBtn.setBounds (top.removeFromRight (70));
    top.removeFromRight (6);
    loadBtn.setBounds (top.removeFromRight (70));
    top.removeFromRight (10);
    const int w = top.getWidth() / kScenes;
    for (int k = 0; k < kScenes; ++k)
        scene[k].setBounds (top.removeFromLeft (w).reduced (3, 0));

    playBtn.setBounds (bot.removeFromLeft (110));
    bot.removeFromLeft (8);
    loopBtn.setBounds (bot.removeFromLeft (70));
    stretchBox.setBounds (bot.removeFromLeft (150).reduced (0, 2));
    bot.removeFromLeft (6);
    barsBox.setBounds (bot.removeFromLeft (100).reduced (0, 2));
    bot.removeFromLeft (10);
    muteBtn.setBounds (bot.removeFromRight (70));
    const int half = bot.getWidth() / 2;
    auto pa = bot.removeFromLeft (half);
    pitchLabel.setBounds (pa.removeFromLeft (44));
    pitch.setBounds (pa);
    volLabel.setBounds (bot.removeFromLeft (34));
    vol.setBounds (bot);
}

void TrackStrip::refresh()
{
    auto& tr = proc.tracks[t];
    const int cur = tr.cur.load(), pend = tr.pend.load();
    const int target = proc.targetScene (t);
    auto& sc = tr.scenes[target];

    for (int k = 0; k < kScenes; ++k)
    {
        auto& s = tr.scenes[k];
        const juce::String txt = "S" + juce::String (k + 1) + "  " + (s.name.isEmpty() ? juce::String ("empty") : s.name);
        if (scene[k].getButtonText() != txt)
            scene[k].setButtonText (txt);
        scene[k].setToggleState (k == cur, juce::dontSendNotification);
        scene[k].setColour (juce::TextButton::buttonColourId,
                            k == pend ? juce::Colour (0xff8a5a1e) : defaultBtn);
        scene[k].setColour (juce::TextButton::textColourOffId,
                            s.name.isEmpty() ? juce::Colours::grey : juce::Colours::white);
    }

    isActive = proc.activeTrack.load() == t;
    const int fm = tr.forceMode.load();
    const juce::String flags = juce::String (fm == 1 ? "HIT" : fm == 2 ? "LOOP" : "")
                               + (tr.fadeTarget.load() < 0.5f ? (fm ? " / FADED" : "FADED") : "");
    const juce::String ttl = "TRACK " + juce::String (t + 1) + (flags.isEmpty() ? "" : "\n" + flags);
    if (title.getText() != ttl)
        title.setText (ttl, juce::dontSendNotification);

    const bool armed = tr.armed.load(), playing = tr.playing.load();
    playBtn.setButtonText (armed ? (playing ? "PLAYING" : "WAITING") : "PLAY");
    playBtn.setToggleState (armed, juce::dontSendNotification);

    auto setToggle = [] (juce::ToggleButton& b, bool v)
    {
        if (b.getToggleState() != v)
            b.setToggleState (v, juce::dontSendNotification);
    };
    setToggle (longBtn, tr.longTrack.load());
    setToggle (muteBtn, tr.mute.load());
    setToggle (loopBtn, sc.loop.load());

    if (stretchBox.getSelectedId() != sc.stretch.load() + 1)
        stretchBox.setSelectedId (sc.stretch.load() + 1, juce::dontSendNotification);
    for (int i = 0; i < 5; ++i)
        if (kBarOptions[i] == sc.bars.load() && barsBox.getSelectedId() != i + 1)
            barsBox.setSelectedId (i + 1, juce::dontSendNotification);
    const bool looping = sc.loop.load();
    stretchBox.setEnabled (looping);
    barsBox.setEnabled (looping && sc.stretch.load() != StretchOff);

    if ((float) pitch.getValue() != sc.pitch.load())
        pitch.setValue (sc.pitch.load(), juce::dontSendNotification);
    if ((float) vol.getValue() != tr.volume.load())
        vol.setValue (tr.volume.load(), juce::dontSendNotification);

    prog = tr.progress.load();
    repaint();
}

// ------------------------------------------------------------------ MidiPanel

static const char* kBankInfo[3] = { "Bank 1: select tracks and scenes",
                                    "Bank 2: select + hit (play once / stop)",
                                    "Bank 3: select + loop (play / stop)" };

MidiPanel::MidiPanel (X4Processor& p) : proc (p)
{
    title.setText ("MIDI  -  Starry Pad", juce::dontSendNotification);
    title.setFont (juce::FontOptions (20.0f, juce::Font::bold));
    addAndMakeVisible (title);
    for (auto* l : { &bankInfo, &prompt, &mapInfo, &monitor, &pickup, &inputs, &fadeLabel })
    {
        l->setColour (juce::Label::textColourId, juce::Colours::lightgrey);
        addAndMakeVisible (*l);
    }
    prompt.setFont (juce::FontOptions (20.0f, juce::Font::bold));
    prompt.setColour (juce::Label::textColourId, X4LookAndFeel::accent);
    mapInfo.setFont (juce::FontOptions (15.0f));
    mapInfo.setMinimumHorizontalScale (1.0f);
    pickup.setColour (juce::Label::textColourId, juce::Colours::gold);
    fadeLabel.setText ("Fade time", juce::dontSendNotification);

    for (int i = 0; i < 3; ++i)
    {
        bank[i].setButtonText ("Bank " + juce::String (i + 1));
        bank[i].setClickingTogglesState (false);
        bank[i].onClick = [this, i] { selBank = i; refresh(); };
        addAndMakeVisible (bank[i]);
    }
    for (auto* b : { &learnPads, &learnCtl, &learnAll, &learnTr, &clearBtn, &cancelBtn, &rescan, &closeBtn })
        addAndMakeVisible (*b);

    learnPads.onClick = [this] { proc.startLearn (X4Processor::LearnPads, selBank); };
    learnCtl.onClick = [this] { proc.startLearn (X4Processor::LearnControls, selBank); };
    learnAll.onClick = [this] { proc.startLearn (X4Processor::LearnPads, selBank, true); };
    learnTr.onClick = [this] { proc.startLearn (X4Processor::LearnTransport, selBank); };
    clearBtn.onClick = [this] { proc.clearBank (selBank); };
    cancelBtn.onClick = [this] { proc.cancelLearn(); };
    rescan.onClick = [this] { proc.refreshMidiInputs(); };
    closeBtn.onClick = [this] { if (onClose) onClose(); };

    fadeTime.setSliderStyle (juce::Slider::LinearHorizontal);
    fadeTime.setTextBoxStyle (juce::Slider::TextBoxRight, false, 60, 26);
    fadeTime.setTextValueSuffix (" s");
    addAndMakeVisible (fadeTime);
    fadeAtt = std::make_unique<SliderAtt> (proc.apvts, "fadetime", fadeTime);
}

void MidiPanel::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat().reduced (2.0f);
    g.setColour (juce::Colour (0xf2181b1f));
    g.fillRoundedRectangle (r, 10.0f);
    g.setColour (X4LookAndFeel::accent);
    g.drawRoundedRectangle (r, 10.0f, 2.0f);
}

void MidiPanel::resized()
{
    auto r = getLocalBounds().reduced (18, 14);
    auto row = r.removeFromTop (40);
    closeBtn.setBounds (row.removeFromRight (100));
    title.setBounds (row);

    r.removeFromTop (6);
    row = r.removeFromTop (46);
    for (int i = 0; i < 3; ++i)
        bank[i].setBounds (row.removeFromLeft (120).reduced (0, 2).withTrimmedRight (6));
    bankInfo.setBounds (row.reduced (10, 0));

    r.removeFromTop (6);
    row = r.removeFromTop (46);
    const int w = row.getWidth() / 5;
    learnPads.setBounds (row.removeFromLeft (w).reduced (3, 2));
    learnCtl.setBounds (row.removeFromLeft (w).reduced (3, 2));
    learnAll.setBounds (row.removeFromLeft (w).reduced (3, 2));
    learnTr.setBounds (row.removeFromLeft (w).reduced (3, 2));
    auto last = row;
    clearBtn.setBounds (last.removeFromLeft (last.getWidth() / 2).reduced (3, 2));
    cancelBtn.setBounds (last.reduced (3, 2));

    r.removeFromTop (8);
    prompt.setBounds (r.removeFromTop (34));
    mapInfo.setBounds (r.removeFromTop (70));
    r.removeFromTop (4);
    monitor.setBounds (r.removeFromTop (26));
    pickup.setBounds (r.removeFromTop (26));
    r.removeFromTop (6);
    row = r.removeFromTop (40);
    rescan.setBounds (row.removeFromRight (130).reduced (0, 2));
    inputs.setBounds (row);
    row = r.removeFromTop (40);
    fadeLabel.setBounds (row.removeFromLeft (90));
    fadeTime.setBounds (row.removeFromLeft (360));
}

void MidiPanel::shown()
{
    proc.refreshMidiInputs();
    refresh();
}

void MidiPanel::refresh()
{
    for (int i = 0; i < 3; ++i)
    {
        bank[i].setToggleState (i == selBank, juce::dontSendNotification);
        bank[i].setColour (juce::TextButton::buttonColourId,
                           proc.viewBank.load() == i ? juce::Colour (0xff3a4a3a) : juce::Colour (0xff2c323a));
    }
    bankInfo.setText (kBankInfo[selBank], juce::dontSendNotification);
    prompt.setText (proc.learnPrompt, juce::dontSendNotification);
    mapInfo.setText (proc.describeMapping (selBank), juce::dontSendNotification);

    const bool learning = proc.learnKindUI() != 0;
    cancelBtn.setEnabled (learning);
    for (auto* b : { &learnPads, &learnCtl, &learnAll, &learnTr, &clearBtn })
        b->setEnabled (! learning);

    if (proc.lastMsgSeq.load() != seenMsg)
    {
        seenMsg = proc.lastMsgSeq.load();
        const int m = proc.lastMsg.load();
        const int st = (m >> 16) & 0xF0, d1 = (m >> 8) & 0x7F, d2 = m & 0x7F;
        lastMon = st == 0xB0 ? "CC " + juce::String (d1) + " = " + juce::String (d2)
                : st == 0x90 ? "Note on " + juce::String (d1) + "  velocity " + juce::String (d2)
                             : "Note off " + juce::String (d1);
    }
    monitor.setText ("Last MIDI message: " + (lastMon.isEmpty() ? juce::String ("none yet") : lastMon),
                     juce::dontSendNotification);

    if (proc.pkInfoSeq.load() != seenPk)
    {
        seenPk = proc.pkInfoSeq.load();
        pkStamp = juce::Time::getApproximateMillisecondCounter();
    }
    const int pk = proc.pkInfo.load();
    if (pk != 0 && juce::Time::getApproximateMillisecondCounter() - pkStamp < 2500)
    {
        const int q = (pk >> 24) & 3, k = (pk >> 20) & 15, x = (pk >> 10) & 1023, cur = pk & 1023;
        pickup.setText (juce::String (X4Processor::controlName (q, k)) + " is at " + juce::String (x)
                            + "% but the setting is " + juce::String (cur) + "%. Move it to " + juce::String (cur)
                            + "% to take over.",
                        juce::dontSendNotification);
    }
    else
        pickup.setText ({}, juce::dontSendNotification);

    const auto names = proc.midiInputNames();
    inputs.setText (names.isEmpty() ? "MIDI inputs: none found (plug in the controller, then Rescan)"
                                    : "MIDI inputs: " + names.joinIntoString (", "),
                    juce::dontSendNotification);
}

// ------------------------------------------------------------------ Editor

X4Editor::X4Editor (X4Processor& p) : AudioProcessorEditor (&p), proc (p), midiPanel (p)
{
    setLookAndFeel (&laf);

    addAndMakeVisible (transportBtn);
    addAndMakeVisible (bpm);
    addAndMakeVisible (master);
    addAndMakeVisible (bpmLabel);
    addAndMakeVisible (masterLabel);
    addAndMakeVisible (cpuLabel);
    addAndMakeVisible (statusLabel);
    addAndMakeVisible (mem);
    addAndMakeVisible (midiBtn);

    for (int i = 0; i < kTracks; ++i)
    {
        strips[i] = std::make_unique<TrackStrip> (proc, i);
        addAndMakeVisible (*strips[i]);
    }

    bpmLabel.setText ("BPM", juce::dontSendNotification);
    masterLabel.setText ("Master", juce::dontSendNotification);
    statusLabel.setColour (juce::Label::textColourId, juce::Colours::lightgrey);
    cpuLabel.setJustificationType (juce::Justification::centredRight);

    bpm.setSliderStyle (juce::Slider::LinearHorizontal);
    bpm.setTextBoxStyle (juce::Slider::TextBoxRight, false, 56, 28);
    master.setSliderStyle (juce::Slider::LinearHorizontal);
    master.setTextBoxStyle (juce::Slider::TextBoxRight, false, 64, 28);
    master.setTextValueSuffix (" dB");
    bpmAtt = std::make_unique<SliderAtt> (proc.apvts, "bpm", bpm);
    masterAtt = std::make_unique<SliderAtt> (proc.apvts, "master", master);

    addChildComponent (midiPanel);
    midiPanel.onClose = [this] { midiPanel.setVisible (false); midiBtn.setToggleState (false, juce::dontSendNotification); };
    midiBtn.onClick = [this]
    {
        const bool show = ! midiPanel.isVisible();
        midiPanel.setVisible (show);
        midiBtn.setToggleState (show, juce::dontSendNotification);
        if (show)
        {
            midiPanel.toFront (false);
            midiPanel.shown();
        }
    };
    proc.refreshMidiInputs();

    transportBtn.setClickingTogglesState (false);
    transportBtn.onClick = [this] { proc.setRunning (! proc.isRunning()); };

    // Size last: this triggers resized(), which needs every child to exist.
    setResizable (true, true);
    setResizeLimits (860, 620, 1600, 1000);
    setSize (1060, 700);

    startTimerHz (30);
}

X4Editor::~X4Editor()
{
    stopTimer();
    setLookAndFeel (nullptr);
}

void X4Editor::paint (juce::Graphics& g)
{
    g.fillAll (X4LookAndFeel::bg);
    g.setColour (X4LookAndFeel::accent);
    g.fillRect (0, 0, getWidth(), 4);

    // beat lights
    for (int i = 0; i < 4; ++i)
    {
        auto c = juce::Rectangle<float> (300.0f + (float) i * 22.0f, 24.0f, 14.0f, 14.0f);
        g.setColour (i == beat ? X4LookAndFeel::accent : juce::Colour (0xff2c323a));
        g.fillEllipse (c);
    }
    g.setColour (juce::Colours::white);
    g.setFont (juce::FontOptions (22.0f, juce::Font::bold));
    g.drawText ("X4 OUROBOROS", 16, 14, 220, 34, juce::Justification::left);
}

void X4Editor::resized()
{
    if (strips[kTracks - 1] == nullptr)
        return;
    auto r = getLocalBounds().reduced (10, 8);
    r.removeFromTop (4);

    auto top = r.removeFromTop (46);
    top.removeFromLeft (390);
    transportBtn.setBounds (top.removeFromLeft (110));
    top.removeFromLeft (14);
    bpmLabel.setBounds (top.removeFromLeft (38));
    bpm.setBounds (top.removeFromLeft (210));
    top.removeFromLeft (14);
    masterLabel.setBounds (top.removeFromLeft (56));
    master.setBounds (top.removeFromLeft (190));

    auto second = r.removeFromTop (30);
    second.removeFromLeft (6);
    mem.setBounds (second.removeFromLeft (320).reduced (0, 2));
    cpuLabel.setBounds (second.removeFromRight (140));
    midiBtn.setBounds (second.removeFromRight (90).reduced (0, 1));
    statusLabel.setBounds (second.reduced (10, 0));

    r.removeFromTop (4);
    auto status = r;
    midiPanel.setBounds (r);
    const int h = status.getHeight() / kTracks;
    for (int i = 0; i < kTracks; ++i)
        strips[i]->setBounds (status.removeFromTop (h));
}

void X4Editor::timerCallback()
{
    proc.pollLearn();
    if (midiPanel.isVisible())
        midiPanel.refresh();
    for (auto& s : strips)
        s->refresh();

    const bool run = proc.isRunning();
    transportBtn.setButtonText (run ? "STOP" : "PLAY");
    transportBtn.setToggleState (run, juce::dontSendNotification);

    const int nb = run ? (int) (proc.barPhase.load() * 4.0f) : -1;
    if (nb != beat)
    {
        beat = nb;
        repaint (290, 18, 120, 26);
    }

    mem.set ((double) proc.bytesUsed.load() / 1048576.0, (double) X4Processor::totalBudgetBytes / 1048576.0);
    cpuLabel.setText ("CPU " + juce::String ((int) (proc.cpuLoad.load() * 100.0f)) + "%", juce::dontSendNotification);
    if (statusLabel.getText() != proc.statusMessage)
        statusLabel.setText (proc.statusMessage, juce::dontSendNotification);
}
