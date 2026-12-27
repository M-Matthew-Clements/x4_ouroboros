#include "PluginEditor.h"

static juce::String busName (int i) { return juce::String::charToString ((juce::juce_wchar) ('A' + i)); }

static juce::String fmtFx (const fx::ParamDef& d, double v)
{
    const juce::String u (d.unit);
    if (u == "Hz")  return v >= 1000.0 ? juce::String (v / 1000.0, v >= 10000.0 ? 1 : 2) + " kHz"
                                       : v >= 100.0 ? juce::String (juce::roundToInt (v)) + " Hz"
                                       : juce::String (v, v >= 10.0 ? 1 : 2) + " Hz";
    if (u == "st")  return (v > 0.005 ? "+" : "") + juce::String (v, 1) + " st";
    if (u == "x")   return juce::String (v, 2) + "x";
    if (u == "bit") return juce::String (v, 1) + " bit";
    if (u == "ms")  return (v < 10.0 ? juce::String (v, 1) : juce::String (juce::roundToInt (v))) + " ms";
    if (u == ":1")  return juce::String (v, 1) + ":1";
    if (u == "s")   return juce::String (v, 2) + " s";
    if (u == "dB")  return (v > 0 ? "+" : "") + juce::String (v, 1) + " dB";
    if (u == "%")   return juce::String (juce::roundToInt (v * 100.0)) + " %";
    return juce::String (v, 2);
}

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

    for (auto* c : std::initializer_list<juce::Component*> { &title, &longBtn, &muteBtn, &loadBtn, &clearBtn, &copyBtn, &pasteBtn,
                                                              &playBtn, &vol, &volLabel, &pan, &panLabel })
        addAndMakeVisible (*c);
    for (auto& s : scene)
        addAndMakeVisible (s);

    volLabel.setText ("Vol", juce::dontSendNotification);
    vol.setSliderStyle (juce::Slider::LinearHorizontal);
    vol.setRange (0.0, 1.2, 0.01);
    vol.setDoubleClickReturnValue (true, 0.8);
    vol.setTextBoxStyle (juce::Slider::TextBoxRight, false, 48, 26);

    panLabel.setText ("Pan", juce::dontSendNotification);
    pan.setSliderStyle (juce::Slider::LinearHorizontal);
    pan.setRange (-1.0, 1.0, 0.01);
    pan.setDoubleClickReturnValue (true, 0.0);
    pan.setTextBoxStyle (juce::Slider::TextBoxRight, false, 48, 26);
    pan.textFromValueFunction = [] (double v)
    {
        const int pc = juce::roundToInt (std::abs (v) * 100.0);
        return pc == 0 ? juce::String ("C") : juce::String (v < 0 ? "L" : "R") + juce::String (pc);
    };
    pan.valueFromTextFunction = [] (const juce::String& s)
    {
        const auto u = s.trim().toUpperCase();
        if (u.startsWithChar ('L')) return -u.substring (1).getDoubleValue() / 100.0;
        if (u.startsWithChar ('R')) return u.substring (1).getDoubleValue() / 100.0;
        return 0.0;
    };
    pan.updateText();
    pan.onValueChange = [this] { proc.tracks[t].scenes[proc.targetScene (t)].pan = (float) pan.getValue(); };

    for (int k = 0; k < kScenes; ++k)
        scene[k].onClick = [this, k] { proc.pickScene (t, k); };

    playBtn.setClickingTogglesState (false);
    playBtn.onClick = [this] { proc.toggleArm (t); };
    longBtn.onClick = [this] { proc.tracks[t].longTrack = longBtn.getToggleState(); };
    muteBtn.onClick = [this] { proc.tracks[t].mute = muteBtn.getToggleState(); };
    vol.onValueChange = [this] { proc.tracks[t].volume = (float) vol.getValue(); };

    clearBtn.onClick = [this] { proc.clearScene (t, proc.targetScene (t)); };
    copyBtn.onClick = [this] { proc.copyScene (t, proc.targetScene (t)); };
    pasteBtn.onClick = [this] { proc.pasteScene (t, proc.targetScene (t)); };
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
    auto bar = r.reduced (12.0f, 0.0f).removeFromBottom (9.0f).reduced (0, 3);
    g.setColour (juce::Colour (0xff2c323a));
    g.fillRoundedRectangle (bar, 2.0f);
    g.setColour (X4LookAndFeel::accent);
    g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * prog), 2.0f);
}

void TrackStrip::resized()
{
    auto r = getLocalBounds().reduced (10, 6);
    r.removeFromBottom (9);
    auto top = r.removeFromTop (r.getHeight() * 11 / 20).reduced (0, 1);
    auto bot = r.reduced (0, 1);

    title.setBounds (top.removeFromLeft (92));
    playBtn.setBounds (top.removeFromRight (104));
    top.removeFromRight (8);
    const int w = top.getWidth() / kScenes;
    for (int k = 0; k < kScenes; ++k)
        scene[k].setBounds (top.removeFromLeft (w).reduced (3, 0));

    loadBtn.setBounds (bot.removeFromLeft (62));
    bot.removeFromLeft (4);
    clearBtn.setBounds (bot.removeFromLeft (62));
    bot.removeFromLeft (4);
    copyBtn.setBounds (bot.removeFromLeft (58));
    bot.removeFromLeft (4);
    pasteBtn.setBounds (bot.removeFromLeft (58));
    bot.removeFromLeft (8);
    longBtn.setBounds (bot.removeFromLeft (72));
    muteBtn.setBounds (bot.removeFromLeft (72));
    bot.removeFromLeft (8);
    volLabel.setBounds (bot.removeFromLeft (34));
    const int volW = bot.getWidth() * 11 / 20;
    vol.setBounds (bot.removeFromLeft (volW));
    bot.removeFromLeft (10);
    panLabel.setBounds (bot.removeFromLeft (34));
    pan.setBounds (bot);
}

void TrackStrip::refresh()
{
    auto& tr = proc.tracks[t];
    const int cur = tr.cur.load(), pend = tr.pend.load();

    for (int k = 0; k < kScenes; ++k)
    {
        auto& s = tr.scenes[k];
        const juce::String txt = "S" + juce::String (k + 1) + "  " + (s.name.isEmpty() ? juce::String ("empty") : s.name);
        if (scene[k].getButtonText() != txt)
            scene[k].setButtonText (txt);
        scene[k].setToggleState (k == cur, juce::dontSendNotification);
        scene[k].setColour (juce::TextButton::buttonColourId, k == pend ? juce::Colour (0xff8a5a1e) : defaultBtn);
        scene[k].setColour (juce::TextButton::textColourOffId, s.name.isEmpty() ? juce::Colours::grey : juce::Colours::white);
    }

    pasteBtn.setEnabled (proc.clipboardFilled());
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
    if ((float) vol.getValue() != tr.volume.load())
        vol.setValue (tr.volume.load(), juce::dontSendNotification);
    {
        const float pv = tr.scenes[proc.targetScene (t)].pan.load();
        if (! pan.isMouseButtonDown() && std::abs ((float) pan.getValue() - pv) > 0.001f)
            pan.setValue (pv, juce::dontSendNotification);
    }

    const float np = tr.progress.load();
    const bool wasActive = activeShown;
    activeShown = isActive;
    if (std::abs (np - prog) > 0.002f || wasActive != isActive)
    {
        prog = np;
        repaint();
    }
}

// ------------------------------------------------------------------ WaveformView

void WaveformView::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (juce::Colour (0xff101214));
    g.fillRoundedRectangle (r, 6.0f);

    auto& tr = proc.tracks[track];
    auto& sc = tr.scenes[proc.targetScene (track)];
    const auto data = sc.data;                 // only the message thread replaces this
    if (data == nullptr || data->peaks.empty())
    {
        g.setColour (juce::Colours::grey);
        g.setFont (juce::FontOptions (15.0f));
        g.drawText ("No sample in this scene. Use Load on the track strip.", getLocalBounds(), juce::Justification::centred);
        return;
    }

    const int bins = (int) data->peaks.size() / 2;
    const float w = r.getWidth(), h = r.getHeight(), mid = h * 0.5f;
    const float s0 = sc.start.load(), s1 = sc.end.load();
    for (int x = 0; x < (int) w; ++x)
    {
        const int b0 = juce::jlimit (0, bins - 1, (int) ((juce::int64) x * bins / (int) w));
        const int b1 = juce::jlimit (b0 + 1, bins, (int) ((juce::int64) (x + 1) * bins / (int) w));
        float mn = 1.0f, mx = -1.0f;
        for (int b = b0; b < b1; ++b)
        {
            mn = juce::jmin (mn, data->peaks[(size_t) b * 2]);
            mx = juce::jmax (mx, data->peaks[(size_t) b * 2 + 1]);
        }
        const float fx = ((float) x + 0.5f) / w;
        g.setColour (fx >= s0 && fx <= s1 ? X4LookAndFeel::accent.withAlpha (0.85f) : juce::Colour (0xff4a525c));
        g.drawVerticalLine (x, mid - mx * mid * 0.95f, mid - mn * mid * 0.95f + 1.0f);
    }

    if (sc.mode.load() == 1 && sc.slices.load() > 1)
    {
        g.setColour (juce::Colours::white.withAlpha (0.35f));
        for (int k = 1; k < sc.slices.load(); ++k)
            g.drawVerticalLine ((int) ((s0 + (s1 - s0) * (float) k / (float) sc.slices.load()) * w), 0.0f, h);
    }

    g.setColour (X4LookAndFeel::accent);
    g.fillRect (s0 * w - 1.5f, 0.0f, 3.0f, h);
    g.fillRect (s1 * w - 1.5f, 0.0f, 3.0f, h);
    g.fillRect (s0 * w - 1.5f, 0.0f, 12.0f, 8.0f);
    g.fillRect (s1 * w - 10.5f, h - 8.0f, 12.0f, 8.0f);

    if (tr.playing.load() && sc.mode.load() == 0)
    {
        g.setColour (juce::Colours::white);
        g.fillRect (tr.progress.load() * w - 1.0f, 0.0f, 2.0f, h);
    }
}

void WaveformView::update()
{
    auto& tr = proc.tracks[track];
    const int k = proc.targetScene (track);
    auto& sc = tr.scenes[k];
    const bool pl = tr.playing.load() && sc.mode.load() == 0;
    juce::uint64 sig = (juce::uint64) track * 31u + (juce::uint64) k;
    auto mix = [&sig] (juce::uint64 v) { sig = sig * 1099511628211ull + v; };
    mix ((juce::uint64) (sc.start.load() * 10000.0f));
    mix ((juce::uint64) (sc.end.load() * 10000.0f));
    mix ((juce::uint64) sc.slices.load());
    mix ((juce::uint64) sc.mode.load());
    mix (sc.gen.load());
    mix ((juce::uint64) (sc.data != nullptr));
    mix (pl ? (juce::uint64) (tr.progress.load() * (float) juce::jmax (1, getWidth())) + 1u : 0u);
    if (sig != lastSig)
    {
        lastSig = sig;
        repaint();
    }
}

void WaveformView::dragTo (const juce::MouseEvent& e)
{
    auto& sc = proc.tracks[track].scenes[proc.targetScene (track)];
    const float f = juce::jlimit (0.0f, 1.0f, (float) e.x / (float) juce::jmax (1, getWidth()));
    if (dragging == 1)
        sc.start = juce::jmin (f, sc.end.load() - 0.01f);
    else if (dragging == 2)
        sc.end = juce::jmax (f, sc.start.load() + 0.01f);
    repaint();
}

void WaveformView::mouseDown (const juce::MouseEvent& e)
{
    auto& sc = proc.tracks[track].scenes[proc.targetScene (track)];
    const float f = (float) e.x / (float) juce::jmax (1, getWidth());
    dragging = std::abs (f - sc.start.load()) <= std::abs (f - sc.end.load()) ? 1 : 2;   // nearest handle
    dragTo (e);
}

void WaveformView::mouseDrag (const juce::MouseEvent& e)
{
    dragTo (e);
}

// ------------------------------------------------------------------ ReductionMeter

void ReductionMeter::paint (juce::Graphics& r)
{
    auto b = getLocalBounds().toFloat();
    r.setColour (juce::Colour (0xff101214));
    r.fillRoundedRectangle (b, 5.0f);
    const float red = juce::jlimit (0.0f, 1.0f, 1.0f - g);
    r.setColour (red > 0.01f ? juce::Colour (0xffe8a33a) : juce::Colour (0xff3a424b));
    r.fillRoundedRectangle (b.withWidth (juce::jmax (0.0f, b.getWidth() * red)), 5.0f);
    r.setColour (juce::Colours::white);
    r.setFont (juce::FontOptions (13.0f));
    const float db = 20.0f * std::log10 (juce::jmax (g, 0.001f));
    r.drawText (g > 0.995f ? juce::String ("no reduction") : juce::String (db, 1) + " dB", getLocalBounds(),
                juce::Justification::centred);
}

// ------------------------------------------------------------------ EnvView

void EnvView::update()
{
    auto& tr = proc.tracks[track];
    auto& sc = tr.scenes[proc.targetScene (track)];
    juce::uint64 sig = (juce::uint64) track * 7u + (juce::uint64) proc.targetScene (track);
    auto mix = [&sig] (float v) { sig = sig * 1099511628211ull + (juce::uint64) (v * 20000.0f); };
    mix (sc.atk.load()); mix (sc.dec.load()); mix (sc.sus.load()); mix (sc.rel.load());
    mix (std::floor (tr.envLevel.load() * 40.0f) / 40.0f);
    if (sig != lastSig)
    {
        lastSig = sig;
        repaint();
    }
}

void EnvView::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (juce::Colour (0xff101214));
    g.fillRoundedRectangle (r, 6.0f);

    auto& tr = proc.tracks[track];
    auto& sc = tr.scenes[proc.targetScene (track)];
    const float a = juce::jmax (0.002f, sc.atk.load()), d = juce::jmax (0.005f, sc.dec.load());
    const float sus = juce::jlimit (0.0f, 1.0f, sc.sus.load()), rl = juce::jmax (0.008f, sc.rel.load());
    const float hold = 0.3f * (a + d + rl) + 0.05f, total = a + d + hold + rl;

    auto p = r.reduced (8.0f, 7.0f);
    p.removeFromRight (16.0f);
    p.removeFromBottom (8.0f);
    const float x0 = p.getX(), w = p.getWidth(), top = p.getY(), bot = p.getBottom();
    const float xA = x0 + a / total * w, xD = xA + d / total * w, xS = xD + hold / total * w, xR = xS + rl / total * w;
    const float ySus = bot - sus * (bot - top);

    juce::Path path;
    path.startNewSubPath (x0, bot);
    path.lineTo (xA, top);
    path.lineTo (xD, ySus);
    path.lineTo (xS, ySus);
    path.lineTo (xR, bot);

    juce::Path fill (path);
    fill.closeSubPath();
    g.setColour (X4LookAndFeel::accent.withAlpha (0.22f));
    g.fillPath (fill);
    g.setColour (X4LookAndFeel::accent);
    g.strokePath (path, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved));

    g.setColour (juce::Colour (0xff7d8794));
    g.setFont (juce::FontOptions (11.0f));
    const float ly = r.getBottom() - 13.0f;
    g.drawText ("A", (int) ((x0 + xA) * 0.5f - 6), (int) ly, 12, 12, juce::Justification::centred);
    g.drawText ("D", (int) ((xA + xD) * 0.5f - 6), (int) ly, 12, 12, juce::Justification::centred);
    g.drawText ("S", (int) ((xD + xS) * 0.5f - 6), (int) ly, 12, 12, juce::Justification::centred);
    g.drawText ("R", (int) ((xS + xR) * 0.5f - 6), (int) ly, 12, 12, juce::Justification::centred);

    // live level meter
    auto m = juce::Rectangle<float> (r.getRight() - 15.0f, top, 8.0f, bot - top);
    g.setColour (juce::Colour (0xff2c323a));
    g.fillRoundedRectangle (m, 3.0f);
    const float lvl = juce::jlimit (0.0f, 1.0f, tr.envLevel.load());
    g.setColour (juce::Colours::white);
    g.fillRoundedRectangle (m.withTop (m.getBottom() - m.getHeight() * lvl), 3.0f);
}

// ------------------------------------------------------------------ TrackEditor

TrackEditor::TrackEditor (X4Processor& p) : proc (p), wave (p), envView (p), lfoView (p)
{
    addAndMakeVisible (wave);
    addAndMakeVisible (envView);
    addAndMakeVisible (fitLabel);
    fitLabel.setJustificationType (juce::Justification::centred);
    fitLabel.setColour (juce::Label::textColourId, juce::Colour (0xffb8c4d0));
    title.setFont (juce::FontOptions (16.0f, juce::Font::bold));
    regionLabel.setJustificationType (juce::Justification::centredRight);
    regionLabel.setColour (juce::Label::textColourId, juce::Colours::lightgrey);
    addAndMakeVisible (title);
    addAndMakeVisible (regionLabel);
    addAndMakeVisible (trimBtn);
    trimBtn.setTooltip ("Crop the sample to the region between the two handles (frees memory). The cropped audio is saved as a new WAV in Documents/x4_ouroboros.");
    trimBtn.onClick = [this] { proc.trimScene (trk(), proc.targetScene (trk())); };

    static const char* pageNames[4] = { "Sound", "Sidechain", "Sends", "LFO" };
    for (int i = 0; i < 4; ++i)
    {
        pageBtn[i].setButtonText (pageNames[i]);
        pageBtn[i].setClickingTogglesState (false);
        pageBtn[i].onClick = [this, i] { setPage (i); };
        addAndMakeVisible (pageBtn[i]);
    }
    revBtn.onClick = [this] { S().rev = revBtn.getToggleState(); };
    addAndMakeVisible (revBtn);

    scKeyBox.addItem ("Key: off", 1);
    for (int i = 0; i < kTracks; ++i)
        scKeyBox.addItem ("Key: Track " + juce::String (i + 1), i + 2);
    scKeyBox.onChange = [this] { sc().key = scKeyBox.getSelectedId() - 2; };
    scModeBox.addItem ("Duck", 1);
    scModeBox.addItem ("Gate", 2);
    scModeBox.onChange = [this] { sc().mode = scModeBox.getSelectedId() - 1; };
    scMeterLabel.setText ("Gain reduction", juce::dontSendNotification);
    scMeterLabel.setColour (juce::Label::textColourId, juce::Colours::lightgrey);
    scHint.setText ("Another track (the key) controls this track's level. Duck turns this track down while the key is loud; "
                    "Gate only lets this track through while the key is loud. Settings are saved per scene.",
                    juce::dontSendNotification);
    scHint.setColour (juce::Label::textColourId, juce::Colour (0xff9aa6b2));
    scHint.setFont (juce::FontOptions (14.0f));
    for (auto* c : std::initializer_list<juce::Component*> { &scKeyBox, &scModeBox, &scMeter, &scHint, &scMeterLabel })
        addChildComponent (*c);

    static const char* modeNames[3] = { "Loop", "One-shot", "Steps" };
    for (int i = 0; i < 3; ++i)
    {
        modeBtn[i].setButtonText (modeNames[i]);
        modeBtn[i].setClickingTogglesState (false);
        modeBtn[i].onClick = [this, i] { setMode (i); };
        addAndMakeVisible (modeBtn[i]);
    }

    stretchBox.addItem ("Free play", 1);
    stretchBox.addItem ("Varispeed (fit)", 2);
    stretchBox.addItem ("Time-stretch (fit)", 3);
    stretchBox.onChange = [this] { S().stretch = stretchBox.getSelectedId() - 1; };
    static const int bars[5] = { 1, 2, 4, 8, 16 };
    for (int i = 0; i < 5; ++i)
        barsBox.addItem (juce::String (bars[i]) + (bars[i] == 1 ? " bar" : " bars"), i + 1);
    barsBox.onChange = [this]
    {
        const int id = barsBox.getSelectedId();
        if (id >= 1 && id <= 5)
            S().bars = bars[id - 1];
    };

    ftypeBox.addItem ("Low-pass", 1);
    ftypeBox.addItem ("High-pass", 2);
    ftypeBox.addItem ("Band-pass", 3);
    ftypeBox.onChange = [this] { S().ftype = ftypeBox.getSelectedId() - 1; };

    for (int i = 1; i <= 16; ++i)
        slicesBox.addItem (juce::String (i) + (i == 1 ? " slice" : " slices"), i);
    slicesBox.onChange = [this] { S().slices = slicesBox.getSelectedId(); };
    static const char* ratioNames[5] = { "Rate 1/4", "Rate 1/2", "Rate 1x", "Rate 2x", "Rate 4x" };
    for (int i = 0; i < 5; ++i)
        ratioBox.addItem (ratioNames[i], i + 1);
    ratioBox.onChange = [this] { S().ratioIdx = ratioBox.getSelectedId() - 1; };
    syncBtn.onClick = [this] { S().sync = syncBtn.getToggleState(); };

    for (auto* c : std::initializer_list<juce::Component*> { &stretchBox, &barsBox, &ftypeBox, &slicesBox, &ratioBox, &syncBtn })
        addAndMakeVisible (*c);

    for (int i = 0; i < 16; ++i)
    {
        stepBtn[i].setButtonText (juce::String (i + 1));
        stepBtn[i].setClickingTogglesState (false);
        stepBtn[i].onClick = [this, i]
        {
            const unsigned m = S().stepMask.load();
            S().stepMask = m ^ (1u << i);
        };
        addAndMakeVisible (stepBtn[i]);
    }

    setupKnob (pitch, "Pitch", -24, 24, 1, 1.0, [this] (float v) { S().pitch = v; });
    setupKnob (atk, "Atk", 0.0, 2.0, 0.001, 0.4, [this] (float v) { S().atk = v; });
    setupKnob (dec, "Dec", 0.005, 5.0, 0.001, 0.4, [this] (float v) { S().dec = v; });
    setupKnob (sus, "Sus", 0.0, 1.0, 0.01, 1.0, [this] (float v) { S().sus = v; });
    setupKnob (rel, "Rel", 0.008, 5.0, 0.001, 0.4, [this] (float v) { S().rel = v; });
    setupKnob (cut, "Cutoff", 0.0, 1.0, 0.001, 1.0, [this] (float v) { S().cut = v; });
    setupKnob (res, "Res", 0.5, 18.0, 0.1, 0.5, [this] (float v) { S().res = v; });
    setupKnob (fenv, "Env", 0.0, 1.0, 0.01, 1.0, [this] (float v) { S().fenv = v; });
    setupKnob (fdec, "EnvDec", 0.02, 3.0, 0.01, 0.5, [this] (float v) { S().fdec = v; });
    scTargetBox.addItem ("This track", 1);
    for (int i = 0; i < kBuses; ++i)
        scTargetBox.addItem ("Bus " + busName (i), i + 2);
    scTargetBox.setSelectedId (1, juce::dontSendNotification);
    scTargetBox.onChange = [this] { scTarget = scTargetBox.getSelectedId() - 1; };
    addChildComponent (scTargetBox);

    // ---- Sends page (effects themselves live on the FX Buses page) ----
    for (int i = 0; i < kBuses; ++i)
    {
        setupKnob (sendK[i], "Send " + busName (i), 0.0, 1.0, 0.01, 1.0,
                   [this, i] (float v) { S().send[i] = v; });
        sendK[i].s.textFromValueFunction = [] (double v) { return juce::String (juce::roundToInt (v * 100.0)) + " %"; };
        sendK[i].s.updateText();
        sendK[i].s.setTextBoxIsEditable (false);
        sendK[i].s.setDoubleClickReturnValue (true, 0.0);
    }
    sendHint.setText ("How much of this scene goes to each effect bus. Set up the effects themselves on the FX Buses page "
                      "(button at the top). Sends are saved per scene.", juce::dontSendNotification);
    sendHint.setColour (juce::Label::textColourId, juce::Colour (0xff9aa6b2));
    sendHint.setFont (juce::FontOptions (14.0f));
    addChildComponent (sendHint);

    // ---- LFO page ----
    {
        static const char* tg[8] = { "Target: Filter", "Target: Volume", "Target: Pitch", "Target: Send A", "Target: Send B", "Target: Send C", "Target: Send D", "Target: Pan" };
        static const char* sh[6] = { "Shape: Sine", "Shape: Triangle", "Shape: Square", "Shape: Saw", "Shape: Smooth random", "Shape: Sample & hold" };
        static const char* sy[8] = { "Rate: Free (Hz)", "Rate: 4 bars", "Rate: 2 bars", "Rate: 1 bar", "Rate: 1/2 bar", "Rate: 1/4 bar", "Rate: 1/8 bar", "Rate: 1/16 bar" };
        for (int i = 0; i < 8; ++i) lTgtBox.addItem (tg[i], i + 1);
        for (int i = 0; i < 6; ++i) lShapeBox.addItem (sh[i], i + 1);
        for (int i = 0; i < 8; ++i) lSyncBox.addItem (sy[i], i + 1);
        lTgtBox.onChange = [this] { S().ltgt = lTgtBox.getSelectedId() - 1; };
        lShapeBox.onChange = [this] { S().lshape = lShapeBox.getSelectedId() - 1; };
        lSyncBox.onChange = [this] { S().lsync = lSyncBox.getSelectedId() - 1; };
        for (auto* b : { &lTgtBox, &lShapeBox, &lSyncBox })
            addChildComponent (*b);
        setupKnob (lRate, "Rate", 0.05, 50.0, 0.01, 0.3, [this] (float v) { S().lrate = v; });
        setupKnob (lDepth, "Depth", 0.0, 1.0, 0.01, 1.0, [this] (float v) { S().ldepth = v; });
        lRate.s.textFromValueFunction = [] (double v) { return juce::String (v, v < 10.0 ? 2 : 1) + " Hz"; };
        lDepth.s.textFromValueFunction = [] (double v) { return juce::String (juce::roundToInt (v * 100.0)) + " %"; };
        for (auto* k : { &lRate, &lDepth })
        {
            k->s.updateText();
            k->s.setTextBoxIsEditable (false);
        }
        lDepth.s.setDoubleClickReturnValue (true, 0.0);
        lfoHint.setText ("One LFO per scene; depth 0 = off. At full depth: filter swings +/-3 octaves, volume 0-100 %, pitch +/-12 semitones "
                         "(depth is eased, so small settings are gentle vibrato), sends +/-0.5. A synced rate locks to the bar clock. "
                         "Starry Pad bank 3 knobs control rate and depth.", juce::dontSendNotification);
        lfoHint.setColour (juce::Label::textColourId, juce::Colour (0xff9aa6b2));
        lfoHint.setFont (juce::FontOptions (14.0f));
        addChildComponent (lfoHint);
        addChildComponent (lfoView);
    }

    setupKnob (scTh, "Thresh", 0.0, 1.0, 0.01, 1.0, [this] (float v) { sc().th = v; });
    setupKnob (scAm, "Amount", 0.0, 1.0, 0.01, 1.0, [this] (float v) { sc().am = v; });
    setupKnob (scAt, "Attack", 0.0, 1.0, 0.01, 1.0, [this] (float v) { sc().at = v; });
    setupKnob (scRl, "Release", 0.0, 1.0, 0.01, 1.0, [this] (float v) { sc().rl = v; });
    setupKnob (scHd, "Hold", 0.0, 1.0, 0.01, 1.0, [this] (float v) { sc().hd = v; });
    scTh.s.textFromValueFunction = [] (double v) { return juce::String (juce::roundToInt (v * 60.0 - 60.0)) + " dB"; };
    scAm.s.textFromValueFunction = [] (double v) { return juce::String (juce::roundToInt (v * 100.0)) + " %"; };
    scAt.s.textFromValueFunction = [] (double v) { return juce::String (juce::roundToInt (1.0 + v * 99.0)) + " ms"; };
    scRl.s.textFromValueFunction = [] (double v) { return juce::String (juce::roundToInt (20.0 + v * 780.0)) + " ms"; };
    scHd.s.textFromValueFunction = [] (double v) { return juce::String (juce::roundToInt (v * 300.0)) + " ms"; };
    for (auto* k : { &scTh, &scAm, &scAt, &scRl, &scHd })
    {
        k->s.updateText();
        k->s.setTextBoxIsEditable (false);
        k->l.setVisible (false);
        k->s.setVisible (false);
    }
    setPage (0);

    pitch.s.setTextValueSuffix (" st");
    atk.s.setTextValueSuffix (" s");
    dec.s.setTextValueSuffix (" s");
    rel.s.setTextValueSuffix (" s");
    fdec.s.setTextValueSuffix (" s");
    cut.s.textFromValueFunction = [] (double v)
    {
        const double hz = 20.0 * std::pow (1000.0, v);
        return hz >= 1000.0 ? juce::String (hz / 1000.0, 1) + " kHz" : juce::String ((int) hz) + " Hz";
    };
    cut.s.updateText();
    cut.s.setDoubleClickReturnValue (true, 1.0);
    pitch.s.setDoubleClickReturnValue (true, 0.0);
}

void TrackEditor::setupKnob (Knob& k, const juce::String& name, double lo, double hi, double step, double skew,
                             std::function<void (float)> onChange)
{
    k.l.setText (name, juce::dontSendNotification);
    k.l.setColour (juce::Label::textColourId, juce::Colours::lightgrey);
    k.s.setSliderStyle (juce::Slider::LinearHorizontal);
    k.s.setNormalisableRange (juce::NormalisableRange<double> (lo, hi, step, skew));
    k.s.setTextBoxStyle (juce::Slider::TextBoxRight, false, 70, 26);
    k.s.onValueChange = [&k, onChange] { onChange ((float) k.s.getValue()); };
    addAndMakeVisible (k.l);
    addAndMakeVisible (k.s);
}

TrackEditor::ScRefs TrackEditor::sc()
{
    if (scTarget == 0)
    {
        auto& s = S();
        return { s.scKey, s.scMode, s.scTh, s.scAm, s.scAt, s.scRl, s.scHd, proc.tracks[trk()].scReduction };
    }
    auto& b = proc.buses[scTarget - 1];
    return { b.scKey, b.scMode, b.scTh, b.scAm, b.scAt, b.scRl, b.scHd, b.scReduction };
}

void TrackEditor::setPage (int p)
{
    page = p;
    const bool p0 = p == 0, p1 = p == 1, p2 = p == 2, p3 = p == 3;
    for (auto* c : std::initializer_list<juce::Component*> {
             &modeBtn[0], &modeBtn[1], &modeBtn[2], &stretchBox, &barsBox, &revBtn, &pitch.l, &pitch.s, &envView,
             &atk.l, &atk.s, &dec.l, &dec.s, &sus.l, &sus.s, &rel.l, &rel.s, &ftypeBox, &cut.l, &cut.s, &res.l, &res.s,
             &fenv.l, &fenv.s, &fdec.l, &fdec.s, &slicesBox, &ratioBox, &syncBtn })
        c->setVisible (p0);
    for (auto& b : stepBtn)
        b.setVisible (p0);
    for (int b = 0; b < kBuses; ++b)
    {
        sendK[b].l.setVisible (p2);
        sendK[b].s.setVisible (p2);
    }
    sendHint.setVisible (p2);
    for (auto* c : std::initializer_list<juce::Component*> { &lTgtBox, &lShapeBox, &lSyncBox, &lRate.l, &lRate.s,
                                                              &lDepth.l, &lDepth.s, &lfoHint, &lfoView })
        c->setVisible (p3);
    scTargetBox.setVisible (p1);
    for (auto* c : std::initializer_list<juce::Component*> { &scKeyBox, &scModeBox, &scMeter, &scHint, &scMeterLabel,
                                                              &scTh.l, &scTh.s, &scAm.l, &scAm.s, &scAt.l, &scAt.s,
                                                              &scRl.l, &scRl.s, &scHd.l, &scHd.s })
        c->setVisible (p1);
    for (int i = 0; i < 4; ++i)
        pageBtn[i].setToggleState (i == p, juce::dontSendNotification);
}

Scene& TrackEditor::S()
{
    return proc.tracks[trk()].scenes[proc.targetScene (trk())];
}

void TrackEditor::setMode (int m)
{
    auto& tr = proc.tracks[trk()];
    tr.forceMode = 0;
    auto& sc = S();
    sc.mode = m == 2 ? 1 : 0;
    if (m != 2)
        sc.loop = (m == 0);
}

void TrackEditor::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat().reduced (2.0f);
    g.setColour (X4LookAndFeel::card);
    g.fillRoundedRectangle (r, 8.0f);
}

void TrackEditor::resized()
{
    auto r = getLocalBounds().reduced (12, 8);

    auto row = r.removeFromTop (24);
    trimBtn.setBounds (row.removeFromRight (62).reduced (0, 0));
    row.removeFromRight (6);
    regionLabel.setBounds (row.removeFromRight (290));
    title.setBounds (row.removeFromLeft (210));
    pageBtn[0].setBounds (row.removeFromLeft (76).reduced (2, 0));
    pageBtn[1].setBounds (row.removeFromLeft (98).reduced (2, 0));
    pageBtn[2].setBounds (row.removeFromLeft (76).reduced (2, 0));
    pageBtn[3].setBounds (row.removeFromLeft (60).reduced (2, 0));
    fitLabel.setBounds (row);
    r.removeFromTop (3);
    wave.setBounds (r.removeFromTop (64));
    r.removeFromTop (5);

    {   // sidechain page (shares the area below the waveform with the Sound page)
        auto pg = r;
        auto ra = pg.removeFromTop (36);
        scTargetBox.setBounds (ra.removeFromLeft (130).reduced (0, 2));
        ra.removeFromLeft (6);
        scKeyBox.setBounds (ra.removeFromLeft (150).reduced (0, 2));
        ra.removeFromLeft (6);
        scModeBox.setBounds (ra.removeFromLeft (92).reduced (0, 2));
        ra.removeFromLeft (14);
        scMeterLabel.setBounds (ra.removeFromLeft (104));
        scMeter.setBounds (ra.removeFromLeft (300).reduced (0, 4));
        pg.removeFromTop (6);
        auto place2 = [] (juce::Rectangle<int> area, Knob& k)
        {
            k.l.setBounds (area.removeFromLeft (70));
            k.s.setBounds (area);
        };
        auto rb = pg.removeFromTop (36);
        place2 (rb.removeFromLeft (rb.getWidth() / 2), scTh);
        place2 (rb, scAm);
        pg.removeFromTop (4);
        auto rc = pg.removeFromTop (36);
        const int w3 = rc.getWidth() / 3;
        place2 (rc.removeFromLeft (w3), scAt);
        place2 (rc.removeFromLeft (w3), scRl);
        place2 (rc, scHd);
        pg.removeFromTop (6);
        scHint.setBounds (pg.removeFromTop (44));
    }

    {   // Sends page
        auto pg = r;
        pg.removeFromTop (8);
        for (int rowIdx = 0; rowIdx < 2; ++rowIdx)
        {
            auto rr = pg.removeFromTop (44);
            const int w2 = rr.getWidth() / 2;
            for (int c = 0; c < 2; ++c)
            {
                auto a = rr.removeFromLeft (w2).reduced (6, 0);
                auto& k = sendK[rowIdx * 2 + c];
                k.l.setBounds (a.removeFromLeft (80));
                k.s.setBounds (a);
            }
        }
        pg.removeFromTop (8);
        sendHint.setBounds (pg.removeFromTop (44));
    }

    {   // LFO page
        auto pg = r;
        pg.removeFromTop (6);
        auto right = pg.removeFromRight (330);
        lfoView.setBounds (right.reduced (4, 2));
        auto r1 = pg.removeFromTop (36);
        lTgtBox.setBounds (r1.removeFromLeft (170).reduced (3, 2));
        lShapeBox.setBounds (r1.removeFromLeft (210).reduced (3, 2));
        lSyncBox.setBounds (r1.removeFromLeft (170).reduced (3, 2));
        auto r2 = pg.removeFromTop (44);
        lRate.l.setBounds (r2.removeFromLeft (54));
        lRate.s.setBounds (r2.removeFromLeft (r2.getWidth() / 2 - 10));
        r2.removeFromLeft (20);
        lDepth.l.setBounds (r2.removeFromLeft (54));
        lDepth.s.setBounds (r2);
        pg.removeFromTop (8);
        lfoHint.setBounds (pg.removeFromTop (56));
    }

    row = r.removeFromTop (34);
    for (int i = 0; i < 3; ++i)
    {
        modeBtn[i].setBounds (row.removeFromLeft (92).reduced (2, 1));
    }
    row.removeFromLeft (10);
    stretchBox.setBounds (row.removeFromLeft (150).reduced (0, 2));
    row.removeFromLeft (6);
    barsBox.setBounds (row.removeFromLeft (96).reduced (0, 2));
    row.removeFromLeft (8);
    revBtn.setBounds (row.removeFromLeft (64));
    row.removeFromLeft (8);
    pitch.l.setBounds (row.removeFromLeft (44));
    pitch.s.setBounds (row);
    r.removeFromTop (3);

    auto place = [] (juce::Rectangle<int> area, Knob& k)
    {
        k.l.setBounds (area.removeFromLeft (58));
        k.s.setBounds (area);
    };
    row = r.removeFromTop (58);
    envView.setBounds (row.removeFromLeft (190));
    row.removeFromLeft (10);
    row = row.reduced (0, 13);
    {
        const int w = row.getWidth() / 4;
        place (row.removeFromLeft (w), atk);
        place (row.removeFromLeft (w), dec);
        place (row.removeFromLeft (w), sus);
        place (row, rel);
    }
    r.removeFromTop (3);

    row = r.removeFromTop (32);
    ftypeBox.setBounds (row.removeFromLeft (104).reduced (0, 2));
    row.removeFromLeft (8);
    {
        const int w = row.getWidth() / 4;
        place (row.removeFromLeft (w), cut);
        place (row.removeFromLeft (w), res);
        place (row.removeFromLeft (w), fenv);
        place (row, fdec);
    }
    r.removeFromTop (3);

    row = r.removeFromTop (34);
    auto right = row.removeFromRight (330);
    slicesBox.setBounds (right.removeFromLeft (110).reduced (2, 2));
    ratioBox.setBounds (right.removeFromLeft (108).reduced (2, 2));
    syncBtn.setBounds (right.reduced (2, 2));
    const int sw = row.getWidth() / 16;
    for (int i = 0; i < 16; ++i)
        stepBtn[i].setBounds (row.removeFromLeft (sw).reduced (2, 1));
}

void TrackEditor::refresh()
{
    const int t = trk();
    auto& tr = proc.tracks[t];
    const int k = proc.targetScene (t);
    auto& sc = tr.scenes[k];
    wave.setTrack (t);
    wave.update();
    envView.setTrack (t);
    envView.update();

    const juce::String ttl = "TRACK " + juce::String (t + 1) + "   SCENE " + juce::String (k + 1)
                             + (sc.name.isEmpty() ? "" : "   " + sc.name);
    if (title.getText() != ttl)
        title.setText (ttl, juce::dontSendNotification);

    const float len = sc.data ? (float) sc.data->buf.getNumSamples() / (float) sc.data->rate : 0.0f;
    regionLabel.setText (sc.data ? "Region " + juce::String ((int) (sc.start.load() * 100.0f)) + "% to "
                                       + juce::String ((int) (sc.end.load() * 100.0f)) + "%   ("
                                       + juce::String (len * (sc.end.load() - sc.start.load()), 2) + " s of "
                                       + juce::String (len, 1) + " s)"
                                 : juce::String(),
                         juce::dontSendNotification);

    const int mode = sc.mode.load() == 1 ? 2 : (sc.loop.load() ? 0 : 1);
    for (int i = 0; i < 3; ++i)
        modeBtn[i].setToggleState (i == mode, juce::dontSendNotification);

    {
        juce::String fit;
        const int en = tr.engaged.load();
        const juce::String sp = juce::String (tr.fitRatio.load(), 2) + "x";
        if (mode == 2)               fit = tr.playing.load() ? "Steps: slices play at normal speed" : "";
        else if (mode == 1)          fit = tr.playing.load() ? "One-shot at normal speed" : "";
        else if (! tr.playing.load()) fit = "";
        else if (en == 2)            fit = "Time-stretching, source at " + sp + " speed";
        else if (en == 1)            fit = "Varispeed, source at " + sp + " speed (pitch follows)";
        else if (en == 3)            fit = "Needs " + sp + " (limit 0.25x to 4x): using varispeed";
        else                         fit = "Free play at normal speed";
        if (fitLabel.getText() != fit)
            fitLabel.setText (fit, juce::dontSendNotification);
    }

    if (revBtn.getToggleState() != sc.rev.load())
        revBtn.setToggleState (sc.rev.load(), juce::dontSendNotification);
    {
        auto selId = [this] (juce::ComboBox& b, int id) { comboSync.set (b, id); };
        selId (scTargetBox, scTarget + 1);
        auto scr = this->sc();
        selId (scKeyBox, scr.key.load() + 2);
        selId (scModeBox, scr.mode.load() + 1);
        auto setSc = [] (Knob& kn, float v)
        {
            if (! kn.s.isMouseButtonDown() && std::abs ((float) kn.s.getValue() - v) > 1.0e-4f)
                kn.s.setValue (v, juce::dontSendNotification);
        };
        setSc (scTh, scr.th.load());
        setSc (scAm, scr.am.load());
        setSc (scAt, scr.at.load());
        setSc (scRl, scr.rl.load());
        setSc (scHd, scr.hd.load());
        scMeter.set (scr.red.load());
        const juce::String hint = scTarget == 0
            ? "Another track (the key) controls this track's level. Duck turns this track down while the key is loud; "
              "Gate only lets this track through while the key is loud. Saved per scene."
            : "Another track (the key) controls this bus's return level, for example to duck a reverb under a kick. "
              "Bus settings are global, not per scene.";
        if (scHint.getText() != hint)
            scHint.setText (hint, juce::dontSendNotification);
        bool hasKey = sc.scKey.load() >= 0 && sc.scKey.load() != t;
        for (auto& bs : proc.buses)
            hasKey = hasKey || bs.scKey.load() >= 0;
        pageBtn[1].setButtonText (hasKey ? "Sidechain *" : "Sidechain");
    }

    if (page == 2)
    {
        for (int i = 0; i < kBuses; ++i)
            if (! sendK[i].s.isMouseButtonDown() && std::abs ((float) sendK[i].s.getValue() - sc.send[i].load()) > 1.0e-4f)
                sendK[i].s.setValue (sc.send[i].load(), juce::dontSendNotification);
    }

    if (page == 3)
    {
        auto selL = [this] (juce::ComboBox& b, int id) { comboSync.set (b, id); };
        selL (lTgtBox, sc.ltgt.load() + 1);
        selL (lShapeBox, sc.lshape.load() + 1);
        selL (lSyncBox, sc.lsync.load() + 1);
        const bool synced = sc.lsync.load() > 0;
        lRate.s.setEnabled (! synced);
        if (! lRate.s.isMouseButtonDown() && std::abs ((float) lRate.s.getValue() - sc.lrate.load()) > 1.0e-4f)
            lRate.s.setValue (sc.lrate.load(), juce::dontSendNotification);
        if (! lDepth.s.isMouseButtonDown() && std::abs ((float) lDepth.s.getValue() - sc.ldepth.load()) > 1.0e-4f)
            lDepth.s.setValue (sc.ldepth.load(), juce::dontSendNotification);
        lfoView.repaint();
    }

    const bool looping = mode == 0, steps = mode == 2;
    stretchBox.setEnabled (looping);
    barsBox.setEnabled (looping && sc.stretch.load() != StretchOff);
    slicesBox.setEnabled (steps);
    ratioBox.setEnabled (steps);
    syncBtn.setEnabled (steps);

    auto sel = [this] (juce::ComboBox& b, int id) { comboSync.set (b, id); };
    sel (stretchBox, sc.stretch.load() + 1);
    static const int bars[5] = { 1, 2, 4, 8, 16 };
    for (int i = 0; i < 5; ++i)
        if (bars[i] == sc.bars.load())
            sel (barsBox, i + 1);
    sel (ftypeBox, sc.ftype.load() + 1);
    sel (slicesBox, sc.slices.load());
    sel (ratioBox, sc.ratioIdx.load() + 1);
    if (syncBtn.getToggleState() != sc.sync.load())
        syncBtn.setToggleState (sc.sync.load(), juce::dontSendNotification);

    auto setK = [] (Knob& kn, float v)
    {
        if (! kn.s.isMouseButtonDown() && std::abs ((float) kn.s.getValue() - v) > 1.0e-4f)
            kn.s.setValue (v, juce::dontSendNotification);
    };
    setK (pitch, sc.pitch.load());
    setK (atk, sc.atk.load());
    setK (dec, sc.dec.load());
    setK (sus, sc.sus.load());
    setK (rel, sc.rel.load());
    setK (cut, sc.cut.load());
    setK (res, sc.res.load());
    setK (fenv, sc.fenv.load());
    setK (fdec, sc.fdec.load());

    const unsigned mask = sc.stepMask.load();
    const int cur = tr.stepIndex.load();
    for (int i = 0; i < 16; ++i)
    {
        stepBtn[i].setEnabled (steps);
        stepBtn[i].setToggleState ((mask >> i) & 1u, juce::dontSendNotification);
        stepBtn[i].setColour (juce::TextButton::buttonColourId, i == cur ? juce::Colour (0xff5a6b7a) : juce::Colour (0xff2c323a));
    }
}

// ------------------------------------------------------------------ LfoView

void LfoView::paint (juce::Graphics& g)
{
    auto b = getLocalBounds().toFloat();
    g.setColour (juce::Colour (0xff15181c));
    g.fillRoundedRectangle (b, 5.0f);
    const int t = proc.activeTrack.load();
    const auto& tr = proc.tracks[t];
    const auto& sc = tr.scenes[proc.targetScene (t)];
    const int shape = sc.lshape.load(), tgt = sc.ltgt.load();
    const float depth = juce::jlimit (0.0f, 1.0f, sc.ldepth.load());
    const bool live = tr.lfoActive.load();
    const float v = live ? tr.lfoVal.load() : 0.0f;
    const float ph = tr.lfoPhase.load();

    // ---- readout (value in the units of the chosen target)
    juce::String big, small;
    if (! live)
    {
        big = depth < 1.0e-4f ? "off" : "...";
        small = depth < 1.0e-4f ? "depth is 0" : "waiting for audio";
    }
    else if (tgt == 0)       { big = juce::String (v * depth * 3.0f, 2) + " oct"; small = "filter cutoff offset"; }
    else if (tgt == 1)       { big = juce::String (juce::roundToInt (100.0f * (1.0f - depth * 0.5f * (1.0f - v)))) + " %"; small = "volume"; }
    else if (tgt == 2)       { big = juce::String (v * depth * depth * 12.0f, 2) + " st"; small = "pitch offset"; }
    else if (tgt == 7)       { const float pn = v * std::min (1.0f, depth); big = pn == 0.0f ? juce::String ("C") : (pn < 0 ? "L " : "R ") + juce::String (juce::roundToInt (std::abs (pn) * 100.0f)) + " %"; small = "pan offset"; }
    else                     { big = juce::String (v * depth * 0.5f, 2); small = "send " + juce::String::charToString ((juce::juce_wchar) ('A' + tgt - 3)) + " offset"; }
    if (live && v * depth > 0.0f && tgt != 1 && tgt != 7)
        big = "+" + big;
    auto area = b.reduced (10.0f, 8.0f);
    auto top = area.removeFromTop (38.0f);
    g.setColour (juce::Colour (0xffff6a13));
    g.setFont (juce::FontOptions (30.0f, juce::Font::bold));
    g.drawText (big, top.removeFromLeft (150.0f), juce::Justification::centredLeft);
    g.setColour (juce::Colour (0xff9aa6b2));
    g.setFont (juce::FontOptions (13.0f));
    g.drawText (small + "   phase " + juce::String (juce::roundToInt (ph * 100.0f)) + " %", top, juce::Justification::centredLeft);

    // ---- bipolar level bar
    auto bar = area.removeFromBottom (14.0f);
    area.removeFromBottom (8.0f);
    g.setColour (juce::Colour (0xff262b32));
    g.fillRoundedRectangle (bar, 3.0f);
    const float cx = bar.getCentreX(), half = bar.getWidth() * 0.5f;
    g.setColour (juce::Colour (0xffff6a13));
    const float lvl = juce::jlimit (-1.0f, 1.0f, v * depth);
    g.fillRect (juce::Rectangle<float> (lvl >= 0 ? cx : cx + lvl * half, bar.getY() + 2.0f, std::abs (lvl) * half, bar.getHeight() - 4.0f));
    g.setColour (juce::Colours::white.withAlpha (0.5f));
    g.drawVerticalLine ((int) cx, bar.getY(), bar.getBottom());

    // ---- one cycle of the shape with a moving cursor
    g.setColour (juce::Colour (0xff2c333b));
    g.drawHorizontalLine ((int) area.getCentreY(), area.getX(), area.getRight());
    const float ra = live ? tr.lfoRA.load() : -0.6f, rb = live ? tr.lfoRB.load() : 0.7f;
    auto yOf = [&] (float val) { return area.getCentreY() - val * depth * area.getHeight() * 0.5f; };
    juce::Path p;
    const int steps = 200;
    for (int i = 0; i <= steps; ++i)
    {
        const float x = area.getX() + area.getWidth() * (float) i / steps;
        const float y = yOf (lfoShapeAt ((double) i / steps, shape, ra, rb));
        if (i == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
    }
    g.setColour (juce::Colour (0xff8a4a1c));
    g.strokePath (p, juce::PathStrokeType (2.0f));
    if (live)
    {
        const float cxp = area.getX() + area.getWidth() * ph;
        g.setColour (juce::Colours::white.withAlpha (0.35f));
        g.drawVerticalLine ((int) cxp, area.getY(), area.getBottom());
        g.setColour (juce::Colour (0xffff6a13));
        g.fillEllipse (cxp - 5.0f, yOf (v) - 5.0f, 10.0f, 10.0f);
    }
}

// ------------------------------------------------------------------ FxPage

FxPage::FxPage (X4Processor& p) : proc (p)
{
    for (int b = 0; b <= kBuses + 1; ++b)
    {
        busBtn[b].setButtonText (b == kBuses + 1 ? juce::String ("MASTER") : b == kBuses ? juce::String ("INSERTS") : "BUS " + busName (b));
        busBtn[b].setClickingTogglesState (false);
        busBtn[b].onClick = [this, b] { bus = b; };
        addAndMakeVisible (busBtn[b]);
        if (b == kBuses && ! kShowInserts)
            busBtn[b].setVisible (false);
    }
    setupKnob (ret, "Return", 0.0, 1.2, [this] (float v) { proc.buses[bus].ret = v; });
    setupKnob (lim, "Limiter", 0.0, 1.0, [this] (float v) { proc.buses[bus].lim = v; });
    ret.s.textFromValueFunction = [] (double v) { return juce::String (juce::roundToInt (v * 100.0)) + " %"; };
    lim.s.textFromValueFunction = [] (double v) { return v < 0.005 ? juce::String ("off") : juce::String (juce::roundToInt (-1.0 - v * 18.0)) + " dB"; };
    for (auto* k : { &ret, &lim })
    {
        k->s.updateText();
        k->s.setTextBoxIsEditable (false);
    }

    for (int s = 0; s < 2; ++s)
    {
        auto& u = ui[s];
        u.title.setText ("EFFECT " + juce::String (s + 1) + (s == 0 ? "  (feeds effect 2)" : ""), juce::dontSendNotification);
        u.title.setFont (juce::FontOptions (15.0f, juce::Font::bold));
        addAndMakeVisible (u.title);
        for (int ty = 0; ty < fx::NumTypes; ++ty)
            u.type.addItem (fx::def (ty).name, ty + 1);
        u.type.onChange = [this, s]
        {
            const int ty = ui[s].type.getSelectedId() - 1;
            if (ty >= 0 && ty != proc.buses[bus].slot[s].type.load())
                proc.setFxType (bus, s, ty);
        };
        u.mode.onChange = [this, s] { proc.buses[bus].slot[s].mode = juce::jmax (0, ui[s].mode.getSelectedId() - 1); };
        addAndMakeVisible (u.type);
        addAndMakeVisible (u.mode);
        addAndMakeVisible (u.preset);
        u.preset.onClick = [this, s] { presetMenu (s); };
        onBtn[s].setButtonText ("ON");
        onBtn[s].setClickingTogglesState (true);
        onBtn[s].onClick = [this, s] { proc.buses[kBuses].on[s] = onBtn[s].getToggleState(); };
        hitBtn[s].setButtonText ("HIT");
        hitBtn[s].setTooltip ("Hold to hear this insert, let go to drop it (momentary)");
        hitBtn[s].onStateChange = [this, s] { proc.buses[kBuses].hit[s] = hitBtn[s].isDown(); };
        addChildComponent (onBtn[s]);
        addChildComponent (hitBtn[s]);
        setupKnob (u.mix, "Mix", 0.0, 1.0, [this, s] (float v) { proc.buses[bus].slot[s].mix = v; });
        u.mix.s.textFromValueFunction = [] (double v) { return juce::String (juce::roundToInt (v * 100.0)) + " %"; };
        u.mix.s.updateText();
        u.mix.s.setTextBoxIsEditable (false);
        for (int k = 0; k < fx::kMaxParams; ++k)
        {
            setupKnob (u.par[k], "", 0.0, 1.0, [this, s, k] (float v) { proc.buses[bus].slot[s].p[k] = v; });
            u.sel[k].onChange = [this, s, k]
            {
                proc.buses[bus].slot[s].p[k] = (float) juce::jmax (0, ui[s].sel[k].getSelectedId() - 1);
            };
            addChildComponent (u.sel[k]);
        }
    }
    // ---- master section ----
    static const char* titles[3] = { "MASTER EQ", "MASTER COMPRESSOR", "MASTER LIMITER" };
    for (int i = 0; i < 3; ++i)
    {
        mTitle[i].setText (titles[i], juce::dontSendNotification);
        mTitle[i].setFont (juce::FontOptions (15.0f, juce::Font::bold));
        addChildComponent (mTitle[i]);
    }
    for (int k = 0; k < fx::kMasterParams; ++k)
    {
        const auto& d = fx::masterDefs()[k];
        if (d.opts != nullptr)
        {
            const auto opts = juce::StringArray::fromTokens (d.opts, "|", "");
            for (int i = 0; i < opts.size(); ++i)
                msel[k].addItem (opts[i], i + 1);
            msel[k].onChange = [this, k] { proc.mst[k] = (float) juce::jmax (0, msel[k].getSelectedId() - 1); };
            addChildComponent (msel[k]);
        }
        else
        {
            setupKnob (mk[k], d.label, d.lo, d.hi, [this, k] (float v) { proc.mst[k] = v; });
            auto& sd = mk[k].s;
            if (d.log)
                sd.setSkewFactorFromMidPoint (std::sqrt ((double) d.lo * (double) d.hi));
            const fx::ParamDef dc = d;
            sd.textFromValueFunction = [dc] (double v) { return fmtFx (dc, v); };
            sd.setTextBoxIsEditable (false);
            sd.setDoubleClickReturnValue (true, d.def);
            sd.updateText();
            mk[k].l.setVisible (false);
            sd.setVisible (false);
        }
    }
    addChildComponent (grComp);
    addChildComponent (grLim);
    resized();
}

void FxPage::presetMenu (int s)
{
    const int type = proc.buses[bus].slot[s].type.load();
    if (type == fx::None)
    {
        proc.statusMessage = "Pick an effect first, then save a preset";
        return;
    }
    juce::PopupMenu m;
    m.addSectionHeader (juce::String (fx::def (type).name) + " presets");
    auto files = X4Processor::presetFolder (type).findChildFiles (juce::File::findFiles, false, "*.x4fx");
    files.sort();
    for (int i = 0; i < files.size(); ++i)
        m.addItem (100 + i, files[i].getFileNameWithoutExtension());
    if (files.isEmpty())
        m.addItem (1, "(none saved yet)", false);
    m.addSeparator();
    m.addItem (2, "Save current settings as...");
    m.addItem (3, "Open the presets folder");
    juce::Component::SafePointer<FxPage> safe (this);
    const int b = bus;
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (ui[s].preset),
                     [safe, files, s, b, type] (int r)
                     {
                         if (safe == nullptr || r == 0)
                             return;
                         auto& pr = safe->proc;
                         if (r >= 100 && r - 100 < files.size())
                             pr.loadPreset (b, s, files[r - 100]);
                         else if (r == 3)
                         {
                             X4Processor::presetFolder (type).createDirectory();
                             X4Processor::presetFolder (type).startAsProcess();
                         }
                         else if (r == 2)
                         {
                             auto* aw = new juce::AlertWindow ("Save preset", "Name for this " + juce::String (fx::def (type).name) + " preset:", juce::MessageBoxIconType::NoIcon);
                             aw->addTextEditor ("name", "", "");
                             aw->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
                             aw->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
                             aw->enterModalState (true, juce::ModalCallbackFunction::create ([safe, aw, b, s] (int res)
                                                  {
                                                      if (res == 1 && safe != nullptr)
                                                          safe->proc.savePreset (b, s, aw->getTextEditorContents ("name"));
                                                  }), true);
                         }
                     });
}

void FxPage::setMasterVisible (bool on)
{
    for (int k = 0; k < fx::kMasterParams; ++k)
    {
        const bool combo = fx::masterDefs()[k].opts != nullptr;
        msel[k].setVisible (on && combo);
        mk[k].l.setVisible (on && ! combo);
        mk[k].s.setVisible (on && ! combo);
    }
    for (auto& t : mTitle)
        t.setVisible (on);
    grComp.setVisible (on);
    grLim.setVisible (on);
    for (int s = 0; s < 2; ++s)
    {
        auto& u = ui[s];
        for (auto* w : std::initializer_list<juce::Component*> { &u.title, &u.type, &u.mode, &u.preset, &u.mix.l, &u.mix.s })
            w->setVisible (! on);
        for (int k = 0; k < fx::kMaxParams; ++k)
        {
            u.par[k].l.setVisible (false);
            u.par[k].s.setVisible (false);
            u.sel[k].setVisible (false);
        }
        if (! on)
            u.shownType = -1;               // forces rebuild() to restore the effect widgets
    }
    ret.l.setVisible (! on); ret.s.setVisible (! on);
    lim.l.setVisible (! on); lim.s.setVisible (! on);
}

void FxPage::layoutMaster (juce::Rectangle<int> r)
{
    const int hdr = 38, rowH = 40;
    const int eqH = hdr + 5 * rowH + 14;
    masterArea[0] = r.removeFromTop (eqH);
    r.removeFromTop (8);
    const int compH = hdr + 3 * rowH + 14;
    masterArea[1] = r.removeFromTop (compH);
    r.removeFromTop (8);
    masterArea[2] = r.removeFromTop (hdr + rowH + 14);

    auto place = [&] (int k, juce::Rectangle<int> cell)
    {
        cell = cell.reduced (6, 2);
        if (fx::masterDefs()[k].opts != nullptr)
            msel[k].setBounds (cell.withWidth (juce::jmin (cell.getWidth(), 150)).reduced (0, 3));
        else
        {
            mk[k].l.setBounds (cell.removeFromLeft (118));
            mk[k].s.setBounds (cell);
        }
    };
    auto header = [&] (int i, int onIdx, juce::Rectangle<int> a, ReductionMeter* m)
    {
        auto h = a.reduced (10, 6).removeFromTop (30);
        mTitle[i].setBounds (h.removeFromLeft (210));
        msel[onIdx].setBounds (h.removeFromLeft (100).reduced (0, 2));
        h.removeFromLeft (16);
        if (m != nullptr)
            m->setBounds (h.removeFromLeft (200).reduced (0, 3));
    };
    // EQ: three columns
    {
        header (0, fx::mEqOn, masterArea[0], nullptr);
        auto g = masterArea[0].reduced (10, 6);
        g.removeFromTop (hdr - 4);
        const int cw = g.getWidth() / 3;
        const int cols[3][5] = { { fx::mHpf, fx::mLsF, fx::mLsG, fx::mHsF, fx::mHsG }, { fx::mB1F, fx::mB1G, fx::mB1Q, -1, -1 }, { fx::mB2F, fx::mB2G, fx::mB2Q, -1, -1 } };
        for (int c = 0; c < 3; ++c)
            for (int rr = 0; rr < 5; ++rr)
                if (cols[c][rr] >= 0)
                    place (cols[c][rr], { g.getX() + c * cw, g.getY() + rr * rowH, cw, rowH });
    }
    // compressor: three columns
    {
        header (1, fx::mCOn, masterArea[1], &grComp);
        auto g = masterArea[1].reduced (10, 6);
        g.removeFromTop (hdr - 4);
        const int cw = g.getWidth() / 3;
        const int cols[3][3] = { { fx::mCThr, fx::mCRatio, fx::mCKnee }, { fx::mCAtk, fx::mCRel, fx::mCScHp }, { fx::mCMakeup, fx::mCMix, -1 } };
        for (int c = 0; c < 3; ++c)
            for (int rr = 0; rr < 3; ++rr)
                if (cols[c][rr] >= 0)
                    place (cols[c][rr], { g.getX() + c * cw, g.getY() + rr * rowH, cw, rowH });
    }
    // limiter: one column
    {
        header (2, fx::mLOn, masterArea[2], &grLim);
        auto g = masterArea[2].reduced (10, 6);
        g.removeFromTop (hdr - 4);
        const int cols[3] = { fx::mLGain, fx::mLCeil, fx::mLRel };
        const int cw = g.getWidth() / 3;
        for (int c = 0; c < 3; ++c)
            place (cols[c], { g.getX() + c * cw, g.getY(), cw, rowH });
    }
}

void FxPage::refreshMaster()
{
    for (int k = 0; k < fx::kMasterParams; ++k)
    {
        const float v = proc.mst[k].load();
        if (fx::masterDefs()[k].opts != nullptr)
            comboSync.set (msel[k], juce::roundToInt (v) + 1);
        else if (! mk[k].s.isMouseButtonDown() && std::abs ((float) mk[k].s.getValue() - v) > 1.0e-4f)
            mk[k].s.setValue (v, juce::dontSendNotification);
    }
    grComp.set (std::pow (10.0f, proc.mstGrComp.load() / 20.0f));
    grLim.set (std::pow (10.0f, proc.mstGrLim.load() / 20.0f));
}

void FxPage::setupKnob (Knob& k, const juce::String& name, double lo, double hi, std::function<void (float)> onChange)
{
    k.l.setText (name, juce::dontSendNotification);
    k.l.setColour (juce::Label::textColourId, juce::Colours::lightgrey);
    k.s.setSliderStyle (juce::Slider::LinearHorizontal);
    k.s.setRange (lo, hi, 0.0);
    k.s.setTextBoxStyle (juce::Slider::TextBoxRight, false, 78, 26);
    k.s.onValueChange = [&k, onChange] { onChange ((float) k.s.getValue()); };
    addAndMakeVisible (k.l);
    addAndMakeVisible (k.s);
}

void FxPage::rebuild (int s)
{
    auto& u = ui[s];
    auto& sl = proc.buses[bus].slot[s];
    const int type = sl.type.load();
    const auto& d = fx::def (type);
    u.shownType = type;
    u.shownBus = bus;

    comboSync.forget (u.mode);
    u.mode.clear (juce::dontSendNotification);
    const auto modes = juce::StringArray::fromTokens (d.modes, "|", "");
    for (int i = 0; i < modes.size(); ++i)
        u.mode.addItem (modes[i], i + 1);
    u.mode.setEnabled (modes.size() > 0);
    u.mix.s.setEnabled (type != fx::None);

    for (int k = 0; k < fx::kMaxParams; ++k)
    {
        const bool used = k < d.numParams;
        const bool select = used && d.p[k].opts != nullptr;
        u.par[k].l.setVisible (used);
        u.par[k].s.setVisible (used && ! select);
        u.sel[k].setVisible (select);
        comboSync.forget (u.sel[k]);
        if (! used)
            continue;
        const auto& pd = d.p[k];
        u.par[k].l.setText (pd.label, juce::dontSendNotification);
        if (select)
        {
            u.sel[k].clear (juce::dontSendNotification);
            const auto opts = juce::StringArray::fromTokens (pd.opts, "|", "");
            for (int i = 0; i < opts.size(); ++i)
                u.sel[k].addItem (opts[i], i + 1);
        }
        else
        {
            auto& sd = u.par[k].s;
            sd.setRange (pd.lo, pd.hi, 0.0);
            if (pd.log)
                sd.setSkewFactorFromMidPoint (std::sqrt ((double) pd.lo * (double) pd.hi));
            else
                sd.setSkewFactor (1.0);
            const fx::ParamDef pdc = pd;
            sd.textFromValueFunction = [pdc] (double v) { return fmtFx (pdc, v); };
            sd.setTextBoxIsEditable (false);
            sd.setDoubleClickReturnValue (true, pd.def);
            sd.updateText();
        }
    }
    layoutSlot (s, slotArea[s]);
}

void FxPage::paint (juce::Graphics& g)
{
    g.setColour (X4LookAndFeel::card);
    g.fillRoundedRectangle (getLocalBounds().toFloat().reduced (2.0f), 8.0f);
    g.setColour (juce::Colour (0xff262b32));
    if (bus == kBuses + 1)
        for (int i = 0; i < 3; ++i)
            g.fillRoundedRectangle (masterArea[i].toFloat(), 6.0f);
    else
        for (int s = 0; s < 2; ++s)
            g.fillRoundedRectangle (slotArea[s].toFloat(), 6.0f);
}

void FxPage::layoutSlot (int s, juce::Rectangle<int> area)
{
    auto& u = ui[s];
    auto r = area.reduced (10, 6);
    auto head = r.removeFromTop (34);
    u.title.setBounds (head.removeFromLeft (230));
    u.type.setBounds (head.removeFromLeft (150).reduced (0, 3));
    head.removeFromLeft (8);
    u.mode.setBounds (head.removeFromLeft (150).reduced (0, 3));
    head.removeFromLeft (20);
    if (bus == kBuses)
    {
        hitBtn[s].setBounds (head.removeFromRight (70).reduced (0, 2));
        head.removeFromRight (6);
        onBtn[s].setBounds (head.removeFromRight (60).reduced (0, 2));
        head.removeFromRight (14);
    }
    u.preset.setBounds (head.removeFromRight (92).reduced (0, 3));
    head.removeFromRight (10);
    u.mix.l.setBounds (head.removeFromLeft (44));
    u.mix.s.setBounds (head.removeFromLeft (juce::jmin (330, head.getWidth())));
    r.removeFromTop (4);

    const auto& d = fx::def (proc.buses[bus].slot[s].type.load());
    const int n = juce::jmax (1, d.numParams);
    const int cols = 3, rows = (n + cols - 1) / cols;
    const int rh = juce::jmin (44, r.getHeight() / juce::jmax (1, rows));
    const int cw = r.getWidth() / cols;
    for (int k = 0; k < fx::kMaxParams; ++k)
    {
        // fill column by column so related controls stay together
        const int col = k / rows, row = k % rows;
        auto cell = juce::Rectangle<int> (r.getX() + col * cw, r.getY() + row * rh, cw, rh).reduced (6, 2);
        u.par[k].l.setBounds (cell.removeFromLeft (112));
        u.par[k].s.setBounds (cell);
        u.sel[k].setBounds (cell.reduced (0, 3).withWidth (juce::jmin (cell.getWidth(), 170)));
    }
}

void FxPage::resized()
{
    auto r = getLocalBounds().reduced (10, 8);
    auto top = r.removeFromTop (36);
    for (int b = 0; b <= kBuses + 1; ++b)
    {
        if (b == kBuses && ! kShowInserts)
            continue;
        busBtn[b].setBounds (top.removeFromLeft (b >= kBuses ? 100 : 84).reduced (2, 1));
    }
    top.removeFromLeft (24);
    ret.l.setBounds (top.removeFromLeft (60));
    ret.s.setBounds (top.removeFromLeft (230));
    top.removeFromLeft (20);
    lim.l.setBounds (top.removeFromLeft (60));
    lim.s.setBounds (top.removeFromLeft (230));
    r.removeFromTop (6);
    if (bus == kBuses + 1)
    {
        layoutMaster (r);
        return;
    }
    const int h = (r.getHeight() - 8) / 2;
    slotArea[0] = r.removeFromTop (h);
    r.removeFromTop (8);
    slotArea[1] = r.removeFromTop (h);
    for (int s = 0; s < 2; ++s)
        layoutSlot (s, slotArea[s]);
}

void FxPage::refresh()
{
    for (int b = 0; b <= kBuses + 1; ++b)
        busBtn[b].setToggleState (b == bus, juce::dontSendNotification);
    const bool master = bus == kBuses + 1;
    const bool ins = bus == kBuses;
    if (master != masterShown || ins != insShown)
    {
        masterShown = master;
        insShown = ins;
        setMasterVisible (master);
        resized();
        repaint();
    }
    if (! master)
    {
        for (auto* k : { &ret, &lim })
        {
            k->l.setVisible (! ins);
            k->s.setVisible (! ins);
        }
        for (int s = 0; s < 2; ++s)
        {
            onBtn[s].setVisible (ins);
            hitBtn[s].setVisible (ins);
            if (ins)
                onBtn[s].setToggleState (proc.buses[kBuses].on[s].load(), juce::dontSendNotification);
            const juce::String t = (ins ? "INSERT " : "EFFECT ") + juce::String (s + 1) + (s == 0 ? "  (feeds " + juce::String (ins ? "insert" : "effect") + " 2)" : "");
            if (ui[s].title.getText() != t)
                ui[s].title.setText (t, juce::dontSendNotification);
        }
    }
    else
        for (int s = 0; s < 2; ++s)
        {
            onBtn[s].setVisible (false);
            hitBtn[s].setVisible (false);
        }
    if (master)
    {
        refreshMaster();
        return;
    }
    auto setF = [] (Knob& kn, float v)
    {
        if (! kn.s.isMouseButtonDown() && std::abs ((float) kn.s.getValue() - v) > 1.0e-4f)
            kn.s.setValue (v, juce::dontSendNotification);
    };
    setF (ret, proc.buses[bus].ret.load());
    setF (lim, proc.buses[bus].lim.load());
    for (int s = 0; s < 2; ++s)
    {
        auto& u = ui[s];
        auto& sl = proc.buses[bus].slot[s];
        const int type = sl.type.load();
        if (type != u.shownType || bus != u.shownBus)
        {
            rebuild (s);
            repaint();
        }
        comboSync.set (u.type, type + 1);
        comboSync.set (u.mode, sl.mode.load() + 1);
        setF (u.mix, sl.mix.load());
        const auto& d = fx::def (type);
        for (int k = 0; k < d.numParams; ++k)
        {
            if (d.p[k].opts != nullptr)
                comboSync.set (u.sel[k], juce::roundToInt (sl.p[k].load()) + 1);
            else
                setF (u.par[k], sl.p[k].load());
        }
    }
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
    addAndMakeVisible (hitNowBtn);
    hitNowAtt = std::make_unique<ButtonAtt> (proc.apvts, "hitnow", hitNowBtn);
}

void MidiPanel::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat().reduced (2.0f);
    g.setColour (juce::Colour (0xff181b1f));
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
    row.removeFromLeft (20);
    hitNowBtn.setBounds (row);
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

X4Editor::X4Editor (X4Processor& p) : AudioProcessorEditor (&p), proc (p), midiPanel (p), fxPage (p), trackEditor (p)
{
    setLookAndFeel (&laf);

    addChildComponent (hostLabel);
    hostLabel.setJustificationType (juce::Justification::centredLeft);
    hostLabel.setColour (juce::Label::textColourId, juce::Colour (0xff7fd1a0));
    if (proc.canHostSync())
    {
        addAndMakeVisible (syncBtn);
        syncBtn.setClickingTogglesState (true);
        syncBtn.setToggleState (proc.hostSyncOn.load(), juce::dontSendNotification);
        syncBtn.onClick = [this] { proc.hostSyncOn = syncBtn.getToggleState(); };
    }
    addAndMakeVisible (recBtn);
    addAndMakeVisible (recBars);
    addAndMakeVisible (recDest);
    addAndMakeVisible (recLabel);
    addAndMakeVisible (recInfo);
    recLabel.setText ("RESAMPLE", juce::dontSendNotification);
    recLabel.setFont (juce::FontOptions (13.0f, juce::Font::bold));
    recInfo.setColour (juce::Label::textColourId, juce::Colour (0xffaab0b8));
    for (int b : { 1, 2, 4, 8, 16 })
        recBars.addItem (juce::String (b) + (b == 1 ? " bar" : " bars"), b);
    recBars.setSelectedId (4, juce::dontSendNotification);
    recDest.addItem ("WAV file only", 1);
    for (int t = 0; t < kTracks; ++t)
        for (int k = 0; k < kScenes; ++k)
            recDest.addItem ("-> Track " + juce::String (t + 1) + ", scene " + juce::String (k + 1), 2 + t * kScenes + k);
    recDest.setSelectedId (1, juce::dontSendNotification);   // safe default: never overwrites a scene unless chosen
    recBtn.onClick = [this] { recClicked(); };

    addAndMakeVisible (transportBtn);
    addAndMakeVisible (bpm);
    addAndMakeVisible (master);
    addAndMakeVisible (bpmLabel);
    addAndMakeVisible (masterLabel);
    addAndMakeVisible (cpuLabel);
    addAndMakeVisible (statusLabel);
    addAndMakeVisible (mem);
    addAndMakeVisible (midiBtn);
    addAndMakeVisible (projBtn);
    projBtn.onClick = [this] { projectMenu(); };

    for (int i = 0; i < kTracks; ++i)
    {
        strips[i] = std::make_unique<TrackStrip> (proc, i);
        addAndMakeVisible (*strips[i]);
    }
    addAndMakeVisible (trackEditor);
    addChildComponent (fxPage);
    addAndMakeVisible (tracksBtn);
    addAndMakeVisible (fxBtn);
    tracksBtn.setClickingTogglesState (false);
    fxBtn.setClickingTogglesState (false);
    tracksBtn.onClick = [this] { showPage (0); };
    fxBtn.onClick = [this] { showPage (1); };
    showPage (0);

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
    setResizeLimits (920, 740, 1700, 1100);
    setSize (1100, 780);

    startTimerHz (30);
}

void X4Editor::showPage (int p)
{
    pageShown = p;
    trackEditor.setVisible (p == 0);
    for (auto& s : strips)
        if (s != nullptr)
            s->setVisible (p == 0);
    fxPage.setVisible (p == 1);
    tracksBtn.setToggleState (p == 0, juce::dontSendNotification);
    fxBtn.setToggleState (p == 1, juce::dontSendNotification);
    if (midiPanel.isVisible())
        midiPanel.toFront (false);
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

    for (int i = 0; i < 4; ++i)
    {
        auto c = juce::Rectangle<float> (300.0f + (float) i * 22.0f, 24.0f, 14.0f, 14.0f);
        g.setColour (i == beat ? X4LookAndFeel::accent : juce::Colour (0xff2c323a));
        g.fillEllipse (c);
    }
    g.setColour (juce::Colours::white);
    g.setFont (juce::FontOptions (22.0f, juce::Font::bold));
    g.drawText ("X4 OUROBOROS", 16, 10, 220, 34, juce::Justification::left);
    if (proc.projectName.isNotEmpty())
    {
        g.setFont (juce::FontOptions (12.0f));
        g.setColour (juce::Colour (0xff9aa6b2));
        g.drawText (proc.projectName, 18, 40, 230, 14, juce::Justification::left);
    }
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
    hostLabel.setBounds (top.getX(), top.getY(), 210, top.getHeight());
    bpm.setBounds (top.removeFromLeft (210));
    top.removeFromLeft (14);
    masterLabel.setBounds (top.removeFromLeft (56));
    master.setBounds (top.removeFromLeft (190));

    auto second = r.removeFromTop (30);
    second.removeFromLeft (6);
    tracksBtn.setBounds (second.removeFromLeft (110).reduced (0, 1));
    second.removeFromLeft (6);
    fxBtn.setBounds (second.removeFromLeft (120).reduced (0, 1));
    second.removeFromLeft (12);
    mem.setBounds (second.removeFromLeft (300).reduced (0, 2));
    cpuLabel.setBounds (second.removeFromRight (140));
    midiBtn.setBounds (second.removeFromRight (90).reduced (0, 1));
    second.removeFromRight (6);
    projBtn.setBounds (second.removeFromRight (100).reduced (0, 1));
    statusLabel.setBounds (second.reduced (10, 0));

    auto third = r.removeFromTop (30);
    third.removeFromLeft (6);
    recLabel.setBounds (third.removeFromLeft (84));
    recBtn.setBounds (third.removeFromLeft (90).reduced (0, 1));
    third.removeFromLeft (8);
    recBars.setBounds (third.removeFromLeft (100).reduced (0, 2));
    third.removeFromLeft (8);
    recDest.setBounds (third.removeFromLeft (190).reduced (0, 2));
    third.removeFromLeft (12);
    if (proc.canHostSync())
        syncBtn.setBounds (third.removeFromRight (110).reduced (0, 1));
    recInfo.setBounds (third);

    r.removeFromTop (4);
    midiPanel.setBounds (r);
    fxPage.setBounds (r);
    trackEditor.setBounds (r.removeFromBottom (294));
    const int h = r.getHeight() / kTracks;
    for (int i = 0; i < kTracks; ++i)
        strips[i]->setBounds (r.removeFromTop (h));
}

void X4Editor::projectMenu()
{
    juce::PopupMenu m;
    m.addItem (1, "New project");
    m.addItem (2, "Open project...");
    m.addItem (3, projFile != juce::File() ? "Save  (" + projFile.getFileName() + ")" : juce::String ("Save"));
    m.addItem (4, "Save project as...");
    m.addItem (6, "Save portable copy (with samples)...");
    m.addSeparator();
    const auto recent = proc.recentProjects();
    juce::PopupMenu rm;
    for (int i = 0; i < recent.size(); ++i)
        rm.addItem (200 + i, juce::File (recent[i]).getFileNameWithoutExtension());
    if (recent.isEmpty())
        rm.addItem (1000, "(none yet)", false);
    m.addSubMenu ("Recent projects", rm);
    const auto autosave = X4Processor::appFolder().getChildFile ("autosave.x4proj");
    m.addItem (7, autosave.existsAsFile() ? "Restore autosave (" + autosave.getLastModificationTime().formatted ("%d %b %H:%M") + ")" : juce::String ("Restore autosave"), autosave.existsAsFile());
    m.addSeparator();
    m.addItem (5, "Open the projects folder");
    juce::Component::SafePointer<X4Editor> safe (this);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (projBtn), [safe, recent, autosave] (int r)
    {
        if (safe == nullptr || r == 0)
            return;
        auto& ed = *safe;
        auto folder = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("x4_ouroboros").getChildFile ("projects");
        folder.createDirectory();
        auto saveAs = [safe, folder] (bool collect)
        {
            safe->projChooser = std::make_unique<juce::FileChooser> (collect ? "Save portable copy" : "Save project", folder.getChildFile ("my project.x4proj"), "*.x4proj");
            safe->projChooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
                                            [safe, collect] (const juce::FileChooser& fc)
                                            {
                                                auto f = fc.getResult();
                                                if (safe == nullptr || f == juce::File())
                                                    return;
                                                f = f.withFileExtension ("x4proj");
                                                if (safe->proc.saveProjectTo (f, collect))
                                                    safe->projFile = f;
                                            });
        };
        if (r == 1)
        {
            ed.proc.newProject();
            ed.projFile = juce::File();
            ed.proc.statusMessage = "New project";
        }
        else if (r == 2)
        {
            ed.projChooser = std::make_unique<juce::FileChooser> ("Open project", folder, "*.x4proj");
            ed.projChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                         [safe] (const juce::FileChooser& fc)
                                         {
                                             auto f = fc.getResult();
                                             if (safe != nullptr && f != juce::File() && safe->proc.loadProjectFrom (f))
                                                 safe->projFile = f;
                                         });
        }
        else if (r == 3)
        {
            if (ed.projFile != juce::File())
                ed.proc.saveProjectTo (ed.projFile);
            else
                saveAs (false);
        }
        else if (r == 4)
            saveAs (false);
        else if (r == 6)
            saveAs (true);
        else if (r == 7)
        {
            if (ed.proc.loadProjectFrom (autosave))
            {
                ed.projFile = juce::File();
                ed.proc.projectName = "autosave (unsaved)";
            }
        }
        else if (r >= 200 && r - 200 < recent.size())
        {
            if (ed.proc.loadProjectFrom (juce::File (recent[r - 200])))
                ed.projFile = juce::File (recent[r - 200]);
        }
        else if (r == 5)
            folder.startAsProcess();
    });
}

void X4Editor::recClicked()
{
    if (proc.resampleState() != 0)
    {
        proc.cancelResample();
        return;
    }
    const int d = recDest.getSelectedId();
    const int destT = d <= 1 ? -1 : (d - 2) / kScenes, destK = d <= 1 ? -1 : (d - 2) % kScenes;
    proc.startResample (juce::jmax (1, recBars.getSelectedId()), destT, destK);
}

void X4Editor::timerCallback()
{
    proc.pollLearn();
    proc.pollResample();
    if (juce::Time::getMillisecondCounter() - lastAutosaveMs > 90000u)
    {
        lastAutosaveMs = juce::Time::getMillisecondCounter();
        proc.autosaveIfChanged();
    }
    if (shownProject != proc.projectName)
    {
        shownProject = proc.projectName;
        repaint (0, 0, 270, 60);
    }
    {
        const int st = proc.resampleState();
        recBtn.setButtonText (st == 0 ? "REC" : "CANCEL");
        recBtn.setToggleState (st != 0, juce::dontSendNotification);
        recBars.setEnabled (st == 0);
        recDest.setEnabled (st == 0);
        juce::String info;
        if (st == 1)      info = "waiting for the next bar line...";
        else if (st == 2) info = "recording  " + juce::String (juce::jmin (100, (int) (proc.resampleProgress() * 100.0f))) + " %";
        else if (st == 3) info = "saving...";
        else              info = "records the final output (after master FX), starting on a bar line";
        if (recInfo.getText() != info)
            recInfo.setText (info, juce::dontSendNotification);
    }
    if (midiPanel.isVisible())
        midiPanel.refresh();

    if (pageShown == 0)
    {
        for (auto& s : strips)
            s->refresh();
        trackEditor.refresh();
    }
    else
        fxPage.refresh();

    const bool run = proc.isRunning();
    {
        const bool hs = proc.isHostSynced();
        if (hostLabel.isVisible() != hs)
        {
            hostLabel.setVisible (hs);
            bpm.setVisible (! hs);
        }
        transportBtn.setEnabled (! hs);
        if (hs)
            hostLabel.setText ("HOST  " + juce::String (proc.hostBpmShown.load(), 1) + " BPM", juce::dontSendNotification);
    }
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
