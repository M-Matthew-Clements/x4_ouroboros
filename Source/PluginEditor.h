#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"

class X4Editor : public juce::AudioProcessorEditor
{
public:
    explicit X4Editor (X4Processor&);
    ~X4Editor() override = default;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    X4Processor& proc;

    juce::TextButton loadBtn { "Load sample" }, trigBtn { "TRIGGER" }, stopBtn { "Stop" };
    juce::ToggleButton loopBtn { "Loop" };
    juce::Slider gain;
    juce::Label gainLabel, nameLabel;
    std::unique_ptr<juce::FileChooser> chooser;

    // Attachments must be declared after the widgets they control.
    using SliderAtt = juce::AudioProcessorValueTreeState::SliderAttachment;
    using ButtonAtt = juce::AudioProcessorValueTreeState::ButtonAttachment;
    std::unique_ptr<SliderAtt> gainAtt;
    std::unique_ptr<ButtonAtt> loopAtt;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (X4Editor)
};
