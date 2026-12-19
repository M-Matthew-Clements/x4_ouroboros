#include "PluginEditor.h"

X4Editor::X4Editor (X4Processor& p) : AudioProcessorEditor (&p), proc (p)
{
    setSize (520, 340);

    for (auto* b : { &loadBtn, &trigBtn, &stopBtn })
        addAndMakeVisible (*b);
    addAndMakeVisible (loopBtn);
    addAndMakeVisible (gain);
    addAndMakeVisible (gainLabel);
    addAndMakeVisible (nameLabel);

    trigBtn.setColour (juce::TextButton::buttonColourId, juce::Colour (0xffff6a13));
    trigBtn.setColour (juce::TextButton::textColourOffId, juce::Colours::black);

    gain.setSliderStyle (juce::Slider::LinearHorizontal);
    gain.setTextBoxStyle (juce::Slider::TextBoxRight, false, 80, 28);
    gain.setTextValueSuffix (" dB");
    gainLabel.setText ("Gain", juce::dontSendNotification);
    gainLabel.setColour (juce::Label::textColourId, juce::Colours::white);

    nameLabel.setColour (juce::Label::textColourId, juce::Colours::lightgrey);
    nameLabel.setText (proc.getSampleName().isEmpty() ? "No sample loaded" : proc.getSampleName(),
                       juce::dontSendNotification);

    gainAtt = std::make_unique<SliderAtt> (proc.apvts, "gain", gain);
    loopAtt = std::make_unique<ButtonAtt> (proc.apvts, "loop", loopBtn);

    trigBtn.onClick = [this] { proc.trigger(); };
    stopBtn.onClick = [this] { proc.stop(); };

    loadBtn.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser> ("Choose a sample", juce::File(),
                                                       "*.wav;*.aif;*.aiff;*.flac");
        juce::Component::SafePointer<X4Editor> safe (this);
        chooser->launchAsync (juce::FileBrowserComponent::openMode
                                  | juce::FileBrowserComponent::canSelectFiles,
                              [safe] (const juce::FileChooser& fc)
                              {
                                  const auto f = fc.getResult();
                                  if (safe == nullptr || f == juce::File())
                                      return;
                                  if (safe->proc.loadSample (f))
                                      safe->nameLabel.setText (f.getFileName(), juce::dontSendNotification);
                                  else
                                      safe->nameLabel.setText ("Could not load that file",
                                                               juce::dontSendNotification);
                              });
    };
}

void X4Editor::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff15171a));
    g.setColour (juce::Colour (0xffff6a13));
    g.fillRect (0, 0, getWidth(), 4);
    g.setColour (juce::Colours::white);
    g.setFont (juce::FontOptions (22.0f, juce::Font::bold));
    g.drawText ("X4 OUROBOROS  -  stage 0", 16, 12, getWidth() - 32, 30, juce::Justification::left);
}

void X4Editor::resized()
{
    auto r = getLocalBounds().reduced (16);
    r.removeFromTop (36);

    auto top = r.removeFromTop (56);
    loadBtn.setBounds (top.removeFromLeft (160));
    top.removeFromLeft (12);
    nameLabel.setBounds (top);

    r.removeFromTop (12);
    trigBtn.setBounds (r.removeFromTop (110));

    r.removeFromTop (12);
    auto row = r.removeFromTop (56);
    stopBtn.setBounds (row.removeFromLeft (120));
    row.removeFromLeft (12);
    loopBtn.setBounds (row.removeFromLeft (100));

    r.removeFromTop (12);
    auto gr = r.removeFromTop (44);
    gainLabel.setBounds (gr.removeFromLeft (60));
    gain.setBounds (gr);
}
