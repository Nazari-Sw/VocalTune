#include "PluginEditor.h"
#include "Style.h"
#include "BinaryData.h"

using namespace juce;
using namespace pfui;

//==============================================================================
pfui::LookAndFeel::LookAndFeel()
{
    setColour (ComboBox::backgroundColourId, colours::panelLight);
    setColour (ComboBox::textColourId, colours::text);
    setColour (ComboBox::outlineColourId, colours::outline);
    setColour (ComboBox::arrowColourId, colours::teal);
    setColour (PopupMenu::backgroundColourId, colours::panel);
    setColour (PopupMenu::textColourId, colours::text);
    setColour (PopupMenu::highlightedBackgroundColourId, colours::blue);
    setColour (PopupMenu::highlightedTextColourId, colours::text);
    setColour (TextButton::textColourOffId, colours::text);
    setColour (TextButton::textColourOnId, colours::text);
    setColour (Slider::textBoxTextColourId, colours::text);
    setColour (Slider::textBoxOutlineColourId, Colours::transparentBlack);
    setColour (Slider::textBoxBackgroundColourId, Colours::transparentBlack);
    setColour (Slider::textBoxHighlightColourId, colours::blue);
    setColour (Label::textWhenEditingColourId, colours::text);
    setColour (TextEditor::backgroundColourId, colours::panelLight);
    setColour (TextEditor::textColourId, colours::text);
    setColour (TextEditor::focusedOutlineColourId, colours::teal);
    setColour (TooltipWindow::backgroundColourId, colours::panelLight);
    setColour (TooltipWindow::textColourId, colours::text);
    setColour (TooltipWindow::outlineColourId, colours::outline);
}

void pfui::LookAndFeel::drawButtonBackground (Graphics& g, Button& b, const Colour&, bool over, bool down)
{
    auto r = b.getLocalBounds().toFloat().reduced (0.5f);
    const bool on = b.getToggleState();
    const bool isCapture = b.getProperties()["capture"];
    const float alpha = b.isEnabled() ? 1.0f : 0.4f;

    if (on && isCapture)
        g.setColour (colours::record.withAlpha ((down ? 0.8f : 1.0f) * alpha));
    else if (on)
        g.setGradientFill (brandGradient (r, alpha));
    else
        g.setColour ((over ? colours::panelLight.brighter (0.08f) : colours::panelLight).withAlpha (alpha));
    g.fillRoundedRectangle (r, 6.0f);

    g.setColour ((on ? colours::text.withAlpha (0.25f) : (over ? colours::teal.withAlpha (0.7f) : colours::outline)).withMultipliedAlpha (alpha));
    g.drawRoundedRectangle (r, 6.0f, 1.0f);
}

void pfui::LookAndFeel::drawButtonText (Graphics& g, TextButton& b, bool, bool)
{
    auto r = b.getLocalBounds();
    const bool isCapture = b.getProperties()["capture"];
    g.setColour (colours::text.withAlpha (b.isEnabled() ? 1.0f : 0.4f));
    g.setFont (makeFont (12.0f, true));
    if (isCapture)
    {
        auto dot = r.removeFromLeft (r.getHeight()).toFloat().withSizeKeepingCentre (9.0f, 9.0f).translated (6.0f, 0.0f);
        g.setColour (b.getToggleState() ? colours::text : colours::record);
        g.fillEllipse (dot);
        g.setColour (colours::text);
        g.drawText (b.getButtonText(), r.withTrimmedRight (6), Justification::centred);
        return;
    }
    if (b.getProperties()["play"])
    {
        const bool stop = b.getToggleState();
        auto icon = r.removeFromLeft (r.getHeight()).toFloat().withSizeKeepingCentre (10.0f, 10.0f).translated (8.0f, 0.0f);
        if (stop) g.fillRect (icon.reduced (0.5f));
        else { Path p; p.addTriangle (icon.getX(), icon.getY(), icon.getRight(), icon.getCentreY(), icon.getX(), icon.getBottom()); g.fillPath (p); }
        g.drawText (b.getButtonText(), r.withTrimmedRight (6), Justification::centred);
        return;
    }
    g.drawText (b.getButtonText(), r, Justification::centred);
}

void pfui::LookAndFeel::drawComboBox (Graphics& g, int w, int h, bool, int, int, int, int, ComboBox& box)
{
    auto r = Rectangle<float> (0.0f, 0.0f, (float) w, (float) h).reduced (0.5f);
    g.setColour (box.findColour (ComboBox::backgroundColourId));
    g.fillRoundedRectangle (r, 6.0f);
    g.setColour (box.hasKeyboardFocus (false) ? colours::teal : colours::outline);
    g.drawRoundedRectangle (r, 6.0f, 1.0f);

    Path arrow;
    const float cx = (float) w - 16.0f, cy = (float) h * 0.5f;
    arrow.startNewSubPath (cx - 4.5f, cy - 2.0f);
    arrow.lineTo (cx, cy + 2.5f);
    arrow.lineTo (cx + 4.5f, cy - 2.0f);
    g.setColour (colours::teal);
    g.strokePath (arrow, PathStrokeType (1.8f, PathStrokeType::curved, PathStrokeType::rounded));
}

Font pfui::LookAndFeel::getComboBoxFont (ComboBox&) { return makeFont (13.0f); }
Font pfui::LookAndFeel::getPopupMenuFont()          { return makeFont (13.0f); }

void pfui::LookAndFeel::positionComboBoxText (ComboBox& box, Label& label)
{
    label.setBounds (8, 0, box.getWidth() - 28, box.getHeight());
    label.setFont (getComboBoxFont (box));
}

void pfui::LookAndFeel::drawLinearSlider (Graphics& g, int x, int y, int w, int h, float pos, float, float,
                                          Slider::SliderStyle, Slider& s)
{
    const float cy = (float) y + (float) h * 0.5f;
    auto track = Rectangle<float> ((float) x, cy - 2.5f, (float) w, 5.0f);
    g.setColour (colours::panelLight);
    g.fillRoundedRectangle (track, 2.5f);
    auto fill = track.withRight (pos);
    g.setGradientFill (brandGradient (track, s.isEnabled() ? 1.0f : 0.4f));
    g.fillRoundedRectangle (fill, 2.5f);
    g.setColour (colours::text);
    g.fillEllipse (pos - 6.0f, cy - 6.0f, 12.0f, 12.0f);
    g.setColour (colours::outline);
    g.drawEllipse (pos - 6.0f, cy - 6.0f, 12.0f, 12.0f, 1.0f);
}

Label* pfui::LookAndFeel::createSliderTextBox (Slider& s)
{
    auto* l = LookAndFeel_V4::createSliderTextBox (s);
    l->setFont (makeFont (12.5f));
    l->setColour (Label::outlineColourId, Colours::transparentBlack);
    l->setColour (Label::backgroundColourId, Colours::transparentBlack);
    l->setJustificationType (Justification::centredRight);
    return l;
}

//==============================================================================
VocalTuneAudioProcessorEditor::VocalTuneAudioProcessorEditor (VocalTuneAudioProcessor& p)
    : AudioProcessorEditor (&p), proc (p), noteEditor (p)
{
    setLookAndFeel (&lnf);
    logo         = ImageCache::getFromMemory (BinaryData::logo_png, BinaryData::logo_pngSize);
    titleImage   = ImageCache::getFromMemory (BinaryData::title_vocaltune_png, BinaryData::title_vocaltune_pngSize);
    companyImage = ImageCache::getFromMemory (BinaryData::title_nazari_png, BinaryData::title_nazari_pngSize);

    addAndMakeVisible (noteEditor);
    noteEditor.onInfoChanged = [this] (const String& s)
    {
        if (s != infoText) { infoText = s; repaint (getLocalBounds().removeFromBottom (28)); }
    };

    captureButton.getProperties().set ("capture", true);
    captureButton.setClickingTogglesState (false);
    captureButton.setTooltip ("Record what FL Studio plays into Vocal Tune. Press again to analyze.");
    captureButton.onClick = [this]
    {
        if (proc.getStatus() == VocalTuneAudioProcessor::Status::capturing) proc.stopCapture();
        else proc.startCapture();
        updateCaptureButton();
    };

    clearButton.setTooltip ("Remove the captured audio and all edits");
    clearButton.onClick = [this]
    {
        AlertWindow::showOkCancelBox (MessageBoxIconType::QuestionIcon, "Clear Vocal Tune",
                                      "Remove the captured audio and all pitch edits?", "Clear", "Cancel", this,
                                      ModalCallbackFunction::create ([this] (int r) { if (r == 1) proc.clearAll(); }));
    };

    playButton.getProperties().set ("play", true);
    playButton.setTooltip ("Play the corrected vocal inside the plugin (Space). Click the time ruler to choose where it starts.");
    playButton.onClick = [this] { noteEditor.togglePlay(); };
    listenButton.setClickingTogglesState (true);
    listenButton.setToggleState (true, dontSendNotification);
    listenButton.setTooltip ("Hear a note while you click and drag it");
    listenButton.onClick = [this] { noteEditor.listenOnClick = listenButton.getToggleState(); };

    undoButton.onClick = [this] { noteEditor.undo(); };
    redoButton.onClick = [this] { noteEditor.redo(); };
    undoButton.setTooltip ("Undo (Ctrl+Z)");
    redoButton.setTooltip ("Redo (Ctrl+Shift+Z)");

    // Tonalidad y escala
    const StringArray keys { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    keyBox.addItemList (keys, 1);
    keyBox.setSelectedItemIndex (proc.key.load(), dontSendNotification);
    keyBox.onChange = [this] { proc.key = keyBox.getSelectedItemIndex(); noteEditor.repaint(); };
    for (int i = 0; i < (int) pf::scales::all().size(); ++i)
        scaleBox.addItem (pf::scales::all()[(size_t) i].name, i + 1);
    scaleBox.setSelectedItemIndex (proc.scale.load(), dontSendNotification);
    scaleBox.onChange = [this] { proc.scale = scaleBox.getSelectedItemIndex(); noteEditor.repaint(); };
    keyBox.setTooltip ("Key used by Snap, double-click and Correct");
    scaleBox.setTooltip ("Scale used by Snap, double-click and Correct");

    snapButton.setClickingTogglesState (true);
    snapButton.setToggleState (true, dontSendNotification);
    snapButton.setTooltip ("Dragged notes snap to the scale (hold Alt to move freely)");
    snapButton.onClick = [this] { noteEditor.snapEnabled = snapButton.getToggleState(); };

    for (auto* s : { &centerSlider, &driftSlider })
    {
        addAndMakeVisible (s);   // primero, para que el cuadro de texto use este LookAndFeel
        s->setSliderStyle (Slider::LinearHorizontal);
        s->setTextBoxStyle (Slider::TextBoxRight, false, 46, 20);
        s->setRange (0.0, 100.0, 1.0);
        s->setTextValueSuffix (" %");
    }
    centerSlider.setValue (100.0, dontSendNotification);
    driftSlider.setValue (0.0, dontSendNotification);
    centerSlider.setTooltip ("How much each note's center moves to the nearest scale note");
    driftSlider.setTooltip ("How much vibrato and pitch drift is flattened");

    correctButton.setTooltip ("Tune the notes where they are now (your moved notes stay moved): selected notes, or all if none is selected. Esc = deselect");
    correctButton.onClick = [this] { noteEditor.correctPitch ((float) centerSlider.getValue() / 100.0f,
                                                              (float) driftSlider.getValue() / 100.0f); };
    resetButton.setTooltip ("Restore the selected notes (or all) to the original recording");
    resetButton.onClick = [this] { noteEditor.resetSelected(); };

    correctionsButton.setClickingTogglesState (true);
    correctionsButton.setTooltip ("A/B: hear the corrected vocal (on) or the original (off)");
    correctionsAttachment = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, "corrections", correctionsButton);

    for (auto* c : std::initializer_list<Component*> { &captureButton, &clearButton, &playButton, &listenButton, &undoButton, &redoButton,
                                                       &keyBox, &scaleBox, &snapButton, &correctButton, &resetButton,
                                                       &correctionsButton })
        addAndMakeVisible (c);

    setResizable (true, true);
    setResizeLimits (960, 600, 2400, 1600);
    setSize (1180, 740);
    updateCaptureButton();
    startTimerHz (30);
}

VocalTuneAudioProcessorEditor::~VocalTuneAudioProcessorEditor()
{
    stopTimer();
    setLookAndFeel (nullptr);
}

void VocalTuneAudioProcessorEditor::updateCaptureButton()
{
    using Status = VocalTuneAudioProcessor::Status;
    const auto st = proc.getStatus();
    captureButton.setToggleState (st == Status::capturing, dontSendNotification);
    captureButton.setButtonText (st == Status::capturing ? "STOP CAPTURE" : "CAPTURE");
    captureButton.setEnabled (st != Status::analyzing);

    const bool ready = st == Status::ready;
    const bool previewing = proc.isPreviewing();
    playButton.setButtonText (previewing ? "STOP" : "PLAY");
    const bool sel = noteEditor.hasSelection();
    correctButton.setButtonText (sel ? "CORRECT SEL." : "CORRECT ALL");
    resetButton.setButtonText (sel ? "RESET SEL." : "RESET ALL");
    playButton.setToggleState (previewing, dontSendNotification);
    for (auto* c : std::initializer_list<Component*> { &undoButton, &redoButton, &correctButton, &resetButton, &playButton })
        c->setEnabled (ready);
    clearButton.setEnabled (st != Status::empty);

    String s;
    switch (st)
    {
        case Status::empty:     s = "No audio captured"; break;
        case Status::capturing: s = "Capturing..."; break;
        case Status::analyzing: s = "Analyzing..."; break;
        case Status::ready:
            if (auto a = proc.getAnalysis())
                s = String ((int) a->notes.size()) + " notes" + String::fromUTF8 ("  \xc2\xb7  ")
                    + String (a->lengthSeconds(), 1) + " s captured";
            break;
    }
    if (s != statusText) { statusText = s; repaint(); }
}

void VocalTuneAudioProcessorEditor::timerCallback()
{
    noteEditor.refresh();

    if (proc.getStatus() != lastStatus || proc.getStatus() == VocalTuneAudioProcessor::Status::ready)
    {
        lastStatus = proc.getStatus();
        updateCaptureButton();
    }

    String w;
    if (proc.uiCaptureOverflow.load())          w = "Capture limit reached (30 min)";
    else if (proc.uiSampleRateMismatch.load())  w = "Sample rate changed since capture: clear and capture again";
    else if (proc.uiNoTimeInfo.load() && proc.getStatus() == VocalTuneAudioProcessor::Status::capturing)
                                                w = "The host is not sending its playback position";
    if (w != warningText) { warningText = w; repaint (getLocalBounds().removeFromBottom (28)); }
}

//==============================================================================
void VocalTuneAudioProcessorEditor::paint (Graphics& g)
{
    g.fillAll (colours::background);

    // Cabecera (mismo diseño que los demás plugins de Nazari Software)
    auto header = getLocalBounds().removeFromTop (72).toFloat();
    g.setGradientFill (ColourGradient (colours::panel, 0, 0, colours::background, 0, header.getBottom(), false));
    g.fillRect (header);
    g.setGradientFill (brandGradient (header.withHeight (2.0f).withY (header.getBottom() - 2.0f)));
    g.fillRect (header.withHeight (2.0f).withY (header.getBottom() - 2.0f));

    const auto drawTitle = [&g] (const Image& img, float x, float y, float h, bool alignRight)
    {
        if (! img.isValid()) return;
        const float w = h * (float) img.getWidth() / (float) img.getHeight();
        g.drawImage (img, Rectangle<float> (alignRight ? x - w : x, y, w, h), RectanglePlacement::stretchToFit);
    };

    drawTitle (titleImage, 22.0f, 13.0f, 30.0f, false);
    g.setColour (colours::textDim);
    g.setFont (makeFont (11.5f, true));
    g.drawText ("PITCH  EDITOR", Rectangle<int> (23, 48, 300, 16), Justification::centredLeft);

    const float logoSize = 52.0f;
    const float logoX = (float) getWidth() - 20.0f - logoSize;
    if (logo.isValid())
        g.drawImage (logo, Rectangle<float> (logoX, 10.0f, logoSize, logoSize), RectanglePlacement::centred);

    const float textRight = logoX - 14.0f;
    auto pill = Rectangle<float> (textRight - 52.0f, 13.0f, 52.0f, 20.0f);
    g.setGradientFill (brandGradient (pill));
    g.fillRoundedRectangle (pill, 10.0f);
    g.setColour (colours::text);
    g.setFont (makeFont (11.5f, true));
    g.drawText ("VST3", pill, Justification::centred);
    drawTitle (companyImage, textRight, 41.0f, 15.0f, true);

    // Barra de herramientas
    g.setColour (colours::text);
    g.setFont (makeFont (13.0f, true));
    g.drawText (statusText, Rectangle<int> (listenButton.getRight() + 16, 84, jmax (0, undoButton.getX() - listenButton.getRight() - 24), 32), Justification::centredLeft);

    g.setColour (colours::textDim);
    g.setFont (makeFont (11.5f, true));
    const auto label = [&g] (const Component& c, const char* text, int width)
    {
        g.drawText (text, Rectangle<int> (c.getX() - width - 6, c.getY(), width, c.getHeight()), Justification::centredRight);
    };
    label (keyBox, "KEY", 30);
    label (centerSlider, "CENTER", 52);
    label (driftSlider, "DRIFT", 42);

    // Pie
    auto footer = getLocalBounds().removeFromBottom (28).reduced (20, 0);
    g.setColour (colours::outline);
    g.drawHorizontalLine (getHeight() - 28, 20.0f, (float) getWidth() - 20.0f);
    g.setColour (colours::textDim);
    g.setFont (makeFont (11.5f));
    g.drawText (String::fromUTF8 ("Vocal Tune VST3 v" JucePlugin_VersionString "  \xc2\xb7  \xc2\xa9 2026 Nazari Software"),
                footer, Justification::centredLeft);
    if (warningText.isNotEmpty())
    {
        g.setColour (colours::purple.brighter (0.4f));
        g.drawText (warningText, footer, Justification::centredRight);
    }
    else if (infoText.isNotEmpty())
    {
        g.setColour (colours::text);
        g.setFont (makeFont (12.0f, true));
        g.drawText (infoText, footer, Justification::centredRight);
    }
    else
    {
        g.drawText (String::fromUTF8 ("Space = play \xc2\xb7 Click ruler = play from there \xc2\xb7 Drag notes \xc2\xb7 Alt = no snap \xc2\xb7 Double-click = snap \xc2\xb7 Ctrl+wheel = zoom"),
                    footer, Justification::centredRight);
    }
}

void VocalTuneAudioProcessorEditor::resized()
{
    const int w = getWidth();

    // Fila 1: captura y estado
    int y = 84, h = 32;
    captureButton.setBounds (20, y, 140, h);
    clearButton.setBounds (168, y, 70, h);
    playButton.setBounds (254, y, 84, h);
    listenButton.setBounds (344, y, 76, h);
    correctionsButton.setBounds (w - 20 - 130, y, 130, h);
    redoButton.setBounds (correctionsButton.getX() - 16 - 64, y, 64, h);
    undoButton.setBounds (redoButton.getX() - 6 - 64, y, 64, h);

    // Fila 2: escala y corrección
    y = 124;
    keyBox.setBounds (56, y, 70, h);
    scaleBox.setBounds (134, y, 160, h);
    snapButton.setBounds (302, y, 64, h);

    resetButton.setBounds (w - 20 - 92, y, 92, h);
    correctButton.setBounds (resetButton.getX() - 8 - 112, y, 112, h);
    const int sliderW = jlimit (110, 220, (correctButton.getX() - 14 - 440 - 50) / 2);
    driftSlider.setBounds (correctButton.getX() - 14 - sliderW, y, sliderW, h);
    centerSlider.setBounds (driftSlider.getX() - 50 - sliderW, y, sliderW, h);

    noteEditor.setBounds (20, 168, w - 40, getHeight() - 168 - 36);
}
