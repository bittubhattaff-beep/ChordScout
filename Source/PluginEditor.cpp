#include "PluginEditor.h"
#include <cmath>

namespace
{
    const juce::Colour bgCol (0xff0f1115), laneCol (0xff191c22), panelCol (0xff20242c), accent (0xff3ddcc4),
                       textDim (0xff8b93a1), vocalCol (0xff9d84f2);

    juce::Font bold (float h)  { return juce::Font (juce::FontOptions (h, juce::Font::bold)); }
    juce::Font plain (float h) { return juce::Font (juce::FontOptions (h)); }
    juce::Colour chordColour (int root) { return juce::Colour::fromHSV ((float) root / 12.0f, 0.40f, 0.60f, 1.0f); }
    juce::String u8 (const std::string& s) { return juce::String::fromUTF8 (s.c_str()); }
    const char* KEY_NAMES[12] = { "C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };
}

// ================================================================= TimelineView
void TimelineView::setSong (std::shared_ptr<const ce::Song> s)
{
    song = s;
    tl.clear(); spans.clear(); peakMax = 1.0f;
    if (song && song->valid)
    {
        tl = song->timeline();
        spans.assign ((size_t) std::max (1, song->numSections()), Span());
        const auto& slots = song->base().slots;
        for (size_t i = 0; i < slots.size(); ++i)
        {
            const int sec = slots[i].section;
            if (slots[i].rest || sec < 0 || sec >= (int) spans.size()) continue;
            spans[(size_t) sec].t0 = std::min (spans[(size_t) sec].t0, slots[i].t0);
            spans[(size_t) sec].t1 = std::max (spans[(size_t) sec].t1, slots[i].t1);
        }
        float m = 0.0f;
        if (song->peaks)
            for (float v : *song->peaks) m = std::max (m, std::fabs (v));
        peakMax = m > 1.0e-4f ? m : 1.0f;
        originT = std::min (0.0, song->base().gridStart);
    }
    else originT = 0.0;
    updateSize();
}

void TimelineView::updateSize()
{
    double dur = (song && song->valid) ? std::max (song->duration, song->base().slots.empty() ? 0.0 : song->base().slots.back().t1) : 5.0;
    setSize (std::max (400, (int) ((dur - originT) * pps) + pad * 2), totalH);
    repaint();
}

void TimelineView::setZoom (double p) { pps = juce::jlimit (8.0, 400.0, p); updateSize(); }
void TimelineView::setPlayhead (double s) { if (std::fabs (s - playhead) > 1.0e-4) { playhead = s; repaint(); } }
void TimelineView::setSelected (int slot) { selected = slot; repaint(); }

int TimelineView::slotAtTime (double t) const
{
    if (! song || ! song->valid) return -1;
    const auto& b = song->base();
    const int i = (int) std::floor ((t - b.gridStart) / b.slotSeconds);
    return (i >= 0 && i < (int) b.slots.size()) ? i : -1;
}

void TimelineView::paint (juce::Graphics& g)
{
    g.fillAll (bgCol);
    if (! song || ! song->valid)
    {
        g.setColour (textDim); g.setFont (plain (15.0f));
        g.drawText ("Load an audio file to see the vocal and the suggested chords here.", getLocalBounds(), juce::Justification::centred);
        return;
    }
    const auto clip = g.getClipBounds();
    const auto& base = song->base();
    const int W = getWidth();

    // lane backgrounds
    g.setColour (laneCol);
    g.fillRect (0, rulerH, W, vocalH - 2);
    g.fillRect (0, rulerH + vocalH, W, chordsH - 2);
    g.fillRect (0, rulerH + vocalH + chordsH, W, bassH - 2);

    // bar ruler
    const double barSec = base.slotSeconds * std::max (1, base.params.chordsPerBar);
    int k0 = std::max (0, (int) std::floor ((xToTime (clip.getX()) - base.gridStart) / barSec));
    g.setFont (plain (11.0f));
    for (int k = k0;; ++k)
    {
        const double t = base.gridStart + k * barSec;
        const float x = (float) timeToX (t);
        if (x > clip.getRight() + 2) break;
        g.setColour (juce::Colours::white.withAlpha (0.10f));
        g.drawVerticalLine ((int) x, (float) rulerH, (float) totalH);
        g.setColour (textDim);
        if (barSec * pps > 26) g.drawText (juce::String (k + 1), (int) x + 3, 8, 40, 14, juce::Justification::left);
    }

    // sections
    for (size_t s = 0; s < spans.size(); ++s)
    {
        if (spans[s].t1 < spans[s].t0) continue;
        const int x0 = (int) timeToX (spans[s].t0), x1 = (int) timeToX (spans[s].t1);
        if (x1 < clip.getX() || x0 > clip.getRight()) continue;
        g.setColour (accent.withAlpha (0.55f));
        g.fillRect (x0, rulerH - 3, x1 - x0, 3);
        g.setColour (accent);
        g.setFont (bold (11.0f));
        g.drawText ("SECTION " + juce::String ((int) s + 1), x0 + 3, 0, 120, 12, juce::Justification::left);
        g.drawVerticalLine (x0, 0.0f, (float) totalH);
    }

    // vocal waveform
    if (song->peaks && ! song->peaks->empty())
    {
        const auto& pk = *song->peaks;
        const double bps = song->peaksPerSecond;
        const float cy = (float) (rulerH + vocalH / 2 - 1);
        const float sc = ((float) vocalH / 2.0f - 6.0f) / peakMax;
        g.setColour (vocalCol);
        for (int x = clip.getX(); x <= clip.getRight(); ++x)
        {
            const double t0 = xToTime (x), t1 = xToTime (x + 1);
            if (t1 < 0) continue;
            long b0 = (long) std::floor (std::max (0.0, t0) * bps);
            long b1 = std::max (b0 + 1, (long) std::floor (t1 * bps));
            float lo = 0, hi = 0;
            for (long b = b0; b < b1; ++b)
            {
                if ((size_t) (b * 2 + 1) >= pk.size()) break;
                lo = std::min (lo, pk[(size_t) b * 2]); hi = std::max (hi, pk[(size_t) b * 2 + 1]);
            }
            g.drawVerticalLine (x, cy - hi * sc, cy - lo * sc + 1.0f);
        }
    }

    // chords
    const int cTop = rulerH + vocalH + 3;
    for (int i = 0; i < (int) tl.size(); ++i)
    {
        const auto& c = tl[(size_t) i];
        if (c.rest) continue;
        const float x0 = (float) timeToX (c.t0), x1 = (float) timeToX (c.t1);
        if (x1 < clip.getX() || x0 > clip.getRight()) continue;
        const juce::Rectangle<float> r (x0 + 1.0f, (float) cTop, std::max (2.0f, x1 - x0 - 2.0f), (float) chordsH - 8.0f);
        g.setColour (chordColour (c.c.root)); g.fillRoundedRectangle (r, 5.0f);
        if (i == selected) { g.setColour (juce::Colours::white); g.drawRoundedRectangle (r.reduced (1.0f), 5.0f, 2.0f); }
        if (r.getWidth() >= 26.0f)
        {
            g.setColour (juce::Colours::white.withAlpha (0.8f)); g.setFont (plain (11.0f));
            g.drawText (u8 (c.c.roman), r.toNearestInt().withHeight (16), juce::Justification::centred);
            g.setColour (juce::Colours::white); g.setFont (bold (r.getWidth() > 60 ? 20.0f : 14.0f));
            g.drawText (u8 (c.c.name), r.toNearestInt().withTrimmedTop (16), juce::Justification::centred);
        }
        if (c.edited) { g.setColour (accent); g.fillEllipse (r.getRight() - 9.0f, r.getY() + 3.0f, 6.0f, 6.0f); }
    }

    // bass line
    const float bTop = (float) (rulerH + vocalH + chordsH + 6), bH = (float) bassH - 14.0f;
    for (const auto& c : tl)
    {
        if (c.rest) continue;
        const float x0 = (float) timeToX (c.t0), x1 = (float) timeToX (c.t1);
        if (x1 < clip.getX() || x0 > clip.getRight()) continue;
        const float y = bTop + bH - (float) c.c.root / 11.0f * bH;
        g.setColour (chordColour (c.c.root).brighter (0.2f));
        g.fillRect (x0 + 1.0f, y, std::max (2.0f, x1 - x0 - 2.0f), 3.0f);
    }

    // playhead
    if (playhead >= 0)
    {
        g.setColour (juce::Colours::white);
        g.drawVerticalLine ((int) timeToX (playhead), 0.0f, (float) totalH);
    }
}

void TimelineView::mouseDown (const juce::MouseEvent& e)
{
    if (! song || ! song->valid) return;
    const double t = xToTime (e.x);
    if (e.y >= rulerH + vocalH && e.y < rulerH + vocalH + chordsH)
    {
        const int s = slotAtTime (t);
        if (s >= 0 && ! song->base().slots[(size_t) s].rest && onSelectSlot) onSelectSlot (s);
    }
    if (onSeek) onSeek (std::max (0.0, t));
}

void TimelineView::mouseDrag (const juce::MouseEvent& e)
{
    if (e.y < rulerH + vocalH && onSeek) onSeek (std::max (0.0, xToTime (e.x)));
}

// ================================================================= ExportZone
void ExportZone::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat().reduced (1.0f);
    g.setColour (panelCol); g.fillRoundedRectangle (r, 8.0f);
    g.setColour (accent.withAlpha (0.6f)); g.drawRoundedRectangle (r, 8.0f, 1.5f);
    g.setColour (juce::Colours::white); g.setFont (bold (14.0f));
    g.drawText (text, getLocalBounds(), juce::Justification::centred);
}

void ExportZone::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging || e.getDistanceFromDragStart() < 6) return;
    auto f = makeFile();
    if (! f.existsAsFile()) return;
    dragging = true;
    juce::DragAndDropContainer::performExternalDragDropOfFiles (juce::StringArray (f.getFullPathName()), false, this,
                                                                [this] { dragging = false; });
}

void ExportZone::mouseUp (const juce::MouseEvent& e)
{
    if (! dragging && e.getDistanceFromDragStart() < 4 && onClick) onClick();
    dragging = false;
}

// ================================================================= Editor
ChordScoutEditor::ChordScoutEditor (ChordScoutProcessor& p)
    : AudioProcessorEditor (&p), proc (p),
      midiZone ("Export MIDI  (drag into FL Studio, or click to save)", [pp = &p] { return pp->writeMidiToTemp(); }),
      wavZone  ("Export WAV  (drag into FL Studio, or click to save)",  [pp = &p] { return pp->writeWavToTemp(); })
{
    laf.setColourScheme (juce::LookAndFeel_V4::getMidnightColourScheme());
    laf.setColour (juce::TextButton::buttonColourId, panelCol);
    laf.setColour (juce::TextButton::buttonOnColourId, accent.darker (0.2f));
    laf.setColour (juce::TextButton::textColourOnId, juce::Colours::black);
    setLookAndFeel (&laf);

    addAndMakeVisible (loadBtn);
    loadBtn.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser> ("Choose a song / acapella", juce::File(), "*.wav;*.mp3;*.flac;*.ogg;*.aif;*.aiff");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [this] (const juce::FileChooser& fc) { auto f = fc.getResult(); if (f.existsAsFile()) proc.loadFile (f); });
    };
    addAndMakeVisible (recBtn); recBtn.onClick = [this] { onRecordButton(); };
    addAndMakeVisible (playBtn); playBtn.onClick = [this] { proc.togglePlay(); };
    addAndMakeVisible (stopBtn); stopBtn.onClick = [this] { proc.stopPlayback(); };

    for (auto* l : { &bpmLabel, &cpbLabel, &keyCaption, &zoomLabel, &soundLabel, &cvolLabel, &svolLabel })
    {
        addAndMakeVisible (*l); l->setColour (juce::Label::textColourId, textDim); l->setFont (plain (13.0f));
    }
    addAndMakeVisible (bpmEdit);
    bpmEdit.setInputRestrictions (6, "0123456789.");
    bpmEdit.setTextToShowWhenEmpty ("auto", textDim);
    if (proc.bpmOverride.load() > 0) bpmEdit.setText (juce::String (proc.bpmOverride.load(), 1), false);
    bpmEdit.onReturnKey = [this] { applyBpmText(); };
    bpmEdit.onFocusLost = [this] { applyBpmText(); };

    addAndMakeVisible (cpbBox);
    cpbBox.addItem ("1", 1); cpbBox.addItem ("2", 2);
    cpbBox.setSelectedId (juce::jlimit (1, 2, proc.chordsPerBar.load()), juce::dontSendNotification);
    cpbBox.onChange = [this] { proc.chordsPerBar = cpbBox.getSelectedId(); proc.reanalyse(); };

    addAndMakeVisible (keyBox);
    keyBox.addItem ("Auto-detect", 1);
    for (int t = 0; t < 12; ++t) { keyBox.addItem (juce::String (KEY_NAMES[t]) + " major", 2 + t * 2); keyBox.addItem (juce::String (KEY_NAMES[t]) + " minor", 3 + t * 2); }
    keyBox.setSelectedId (proc.keyChoice.load() < 0 ? 1 : proc.keyChoice.load() + 2, juce::dontSendNotification);
    keyBox.onChange = [this] { proc.keyChoice = keyBox.getSelectedId() - 2; proc.reanalyse(); };

    addAndMakeVisible (soundBox);
    soundBox.addItem ("Soft pad", 1); soundBox.addItem ("Organ", 2); soundBox.addItem ("Bright", 3);
    soundBox.setSelectedId (juce::jlimit (0, 2, proc.timbre.load()) + 1, juce::dontSendNotification);
    soundBox.onChange = [this] { proc.timbre = soundBox.getSelectedId() - 1; };

    auto setupSlider = [this] (juce::Slider& s, double lo, double hi, double v)
    {
        addAndMakeVisible (s);
        s.setSliderStyle (juce::Slider::LinearHorizontal);
        s.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        s.setRange (lo, hi, 0.01); s.setValue (v, juce::dontSendNotification);
    };
    setupSlider (zoomSlider, 15.0, 200.0, 45.0);
    zoomSlider.onValueChange = [this] { timeline.setZoom (zoomSlider.getValue()); resized(); };
    setupSlider (cvolSlider, 0.0, 1.0, proc.chordVolume.load());
    cvolSlider.onValueChange = [this] { proc.chordVolume = (float) cvolSlider.getValue(); };
    setupSlider (svolSlider, 0.0, 1.0, proc.songVolume.load());
    svolSlider.onValueChange = [this] { proc.songVolume = (float) svolSlider.getValue(); };

    addAndMakeVisible (hostAuditionBtn);
    hostAuditionBtn.setToggleState (proc.hostAudition.load(), juce::dontSendNotification);
    hostAuditionBtn.onClick = [this] { proc.hostAudition = hostAuditionBtn.getToggleState(); };

    for (auto* b : { &muteVocal, &muteChords, &muteBass }) { addAndMakeVisible (*b); b->setClickingTogglesState (true); }
    muteVocal.onClick  = [this] { proc.muteVocal  = muteVocal.getToggleState(); };
    muteChords.onClick = [this] { proc.muteChords = muteChords.getToggleState(); };
    muteBass.onClick   = [this] { proc.muteBass   = muteBass.getToggleState(); };

    addAndMakeVisible (statusLabel); statusLabel.setFont (plain (14.0f)); statusLabel.setColour (juce::Label::textColourId, juce::Colours::white);
    addAndMakeVisible (keyInfoLabel); keyInfoLabel.setFont (bold (15.0f)); keyInfoLabel.setColour (juce::Label::textColourId, accent);
    addAndMakeVisible (progLabel); progLabel.setFont (bold (15.0f)); progLabel.setJustificationType (juce::Justification::centred);
    addAndMakeVisible (secLabel);  secLabel.setFont (bold (15.0f));  secLabel.setJustificationType (juce::Justification::centred);
    addAndMakeVisible (altCaption); altCaption.setFont (bold (14.0f));

    addAndMakeVisible (progPrev); addAndMakeVisible (progNext);
    addAndMakeVisible (secPrev);  addAndMakeVisible (secNext);
    addAndMakeVisible (resetBtn);
    progPrev.onClick = [this] { proc.setSectionPick (selectedSection, (shown ? shown->sectionPick[(size_t) selectedSection] : 0) - 1); };
    progNext.onClick = [this] { proc.setSectionPick (selectedSection, (shown ? shown->sectionPick[(size_t) selectedSection] : 0) + 1); };
    secPrev.onClick = [this] { selectSection (selectedSection - 1, true); };
    secNext.onClick = [this] { selectSection (selectedSection + 1, true); };
    resetBtn.onClick = [this] { proc.clearAllEdits(); };

    viewport.setViewedComponent (&timeline, false);
    viewport.setScrollBarsShown (false, true);
    addAndMakeVisible (viewport);
    timeline.onSelectSlot = [this] (int s) { selectSlot (s); };
    timeline.onSeek = [this] (double t) { if (proc.hasBuiltinAudio()) proc.seek (t); };

    for (int i = 0; i < 5; ++i)
    {
        addAndMakeVisible (chips[i]);
        chips[i].onClick = [this, i]
        {
            if (selectedSlot < 0 || ! chips[i].isVisible()) return;
            if (chipIsBest[i]) proc.clearEdit (selectedSlot); else proc.setEdit (selectedSlot, chipSpec[i]);
        };
    }

    addAndMakeVisible (midiZone); addAndMakeVisible (wavZone);
    midiZone.onClick = [this] { auto f = proc.writeMidiToTemp(); if (f.existsAsFile()) saveCopyOf (f, "*.mid", "chords.mid"); };
    wavZone.onClick  = [this] { auto f = proc.writeWavToTemp();  if (f.existsAsFile()) saveCopyOf (f, "*.wav", "chords.wav"); };

    timeline.setSong (nullptr);
    refreshControls();
    setResizable (true, true);
    setResizeLimits (900, 640, 1800, 900);
    setSize (1120, 700);
    startTimerHz (30);
}

ChordScoutEditor::~ChordScoutEditor()
{
    stopTimer();
    setLookAndFeel (nullptr);
}

void ChordScoutEditor::saveCopyOf (const juce::File& tmp, const juce::String& wildcard, const juce::String& defName)
{
    chooser = std::make_unique<juce::FileChooser> ("Save", juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile (defName), wildcard);
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
                          [tmp] (const juce::FileChooser& fc)
                          {
                              auto f = fc.getResult();
                              if (f != juce::File() && tmp.existsAsFile()) tmp.copyFileTo (f);
                          });
}

void ChordScoutEditor::applyBpmText()
{
    const double v = bpmEdit.getText().getDoubleValue();
    proc.bpmOverride = (v >= 30.0 && v <= 300.0) ? v : 0.0;
    if (v < 30.0 || v > 300.0) bpmEdit.setText ("", false);
    proc.reanalyse();
}

void ChordScoutEditor::onRecordButton()
{
    const int st = proc.getCaptureState();
    if (st == ChordScoutProcessor::Idle) proc.armCapture();
    else if (st == ChordScoutProcessor::Armed) proc.cancelCapture();
    else proc.stopCapture();
}

void ChordScoutEditor::filesDropped (const juce::StringArray& files, int, int)
{
    if (files.size() > 0) proc.loadFile (juce::File (files[0]));
}

void ChordScoutEditor::selectSlot (int slot)
{
    selectedSlot = slot;
    if (shown && shown->valid)
    {
        const int sec = shown->sectionOfSlot (slot);
        if (sec >= 0) selectedSection = sec;
    }
    timeline.setSelected (slot);
    refreshControls();
}

void ChordScoutEditor::selectSection (int sec, bool scroll)
{
    if (! shown || ! shown->valid) return;
    sec = juce::jlimit (0, std::max (0, shown->numSections() - 1), sec);
    selectedSection = sec;
    selectedSlot = -1;
    timeline.setSelected (-1);
    if (scroll)
    {
        const auto& slots = shown->base().slots;
        for (size_t i = 0; i < slots.size(); ++i)
            if (slots[i].section == sec && ! slots[i].rest)
            {
                viewport.setViewPosition (std::max (0, (int) timeline.timeToX (slots[i].t0) - 40), 0);
                if (proc.hasBuiltinAudio()) proc.seek (slots[i].t0);
                break;
            }
    }
    refreshControls();
}

void ChordScoutEditor::refreshSong()
{
    shown = proc.getSong();
    timeline.setSong (shown);
    if (shown && shown->valid)
    {
        selectedSection = juce::jlimit (0, std::max (0, shown->numSections() - 1), selectedSection);
        if (selectedSlot >= (int) shown->base().slots.size()) selectedSlot = -1;
        const auto& b = shown->base();
        juce::String k = "Key: " + juce::String (shown->keyName());
        if (b.autoKey) k += juce::String::formatted ("  (confidence %.2f)", b.keyScore); else k += "  (set by you)";
        k += juce::String::formatted ("     |     Tempo used: %.0f BPM", b.params.bpm);
        keyInfoLabel.setText (k, juce::dontSendNotification);
    }
    else
    {
        keyInfoLabel.setText ("", juce::dontSendNotification);
        selectedSlot = -1; selectedSection = 0;
    }
    timeline.setSelected (selectedSlot);
    refreshControls();
    resized();
}

void ChordScoutEditor::refreshControls()
{
    for (int i = 0; i < 5; ++i) chips[i].setVisible (false);
    const bool ok = shown && shown->valid;
    progPrev.setEnabled (ok); progNext.setEnabled (ok); secPrev.setEnabled (ok); secNext.setEnabled (ok);
    resetBtn.setEnabled (ok && ! shown->edits.empty());
    if (! ok)
    {
        progLabel.setText ("", juce::dontSendNotification);
        secLabel.setText ("", juce::dontSendNotification);
        altCaption.setText ("", juce::dontSendNotification);
        return;
    }
    const int sec = selectedSection;
    const auto& list = shown->sectionList[(size_t) sec];
    const int pick = std::min ((int) list.size() - 1, shown->sectionPick[(size_t) sec]);
    secLabel.setText ("Section " + juce::String (sec + 1) + " of " + juce::String (shown->numSections()), juce::dontSendNotification);
    progLabel.setText ("Chord progression " + juce::String (pick + 1) + " of " + juce::String ((int) list.size())
                           + "  (" + juce::String (ce::styleName (list[(size_t) pick])) + ")", juce::dontSendNotification);
    progPrev.setEnabled (list.size() > 1); progNext.setEnabled (list.size() > 1);

    if (selectedSlot < 0 || selectedSlot >= (int) shown->base().slots.size() || shown->base().slots[(size_t) selectedSlot].rest)
    {
        altCaption.setText ("Click a chord in the timeline to see alternative chords for that spot.", juce::dontSendNotification);
        return;
    }
    const auto& R = shown->resultForSlot (selectedSlot);
    const auto& s = R.slots[(size_t) selectedSlot];
    const int cpb = std::max (1, shown->base().params.chordsPerBar);
    const auto cur = shown->chordAt (selectedSlot);
    altCaption.setText ("Bar " + juce::String (selectedSlot / cpb + 1) + ": pick a chord (alternatives for this spot)", juce::dontSendNotification);
    std::vector<int> list2 { s.best };
    for (int a : s.alts) list2.push_back (a);
    for (size_t i = 0; i < list2.size() && i < 5; ++i)
    {
        chipSpec[i] = ce::specOf (R, list2[i]);
        chipIsBest[i] = (i == 0);
        chips[i].setButtonText (u8 (chipSpec[i].name) + "   " + u8 (chipSpec[i].roman) + (i == 0 ? "   (suggested)" : ""));
        chips[i].setColour (juce::TextButton::buttonColourId, chipSpec[i].name == cur.c.name ? accent.darker (0.45f) : panelCol);
        chips[i].setVisible (true);
    }
}

void ChordScoutEditor::timerCallback()
{
    const int st = proc.getCaptureState();
    if (st == ChordScoutProcessor::Idle)       recBtn.setButtonText ("Record from DAW");
    else if (st == ChordScoutProcessor::Armed) recBtn.setButtonText ("Waiting for Play... (cancel)");
    else                                       recBtn.setButtonText (juce::String::formatted ("Recording %.0fs (stop)", proc.getCapturedSeconds()));
    recBtn.setToggleState (st != ChordScoutProcessor::Idle, juce::dontSendNotification);
    recBtn.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xffd9534f));

    const bool hasAudio = proc.hasBuiltinAudio();
    playBtn.setEnabled (hasAudio);
    playBtn.setButtonText (proc.isPlayingBuiltin() ? "Pause" : "Play");
    stopBtn.setEnabled (hasAudio);

    statusLabel.setText (proc.isBusy() ? "Analysing the vocal..." : proc.getStatus(), juce::dontSendNotification);

    if (proc.getSongVersion() != lastVersion)
    {
        lastVersion = proc.getSongVersion();
        refreshSong();
    }

    const double ph = proc.getPlayheadSeconds();
    timeline.setPlayhead (ph);
    if (ph >= 0 && (proc.isPlayingBuiltin() || st == ChordScoutProcessor::Idle))
    {
        const int x = (int) timeline.timeToX (ph);
        const auto vr = viewport.getViewArea();
        if (proc.isPlayingBuiltin() && (x < vr.getX() || x > vr.getRight() - 40))
            viewport.setViewPosition (std::max (0, x - 60), 0);
    }
}

void ChordScoutEditor::paint (juce::Graphics& g)
{
    g.fillAll (bgCol);
    g.setColour (accent); g.setFont (bold (24.0f));
    g.drawText ("ChordScout", 16, 10, 160, 32, juce::Justification::centredLeft);
    // lane captions
    if (! laneArea.isEmpty())
    {
        g.setColour (juce::Colours::white); g.setFont (bold (14.0f));
        const int x = laneArea.getX();
        g.drawText ("Vocal",  x, laneArea.getY() + TimelineView::rulerH, 60, 30, juce::Justification::centredLeft);
        g.drawText ("Chords", x, laneArea.getY() + TimelineView::rulerH + TimelineView::vocalH, 60, 30, juce::Justification::centredLeft);
        g.drawText ("Bass",   x, laneArea.getY() + TimelineView::rulerH + TimelineView::vocalH + TimelineView::chordsH, 60, 30, juce::Justification::centredLeft);
    }
}

void ChordScoutEditor::resized()
{
    auto a = getLocalBounds().reduced (16);
    auto top = a.removeFromTop (40);
    top.removeFromLeft (168);
    loadBtn.setBounds (top.removeFromLeft (110).reduced (0, 4)); top.removeFromLeft (8);
    recBtn.setBounds (top.removeFromLeft (210).reduced (0, 4)); top.removeFromLeft (20);
    playBtn.setBounds (top.removeFromLeft (70).reduced (0, 4)); top.removeFromLeft (6);
    stopBtn.setBounds (top.removeFromLeft (60).reduced (0, 4)); top.removeFromLeft (20);
    keyCaption.setBounds (top.removeFromLeft (30));
    keyBox.setBounds (top.removeFromLeft (120).reduced (0, 5)); top.removeFromLeft (12);
    bpmLabel.setBounds (top.removeFromLeft (34));
    bpmEdit.setBounds (top.removeFromLeft (64).reduced (0, 5)); top.removeFromLeft (12);
    cpbLabel.setBounds (top.removeFromLeft (76));
    cpbBox.setBounds (top.removeFromLeft (54).reduced (0, 5)); top.removeFromLeft (12);
    zoomLabel.setBounds (top.removeFromLeft (40));
    zoomSlider.setBounds (top.removeFromLeft (110));

    a.removeFromTop (4);
    statusLabel.setBounds (a.removeFromTop (22));
    keyInfoLabel.setBounds (a.removeFromTop (24));
    a.removeFromTop (4);

    const int labelW = 90;
    auto lanes = a.removeFromTop (TimelineView::totalH + 14);
    laneArea = lanes.withWidth (labelW);
    auto lab = lanes.removeFromLeft (labelW);
    viewport.setBounds (lanes);
    const int vy = lab.getY();
    muteVocal.setBounds  (lab.getX() + 56, vy + TimelineView::rulerH + 3, 28, 24);
    muteChords.setBounds (lab.getX() + 56, vy + TimelineView::rulerH + TimelineView::vocalH + 3, 28, 24);
    muteBass.setBounds   (lab.getX() + 56, vy + TimelineView::rulerH + TimelineView::vocalH + TimelineView::chordsH + 3, 28, 24);

    a.removeFromTop (8);
    auto pr = a.removeFromTop (34);
    secPrev.setBounds (pr.removeFromLeft (34).reduced (0, 3));
    secLabel.setBounds (pr.removeFromLeft (150));
    secNext.setBounds (pr.removeFromLeft (34).reduced (0, 3)); pr.removeFromLeft (30);
    progPrev.setBounds (pr.removeFromLeft (34).reduced (0, 3));
    progLabel.setBounds (pr.removeFromLeft (340));
    progNext.setBounds (pr.removeFromLeft (34).reduced (0, 3)); pr.removeFromLeft (20);
    resetBtn.setBounds (pr.removeFromLeft (130).reduced (0, 3));

    a.removeFromTop (6);
    altCaption.setBounds (a.removeFromTop (24));
    auto chipRow = a.removeFromTop (42);
    const int cw = std::min (210, (chipRow.getWidth() - 4 * 8) / 5);
    for (int i = 0; i < 5; ++i) { chips[i].setBounds (chipRow.removeFromLeft (cw).reduced (0, 2)); chipRow.removeFromLeft (8); }

    a.removeFromTop (10);
    auto zones = a.removeFromBottom (52);
    const int zw = (zones.getWidth() - 12) / 2;
    midiZone.setBounds (zones.removeFromLeft (zw)); zones.removeFromLeft (12);
    wavZone.setBounds (zones);
    a.removeFromBottom (8);
    auto snd = a.removeFromBottom (30);
    soundLabel.setBounds (snd.removeFromLeft (84));
    soundBox.setBounds (snd.removeFromLeft (110).reduced (0, 2)); snd.removeFromLeft (16);
    cvolLabel.setBounds (snd.removeFromLeft (74));
    cvolSlider.setBounds (snd.removeFromLeft (110)); snd.removeFromLeft (16);
    svolLabel.setBounds (snd.removeFromLeft (64));
    svolSlider.setBounds (snd.removeFromLeft (110)); snd.removeFromLeft (16);
    hostAuditionBtn.setBounds (snd.removeFromLeft (300));
    repaint();
}
