#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include "PluginProcessor.h"
#include "NoteEditor.h"

namespace pfui
{
class LookAndFeel : public juce::LookAndFeel_V4
{
public:
    LookAndFeel();
    void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour&, bool over, bool down) override;
    void drawButtonText (juce::Graphics&, juce::TextButton&, bool over, bool down) override;
    void drawComboBox (juce::Graphics&, int w, int h, bool down, int, int, int, int, juce::ComboBox&) override;
    juce::Font getComboBoxFont (juce::ComboBox&) override;
    void positionComboBoxText (juce::ComboBox&, juce::Label&) override;
    void drawLinearSlider (juce::Graphics&, int x, int y, int w, int h, float pos, float minPos, float maxPos,
                           juce::Slider::SliderStyle, juce::Slider&) override;
    juce::Label* createSliderTextBox (juce::Slider&) override;
    juce::Font getPopupMenuFont() override;
};
}

class VocalTuneAudioProcessorEditor : public juce::AudioProcessorEditor,
                                      private juce::Timer
{
public:
    explicit VocalTuneAudioProcessorEditor (VocalTuneAudioProcessor&);
    ~VocalTuneAudioProcessorEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    void updateCaptureButton();

    VocalTuneAudioProcessor& proc;
    pfui::LookAndFeel lnf;
    NoteEditor noteEditor;

    juce::TextButton captureButton { "CAPTURE" }, clearButton { "CLEAR" },
                     undoButton { "UNDO" }, redoButton { "REDO" },
                     snapButton { "SNAP" }, correctButton { "CORRECT" }, resetButton { "RESET" },
                     correctionsButton { "CORRECTIONS" },
                     playButton { "PLAY" }, listenButton { "LISTEN" };
    juce::ComboBox keyBox, scaleBox;
    juce::Slider centerSlider, driftSlider;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> correctionsAttachment;

    juce::Image logo, titleImage, companyImage;
    juce::String statusText, infoText, warningText;
    VocalTuneAudioProcessor::Status lastStatus = VocalTuneAudioProcessor::Status::empty;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (VocalTuneAudioProcessorEditor)
};
