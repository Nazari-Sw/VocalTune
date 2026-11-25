#include "NoteEditor.h"
#include "Style.h"

using namespace juce;
using namespace pfui;

namespace
{
    constexpr float lowestMidi = 24.0f, highestMidi = 108.0f;

    String centsText (float midi)
    {
        const int nearest = (int) std::lround (midi);
        const int cents = (int) std::lround ((midi - (float) nearest) * 100.0f);
        return String (pf::noteName (nearest)) + "  " + (cents >= 0 ? "+" : "") + String (cents) + " ct";
    }

    bool isBlackKey (int midi) { const int pc = ((midi % 12) + 12) % 12; return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10; }
}

//==============================================================================
NoteEditor::NoteEditor (VocalTuneAudioProcessor& p) : proc (p)
{
    setWantsKeyboardFocus (true);
    for (auto* sb : { &hScroll, &vScroll })
    {
        sb->setAutoHide (false);
        sb->addListener (this);
        sb->setColour (ScrollBar::thumbColourId, colours::outline.brighter (0.3f));
        sb->setColour (ScrollBar::trackColourId, colours::panel);
        addAndMakeVisible (sb);
    }
    reload();
}

NoteEditor::~NoteEditor()
{
    hScroll.removeListener (this);
    vScroll.removeListener (this);
}

//==============================================================================
Rectangle<int> NoteEditor::plotArea() const
{
    return getLocalBounds().withTrimmedLeft (keyboardWidth).withTrimmedTop (rulerHeight)
                           .withTrimmedRight (scrollSize).withTrimmedBottom (scrollSize);
}

float NoteEditor::xForTime (double s) const   { return (float) plotArea().getX() + (float) ((s - viewStart) * pxPerSecond); }
double NoteEditor::timeForX (float x) const   { return viewStart + (double) (x - (float) plotArea().getX()) / pxPerSecond; }
float NoteEditor::yForMidi (float m) const    { return (float) plotArea().getY() + (viewTopMidi - m) * semitonePx; }
float NoteEditor::midiForY (float y) const    { return viewTopMidi - (y - (float) plotArea().getY()) / semitonePx; }

double NoteEditor::frameTime (int frame) const
{
    return ((double) data->startSample + (double) frame * data->hop) / data->sampleRate;
}

double NoteEditor::noteStartTime (int n) const
{
    return frameTime (data->notes[(size_t) n].startFrame) - 0.5 * data->hop / data->sampleRate;
}

double NoteEditor::noteEndTime (int n) const
{
    return frameTime (data->notes[(size_t) n].endFrame) - 0.5 * data->hop / data->sampleRate;
}

float NoteEditor::blobThickness (int frame) const
{
    const float db = data->frames[(size_t) frame].rmsDb;
    const float norm = jlimit (0.0f, 1.0f, (db - (maxRmsDb - 45.0f)) / 45.0f);
    return 1.5f + std::pow (norm, 1.3f) * semitonePx * 0.75f;
}

Rectangle<float> NoteEditor::noteBounds (int n) const
{
    const auto& nt = data->notes[(size_t) n];
    const float yc = yForMidi (nt.centerMidi + edits[(size_t) n].shift);
    const float h = jmax (semitonePx * 0.5f, 6.0f);
    return Rectangle<float>::leftTopRightBottom (xForTime (noteStartTime (n)), yc - h,
                                                 xForTime (noteEndTime (n)), yc + h);
}

int NoteEditor::noteAt (Point<float> p) const
{
    if (data == nullptr) return -1;
    const double t = timeForX (p.x);
    for (int n = (int) data->notes.size() - 1; n >= 0; --n)
    {
        if (t < noteStartTime (n) || t > noteEndTime (n)) continue;
        const auto& nt = data->notes[(size_t) n];
        const float yc = yForMidi (nt.centerMidi + edits[(size_t) n].shift);
        const int frame = jlimit (nt.startFrame, nt.endFrame - 1,
                                  (int) std::lround ((t * data->sampleRate - (double) data->startSample) / data->hop));
        const float reach = jmax (blobThickness (frame) + 3.0f, semitonePx * 0.5f);
        if (std::abs (p.y - yc) <= reach) return n;
    }
    return -1;
}

//==============================================================================
void NoteEditor::reload()
{
    const auto newData = proc.getAnalysis();
    const bool firstData = data == nullptr && newData != nullptr;
    data = newData;
    edits = proc.getEdits();
    lastVersion = proc.getDataVersion();

    if (data == nullptr) { edits.clear(); selection.clear(); hovered = -1; updateScrollBars(); repaint(); return; }
    edits.resize (data->notes.size());

    maxRmsDb = -60.0f;
    for (auto& f : data->frames) if (f.voiced) maxRmsDb = jmax (maxRmsDb, f.rmsDb);

    selection.erase (std::remove_if (selection.begin(), selection.end(),
                                     [this] (int i) { return i >= (int) data->notes.size(); }), selection.end());
    if (hovered >= (int) data->notes.size()) hovered = -1;

    if (firstData) { if (plotArea().getWidth() > 100) zoomToFit(); else needsFit = true; }
    updateScrollBars();
    repaint();
}

void NoteEditor::refresh()
{
    if (proc.getDataVersion() != lastVersion || proc.getAnalysis() != data)
        reload();

    const auto status = proc.getStatus();
    const bool busy = status == VocalTuneAudioProcessor::Status::analyzing || status == VocalTuneAudioProcessor::Status::capturing;
    const float progress = proc.uiAnalysisProgress.load();
    bool needsRepaint = busy && (! exactlyEqual (progress, lastProgress) || status == VocalTuneAudioProcessor::Status::capturing);
    needsRepaint |= busy != lastAnalyzing;
    lastAnalyzing = busy;
    lastProgress = progress;

    const int64_t ph = proc.uiPlayheadSample.load();
    if (ph != lastPlayhead)
    {
        lastPlayhead = ph;
        needsRepaint = true;

        // Sigue el cursor de reproducción
        if (proc.uiPlaying.load() && dragNote < 0)
        {
            const double t = (double) ph / proc.getHostSampleRate();
            const double visible = plotArea().getWidth() / pxPerSecond;
            if (t > viewStart + visible * 0.95 || t < viewStart)
            {
                viewStart = t - visible * 0.05;
                updateScrollBars();
            }
        }
    }

    if (needsRepaint) repaint();
}

void NoteEditor::zoomToFit()
{
    if (data == nullptr) return;
    const auto plot = plotArea();
    const double t0 = (double) data->startSample / data->sampleRate;
    const double len = jmax (1.0, data->lengthSeconds());
    pxPerSecond = jlimit (10.0, 600.0, (plot.getWidth() - 40) / len);
    viewStart = t0 - 20.0 / pxPerSecond;

    float lo = 127.0f, hi = 0.0f;
    for (auto& n : data->notes) { lo = jmin (lo, n.centerMidi); hi = jmax (hi, n.centerMidi); }
    if (lo > hi) { lo = 55.0f; hi = 72.0f; }
    semitonePx = jlimit (9.0f, 26.0f, (float) plot.getHeight() / (hi - lo + 10.0f));
    const float visible = (float) plot.getHeight() / semitonePx;
    viewTopMidi = jlimit (lowestMidi + visible, highestMidi, 0.5f * (lo + hi) + 0.5f * visible);
}

void NoteEditor::updateScrollBars()
{
    const auto plot = plotArea();
    double t0 = 0.0, t1 = 30.0;
    if (data != nullptr)
    {
        t0 = (double) data->startSample / data->sampleRate;
        t1 = t0 + data->lengthSeconds();
    }
    const double visible = plot.getWidth() / pxPerSecond;
    const double lo = jmin (t0 - 2.0, viewStart), hi = jmax (t1 + 2.0, viewStart + visible);
    hScroll.setRangeLimits (lo, hi, dontSendNotification);
    hScroll.setCurrentRange (viewStart, visible, dontSendNotification);

    const float visibleSemis = (float) plot.getHeight() / semitonePx;
    vScroll.setRangeLimits (0.0, highestMidi - lowestMidi, dontSendNotification);
    vScroll.setCurrentRange (highestMidi - viewTopMidi, visibleSemis, dontSendNotification);
}

void NoteEditor::scrollBarMoved (ScrollBar* sb, double newStart)
{
    if (sb == &hScroll) viewStart = newStart;
    else                viewTopMidi = highestMidi - (float) newStart;
    repaint();
}

void NoteEditor::resized()
{
    const auto b = getLocalBounds();
    hScroll.setBounds (keyboardWidth, b.getBottom() - scrollSize, b.getWidth() - keyboardWidth - scrollSize, scrollSize);
    vScroll.setBounds (b.getRight() - scrollSize, rulerHeight, scrollSize, b.getHeight() - rulerHeight - scrollSize);
    if (needsFit && data != nullptr && plotArea().getWidth() > 100) { zoomToFit(); needsFit = false; }
    updateScrollBars();
}

//==============================================================================
void NoteEditor::paint (Graphics& g)
{
    g.fillAll (colours::background);
    const auto plot = plotArea();

    {
        Graphics::ScopedSaveState ss (g);
        g.reduceClipRegion (plot);
        paintGrid (g, plot);
        if (data != nullptr) paintNotes (g, plot);

        // Cursor de reproducción
        const double phT = (double) proc.uiPlayheadSample.load() / proc.getHostSampleRate();
        const float px = xForTime (phT);
        if (px >= (float) plot.getX() && px <= (float) plot.getRight())
        {
            g.setColour (colours::teal.withAlpha (0.9f));
            g.drawVerticalLine ((int) px, (float) plot.getY(), (float) plot.getBottom());
        }

        if (data != nullptr && playCursor >= 0.0)
        {
            const float cx = xForTime (playCursor);
            g.setColour (colours::purple.brighter (0.3f).withAlpha (0.8f));
            const float dash[] = { 3.0f, 3.0f };
            g.drawDashedLine (Line<float> (cx, (float) plot.getY(), cx, (float) plot.getBottom()), dash, 2, 1.0f);
        }

        if (rubberBanding)
        {
            g.setColour (colours::teal.withAlpha (0.12f));
            g.fillRect (rubberBand);
            g.setColour (colours::teal.withAlpha (0.7f));
            g.drawRect (rubberBand, 1.0f);
        }

        paintOverlay (g, plot);
    }

    paintKeyboard (g);
    paintRuler (g);

    g.setColour (colours::panel);
    g.fillRect (getLocalBounds().removeFromBottom (scrollSize).removeFromLeft (keyboardWidth));
    g.fillRect (getLocalBounds().removeFromTop (rulerHeight).removeFromRight (scrollSize));
    g.setColour (colours::outline);
    g.drawRect (getLocalBounds(), 1);
}

void NoteEditor::paintGrid (Graphics& g, Rectangle<int> plot)
{
    const int key = proc.key.load(), scaleIndex = proc.scale.load();
    const int top = (int) std::ceil (viewTopMidi) + 1;
    const int bottom = (int) std::floor (midiForY ((float) plot.getBottom())) - 1;

    for (int m = bottom; m <= top; ++m)
    {
        const float y0 = yForMidi ((float) m + 0.5f), y1 = yForMidi ((float) m - 0.5f);
        const bool inScale = pf::scales::contains (key, scaleIndex, m);
        g.setColour (inScale ? (isBlackKey (m) ? colours::panel.darker (0.12f) : colours::panel) : colours::background);
        g.fillRect (Rectangle<float> ((float) plot.getX(), y0, (float) plot.getWidth(), y1 - y0));
        g.setColour (colours::outline.withAlpha (((m % 12) + 12) % 12 == 0 ? 0.9f : 0.3f));
        g.drawHorizontalLine ((int) y1, (float) plot.getX(), (float) plot.getRight());
    }

    // Líneas de tiempo
    static const double steps[] = { 0.1, 0.25, 0.5, 1.0, 2.0, 5.0, 10.0, 15.0, 30.0, 60.0 };
    double step = 60.0;
    for (auto s : steps) if (s * pxPerSecond >= 70.0) { step = s; break; }
    const double tEnd = timeForX ((float) plot.getRight());
    for (double t = std::floor (viewStart / step) * step; t <= tEnd; t += step)
    {
        g.setColour (colours::outline.withAlpha (0.45f));
        g.drawVerticalLine ((int) xForTime (t), (float) plot.getY(), (float) plot.getBottom());
    }
}

void NoteEditor::paintNotes (Graphics& g, Rectangle<int> plot)
{
    const double tLeft = timeForX ((float) plot.getX() - 10.0f), tRight = timeForX ((float) plot.getRight() + 10.0f);
    const double framesPerPx = data->sampleRate / data->hop / pxPerSecond;
    const int stepFrames = jmax (1, (int) (framesPerPx * 1.5));

    for (int n = 0; n < (int) data->notes.size(); ++n)
    {
        if (noteEndTime (n) < tLeft || noteStartTime (n) > tRight) continue;

        const auto& nt = data->notes[(size_t) n];
        const auto& e = edits[(size_t) n];
        const float yc = yForMidi (nt.centerMidi + e.shift);
        const float xs = xForTime (noteStartTime (n)), xe = xForTime (noteEndTime (n));
        const bool selected = std::find (selection.begin(), selection.end(), n) != selection.end();

        // Posición original (fantasma) si la nota se movió
        if (std::abs (e.shift) > 0.01f)
        {
            const float yo = yForMidi (nt.centerMidi);
            g.setColour (colours::textDim.withAlpha (0.35f));
            const float dash[] = { 4.0f, 4.0f };
            g.drawDashedLine (Line<float> (xs, yo, xe, yo), dash, 2, 1.0f);
        }

        // Blob: grosor según el nivel
        Path blob;
        std::vector<Point<float>> bottomPts;
        bool started = false;
        for (int f = nt.startFrame; f < nt.endFrame; f += stepFrames)
        {
            float h = 0.0f;
            for (int j = f; j < jmin (nt.endFrame, f + stepFrames); ++j) h = jmax (h, blobThickness (j));
            const float x = jlimit (xs, xe, xForTime (frameTime (f)));
            if (! started) { blob.startNewSubPath (xs, yc - h * 0.5f); started = true; }
            blob.lineTo (x, yc - h);
            bottomPts.push_back ({ x, yc + h });
        }
        if (! started) continue;
        blob.lineTo (xe, yc - 1.0f);
        blob.lineTo (xe, yc + 1.0f);
        for (auto it = bottomPts.rbegin(); it != bottomPts.rend(); ++it) blob.lineTo (*it);
        blob.lineTo (xs, yc + 1.0f);
        blob.closeSubPath();
        blob = blob.createPathWithRoundedCorners (3.0f);

        const float alpha = selected ? 0.95f : (n == hovered ? 0.75f : 0.55f);
        g.setGradientFill (ColourGradient (colours::teal.withAlpha (alpha), xs, yc,
                                           colours::purple.withAlpha (alpha), jmax (xe, xs + 1.0f), yc, false));
        g.fillPath (blob);
        g.setColour (selected ? colours::text : colours::teal.brighter (0.3f).withAlpha (0.6f));
        g.strokePath (blob, PathStrokeType (selected ? 1.6f : 1.0f));

        // Curva de altura (la que sonará)
        Path curve;
        bool penDown = false;
        for (int f = nt.startFrame; f < nt.endFrame; ++f)
        {
            const auto& fr = data->frames[(size_t) f];
            if (! fr.voiced) { penDown = false; continue; }
            const float x = xForTime (frameTime (f));
            const float y = yForMidi (pf::targetMidiAt (*data, edits, f));
            if (! penDown) { curve.startNewSubPath (x, y); penDown = true; }
            else curve.lineTo (x, y);
        }
        g.setColour (colours::text.withAlpha (selected ? 0.95f : 0.75f));
        g.strokePath (curve, PathStrokeType (1.3f, PathStrokeType::curved, PathStrokeType::rounded));
    }
}

void NoteEditor::paintKeyboard (Graphics& g)
{
    const auto plot = plotArea();
    const auto area = Rectangle<int> (0, plot.getY(), keyboardWidth, plot.getHeight());
    Graphics::ScopedSaveState ss (g);
    g.reduceClipRegion (area);
    g.fillAll (colours::panel);

    const int hoveredMidi = (hovered >= 0 && data != nullptr)
        ? (int) std::lround (data->notes[(size_t) hovered].centerMidi + edits[(size_t) hovered].shift) : -1000;

    const int top = (int) std::ceil (viewTopMidi) + 1;
    const int bottom = (int) std::floor (midiForY ((float) plot.getBottom())) - 1;
    for (int m = bottom; m <= top; ++m)
    {
        const float y0 = yForMidi ((float) m + 0.5f), y1 = yForMidi ((float) m - 0.5f);
        auto r = Rectangle<float> (0.0f, y0, (float) keyboardWidth - 1.0f, y1 - y0);
        const bool black = isBlackKey (m);
        if (m == hoveredMidi)  g.setColour (colours::teal);
        else if (black)        g.setColour (Colour (0xff0b0d12));
        else                   g.setColour (Colour (0xffc9cdd8));
        g.fillRect (black ? r.withWidth (r.getWidth() * 0.62f) : r);
        if (black)
        {
            g.setColour (Colour (0xffc9cdd8));
            g.fillRect (r.withTrimmedLeft (r.getWidth() * 0.62f));
        }
        g.setColour (Colour (0xff8a90a6).withAlpha (0.6f));
        g.drawHorizontalLine ((int) y1, 0.0f, (float) keyboardWidth - 1.0f);

        if (((m % 12) + 12) % 12 == 0 && semitonePx >= 9.0f)
        {
            g.setColour (Colour (0xff1a1d27));
            g.setFont (makeFont (jmin (11.0f, semitonePx - 1.0f), true));
            g.drawText (pf::noteName (m), r.withTrimmedRight (4.0f), Justification::centredRight);
        }
    }
    g.setColour (colours::outline);
    g.drawVerticalLine (keyboardWidth - 1, (float) area.getY(), (float) area.getBottom());
}

void NoteEditor::paintRuler (Graphics& g)
{
    const auto plot = plotArea();
    auto ruler = Rectangle<int> (plot.getX(), 0, plot.getWidth(), rulerHeight);
    g.setColour (colours::panel);
    g.fillRect (Rectangle<int> (0, 0, getWidth(), rulerHeight));

    Graphics::ScopedSaveState ss (g);
    g.reduceClipRegion (ruler);

    static const double steps[] = { 0.1, 0.25, 0.5, 1.0, 2.0, 5.0, 10.0, 15.0, 30.0, 60.0 };
    double step = 60.0;
    for (auto s : steps) if (s * pxPerSecond >= 70.0) { step = s; break; }

    g.setFont (makeFont (11.0f));
    const double tEnd = timeForX ((float) plot.getRight());
    for (double t = std::floor (viewStart / step) * step; t <= tEnd; t += step)
    {
        const float x = xForTime (t);
        g.setColour (colours::outline.brighter (0.4f));
        g.drawVerticalLine ((int) x, (float) rulerHeight - 6.0f, (float) rulerHeight);
        const double at = jmax (0.0, t);
        const int mins = (int) (at / 60.0);
        const double secs = at - mins * 60.0;
        const String label = String (mins) + ":" + (step < 1.0 ? String (secs, 2).paddedLeft ('0', 5)
                                                               : String ((int) std::lround (secs)).paddedLeft ('0', 2));
        g.setColour (colours::textDim);
        g.drawText (label, Rectangle<float> (x + 3.0f, 2.0f, 70.0f, (float) rulerHeight - 6.0f), Justification::centredLeft);
    }

    // Cursor de inicio de PLAY
    if (playCursor >= 0.0)
    {
        const float cx = xForTime (playCursor);
        Path flag;
        flag.addTriangle (cx, 3.0f, cx + 9.0f, 8.0f, cx, 13.0f);
        g.setColour (colours::purple.brighter (0.3f));
        g.fillPath (flag);
        g.drawVerticalLine ((int) cx, 3.0f, (float) rulerHeight);
    }

    // Marca del cursor
    const float px = xForTime ((double) proc.uiPlayheadSample.load() / proc.getHostSampleRate());
    Path tri;
    tri.addTriangle (px - 5.0f, (float) rulerHeight - 8.0f, px + 5.0f, (float) rulerHeight - 8.0f, px, (float) rulerHeight);
    g.setColour (colours::teal);
    g.fillPath (tri);

    g.setColour (colours::outline);
    g.drawHorizontalLine (rulerHeight - 1, 0.0f, (float) getWidth());
}

void NoteEditor::paintOverlay (Graphics& g, Rectangle<int> plot)
{
    using Status = VocalTuneAudioProcessor::Status;
    const auto status = proc.getStatus();

    if (status == Status::capturing)
    {
        auto banner = plot.removeFromTop (30).toFloat().reduced (8.0f, 4.0f);
        g.setColour (colours::record.withAlpha (0.18f));
        g.fillRoundedRectangle (banner, 6.0f);
        g.setColour (colours::record);
        g.fillEllipse (banner.getX() + 10.0f, banner.getCentreY() - 5.0f, 10.0f, 10.0f);
        g.setFont (makeFont (13.0f, true));
        const String msg = proc.uiPlaying.load()
            ? "Capturing  " + String (proc.uiCapturedSeconds.load(), 1) + " s  -  press CAPTURE again when done"
            : String ("Waiting for playback  -  press Play in FL Studio to capture the vocal");
        g.setColour (colours::text);
        g.drawText (msg, banner.withTrimmedLeft (28.0f), Justification::centredLeft);
        return;
    }

    if (status == Status::analyzing)
    {
        auto box = plot.toFloat().withSizeKeepingCentre (320.0f, 70.0f);
        g.setColour (colours::panelLight.withAlpha (0.95f));
        g.fillRoundedRectangle (box, 10.0f);
        g.setColour (colours::outline);
        g.drawRoundedRectangle (box, 10.0f, 1.0f);
        g.setColour (colours::text);
        g.setFont (makeFont (14.0f, true));
        g.drawText ("Analyzing notes...", box.removeFromTop (38.0f), Justification::centredBottom);
        auto bar = box.reduced (24.0f, 10.0f).withHeight (8.0f);
        g.setColour (colours::panel);
        g.fillRoundedRectangle (bar, 4.0f);
        g.setGradientFill (brandGradient (bar));
        g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * jlimit (0.02f, 1.0f, proc.uiAnalysisProgress.load())), 4.0f);
        return;
    }

    if (data == nullptr || data->notes.empty())
    {
        g.setColour (colours::textDim);
        g.setFont (makeFont (16.0f, true));
        auto r = plot.toFloat().withSizeKeepingCentre (620.0f, 110.0f);
        if (data != nullptr)
            g.drawFittedText ("No notes found in the captured audio.\nCapture a monophonic vocal (no reverb or doubles) and try again.",
                              r.toNearestInt(), Justification::centred, 3);
        else
            g.drawFittedText (String::fromUTF8 ("1.  Press CAPTURE\n2.  Play the vocal in FL Studio (from where it starts to where it ends)\n3.  Press CAPTURE again \xe2\x80\x94 the notes appear here, ready to edit"),
                              r.toNearestInt(), Justification::centredLeft, 4);
    }
}

//==============================================================================
void NoteEditor::setInfoForNote (int n)
{
    if (onInfoChanged == nullptr) return;
    if (data == nullptr || n < 0 || n >= (int) data->notes.size()) { onInfoChanged ({}); return; }
    const auto& nt = data->notes[(size_t) n];
    const auto& e = edits[(size_t) n];
    String s = centsText (nt.centerMidi);
    if (! e.isDefault())
    {
        s << String::fromUTF8 ("   \xe2\x86\x92   ") << centsText (nt.centerMidi + e.shift);
        if (std::abs (e.drift - 1.0f) > 0.001f) s << "   (drift " << String ((int) std::lround (e.drift * 100.0f)) << " %)";
    }
    onInfoChanged (s);
}

void NoteEditor::pushEdits (bool undoable)
{
    proc.setEdits (edits, undoable);
}

void NoteEditor::mouseDown (const MouseEvent& e)
{
    grabKeyboardFocus();
    if (data == nullptr) return;

    // Clic en la regla: elige desde dónde suena PLAY
    if (e.y < rulerHeight && e.x >= keyboardWidth)
    {
        playCursor = timeForX (e.position.x);
        if (proc.isPreviewing())
            proc.startPreview ((int64_t) std::llround (playCursor * data->sampleRate), -1, false);
        repaint();
        return;
    }
    if (! plotArea().contains (e.getPosition())) return;

    const int hit = noteAt (e.position);
    const bool additive = e.mods.isShiftDown() || e.mods.isCommandDown();

    if (hit >= 0)
    {
        auto it = std::find (selection.begin(), selection.end(), hit);
        if (additive)
        {
            if (it != selection.end()) selection.erase (it);
            else selection.push_back (hit);
        }
        else if (it == selection.end())
        {
            selection = { hit };
        }

        if (std::find (selection.begin(), selection.end(), hit) != selection.end())
        {
            dragNote = hit;
            dragStartY = e.position.y;
            dragStartEdits = edits;
            dragChanged = false;
        }

        // Escuchar la nota (en loop mientras se mantiene el clic, así se oye el cambio al arrastrar)
        if (listenOnClick && ! proc.uiHostPlaying.load())
        {
            proc.startPreview (noteStartSample (hit), noteEndSample (hit), true);
            auditioning = true;
        }
        setInfoForNote (hit);
    }
    else
    {
        if (! additive) selection.clear();
        rubberBanding = true;
        rubberStart = e.position;
        rubberBand = {};
        rubberBaseSelection = selection;
    }
    repaint();
}

void NoteEditor::mouseDrag (const MouseEvent& e)
{
    if (data == nullptr) return;

    if (dragNote >= 0)
    {
        if (! dragChanged && std::abs (e.position.y - dragStartY) < 3.0f) return;

        const auto& nt = data->notes[(size_t) dragNote];
        const float startCenter = nt.centerMidi + dragStartEdits[(size_t) dragNote].shift;
        float desired = startCenter + (dragStartY - e.position.y) / semitonePx;
        if (snapEnabled && ! e.mods.isAltDown())
            desired = (float) pf::scales::nearest (proc.key.load(), proc.scale.load(), desired);
        const float delta = desired - startCenter;

        auto newEdits = dragStartEdits;
        for (int i : selection)
            newEdits[(size_t) i].shift = jlimit (-24.0f, 24.0f, dragStartEdits[(size_t) i].shift + delta);

        if (newEdits != edits)
        {
            if (! dragChanged) { proc.beginUndoGroup(); dragChanged = true; }
            edits = newEdits;
            pushEdits (false);
            setInfoForNote (dragNote);
            repaint();
        }
        return;
    }

    if (rubberBanding)
    {
        rubberBand = Rectangle<float> (rubberStart, e.position);
        selection = rubberBaseSelection;
        for (int n = 0; n < (int) data->notes.size(); ++n)
            if (noteBounds (n).intersects (rubberBand)
                && std::find (selection.begin(), selection.end(), n) == selection.end())
                selection.push_back (n);
        repaint();
    }
}

void NoteEditor::mouseUp (const MouseEvent&)
{
    if (auditioning) { proc.stopPreview(); auditioning = false; }
    dragNote = -1;
    if (rubberBanding) { rubberBanding = false; repaint(); }
}

void NoteEditor::mouseMove (const MouseEvent& e)
{
    const int h = noteAt (e.position);
    setMouseCursor (h >= 0 ? MouseCursor::UpDownResizeCursor : MouseCursor::NormalCursor);
    if (h != hovered)
    {
        hovered = h;
        setInfoForNote (h >= 0 ? h : (selection.size() == 1 ? selection[0] : -1));
        repaint();
    }
}

void NoteEditor::mouseExit (const MouseEvent&)
{
    if (hovered >= 0) { hovered = -1; repaint(); }
}

void NoteEditor::mouseDoubleClick (const MouseEvent& e)
{
    // Doble clic en una nota: la centra en la nota de la escala más cercana
    const int hit = noteAt (e.position);
    if (hit < 0 || data == nullptr) return;
    selection = { hit };
    const auto& nt = data->notes[(size_t) hit];
    const float current = nt.centerMidi + edits[(size_t) hit].shift;
    const int target = pf::scales::nearest (proc.key.load(), proc.scale.load(), current);
    edits[(size_t) hit].shift = (float) target - nt.centerMidi;
    pushEdits (true);
    setInfoForNote (hit);
    repaint();
}

void NoteEditor::mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w)
{
    const auto plot = plotArea();
    if (e.mods.isCommandDown())
    {
        // Zoom horizontal alrededor del puntero
        const double t = timeForX (e.position.x);
        pxPerSecond = jlimit (10.0, 1500.0, pxPerSecond * std::exp ((double) w.deltaY * 1.5));
        viewStart = t - (double) (e.position.x - (float) plot.getX()) / pxPerSecond;
    }
    else if (e.mods.isAltDown())
    {
        // Zoom vertical alrededor del puntero
        const float m = midiForY (e.position.y);
        semitonePx = jlimit (6.0f, 48.0f, semitonePx * std::exp (w.deltaY * 1.2f));
        viewTopMidi = m + (e.position.y - (float) plot.getY()) / semitonePx;
    }
    else if (e.mods.isShiftDown() || std::abs (w.deltaX) > std::abs (w.deltaY))
    {
        const float d = std::abs (w.deltaX) > 0.0f ? w.deltaX : w.deltaY;
        viewStart -= (double) d * 300.0 / pxPerSecond;
    }
    else
    {
        viewTopMidi += w.deltaY * 250.0f / semitonePx;
    }

    const float visible = (float) plot.getHeight() / semitonePx;
    viewTopMidi = jlimit (jmin (highestMidi, lowestMidi + visible), highestMidi, viewTopMidi);
    updateScrollBars();
    repaint();
}

bool NoteEditor::keyPressed (const KeyPress& k)
{
    if (k == KeyPress::deleteKey || k == KeyPress::backspaceKey) { resetSelected(); return true; }
    if (k == KeyPress ('a', ModifierKeys::commandModifier, 0)) { selectAll(); return true; }
    if (k == KeyPress ('z', ModifierKeys::commandModifier, 0)) { undo(); return true; }
    if (k == KeyPress ('z', ModifierKeys::commandModifier | ModifierKeys::shiftModifier, 0)
        || k == KeyPress ('y', ModifierKeys::commandModifier, 0)) { redo(); return true; }
    if (k == KeyPress::escapeKey) { selection.clear(); repaint(); return true; }
    if (k == KeyPress::spaceKey) { togglePlay(); return true; }

    if ((k.getKeyCode() == KeyPress::upKey || k.getKeyCode() == KeyPress::downKey) && ! selection.empty() && data != nullptr)
    {
        const float step = (k.getModifiers().isShiftDown() ? 12.0f : 1.0f) * (k.getKeyCode() == KeyPress::upKey ? 1.0f : -1.0f);
        for (int i : selection)
            edits[(size_t) i].shift = jlimit (-24.0f, 24.0f, edits[(size_t) i].shift + step);
        pushEdits (true);
        setInfoForNote (selection.front());
        repaint();
        return true;
    }
    return false;
}

//==============================================================================
void NoteEditor::correctPitch (float centerAmount, float driftAmount)
{
    if (data == nullptr) return;
    std::vector<int> targets = selection;
    if (targets.empty()) for (int n = 0; n < (int) data->notes.size(); ++n) targets.push_back (n);

    // Afina cada nota donde está AHORA (respeta las notas movidas a mano): lleva su centro
    // actual hacia la nota de la escala más cercana, en la proporción de CENTER.
    for (int n : targets)
    {
        const auto& nt = data->notes[(size_t) n];
        auto& e = edits[(size_t) n];
        const float current = nt.centerMidi + e.shift;
        const int target = pf::scales::nearest (proc.key.load(), proc.scale.load(), current);
        e.shift += ((float) target - current) * centerAmount;
        e.drift = 1.0f - driftAmount;
    }
    pushEdits (true);
    repaint();
}

void NoteEditor::resetSelected()
{
    if (data == nullptr) return;
    if (selection.empty()) for (auto& e : edits) e = {};
    else for (int n : selection) edits[(size_t) n] = {};
    pushEdits (true);
    repaint();
}

void NoteEditor::selectAll()
{
    if (data == nullptr) return;
    selection.clear();
    for (int n = 0; n < (int) data->notes.size(); ++n) selection.push_back (n);
    repaint();
}

bool NoteEditor::undo()
{
    if (! proc.undo()) return false;
    reload();
    return true;
}

bool NoteEditor::redo()
{
    if (! proc.redo()) return false;
    reload();
    return true;
}

//==============================================================================
int64_t NoteEditor::noteStartSample (int n) const
{
    const auto& nt = data->notes[(size_t) n];
    return data->startSample + (int64_t) nt.startFrame * data->hop - data->hop / 2;
}

int64_t NoteEditor::noteEndSample (int n) const
{
    const auto& nt = data->notes[(size_t) n];
    return data->startSample + (int64_t) nt.endFrame * data->hop - data->hop / 2;
}

void NoteEditor::togglePlay()
{
    if (proc.isPreviewing()) { proc.stopPreview(); return; }
    if (data == nullptr || proc.uiHostPlaying.load()) return;

    const double t0 = (double) data->startSample / data->sampleRate;
    const double t1 = t0 + data->lengthSeconds();
    double from = playCursor;
    if (from < t0 || from >= t1)
    {
        // Sin cursor: desde la primera nota seleccionada, o desde el inicio de la captura
        from = t0;
        if (! selection.empty())
        {
            int first = selection.front();
            for (int i : selection) first = jmin (first, i);
            from = (double) noteStartSample (first) / data->sampleRate;
        }
    }
    proc.startPreview ((int64_t) std::llround (from * data->sampleRate), -1, false);
}
