#include "PluginEditor.h"

namespace
{
    const juce::Colour bgCol (0xff14161b), panelCol (0xff1e222a), accent (0xff3ddcc4), textDim (0xff8b93a1);

    juce::Colour cardColour (int root, bool rest)
    {
        if (rest) return juce::Colour (0xff22262e);
        return juce::Colour::fromHSV ((float) root / 12.0f, 0.42f, 0.58f, 1.0f);
    }
    juce::Font bold (float h)  { return juce::Font (juce::FontOptions (h, juce::Font::bold)); }
    juce::Font plain (float h) { return juce::Font (juce::FontOptions (h)); }

    const char* KEY_NAMES[12] = { "C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };
}

// ------------------------------------------------------------- ChordStrip
int ChordStrip::cardW() const { return (res && res->params.chordsPerBar > 1) ? 78 : 104; }

void ChordStrip::setResult (std::shared_ptr<const ce::Result> r)
{
    res = r;
    const int n = (res && res->valid) ? (int) res->slots.size() : 0;
    setSize (std::max (200, pad * 2 + n * (cardW() + gap)), headerH + cardH + 14);
    repaint();
}

void ChordStrip::paint (juce::Graphics& g)
{
    g.fillAll (bgCol);
    if (! res || ! res->valid)
    {
        g.setColour (textDim); g.setFont (plain (15.0f));
        g.drawText ("Chord suggestions will appear here.", getLocalBounds(), juce::Justification::centred);
        return;
    }
    const auto clip = g.getClipBounds();
    const int cw = cardW(), cpb = std::max (1, res->params.chordsPerBar);
    int prevSection = -1;
    for (int i = 0; i < (int) res->slots.size(); ++i)
    {
        const auto& s = res->slots[(size_t) i];
        const int x = pad + i * (cw + gap);
        if (! s.rest && s.section != prevSection)
        {
            prevSection = s.section;
            g.setColour (accent); g.setFont (bold (12.0f));
            g.drawText ("SECTION " + juce::String (s.section + 1) + "  " + juce::String (ce::formatTime (s.t0)),
                        x, 2, 220, 16, juce::Justification::left);
        }
        if (x + cw < clip.getX() || x > clip.getRight()) continue;
        const juce::Rectangle<float> r ((float) x, (float) headerH, (float) cw, (float) cardH);
        const bool rest = s.rest || s.chosen < 0;
        const int root = rest ? 0 : res->cands[(size_t) s.chosen].root;
        g.setColour (cardColour (root, rest));
        g.fillRoundedRectangle (r, 10.0f);
        if (i == selected) { g.setColour (juce::Colours::white); g.drawRoundedRectangle (r.reduced (1.0f), 10.0f, 2.5f); }

        juce::String tag = juce::String (i / cpb + 1);
        if (cpb > 1) tag += "." + juce::String (i % cpb + 1);
        g.setColour (juce::Colours::white.withAlpha (0.65f)); g.setFont (plain (12.0f));
        g.drawText ("bar " + tag, (int) r.getX() + 8, (int) r.getY() + 6, cw - 16, 14, juce::Justification::left);
        g.drawText (juce::String (ce::formatTime (s.t0)), (int) r.getX() + 8, (int) r.getY() + 6, cw - 16, 14, juce::Justification::right);
        if (rest)
        {
            g.setColour (textDim); g.setFont (bold (22.0f));
            g.drawText ("—", r.toNearestInt(), juce::Justification::centred);
            continue;
        }
        const auto& c = res->cands[(size_t) s.chosen];
        g.setColour (juce::Colours::white); g.setFont (bold (cw > 90 ? 30.0f : 24.0f));
        g.drawText (juce::String (c.name), r.toNearestInt().withTrimmedTop (30).withHeight (60), juce::Justification::centred);
        g.setColour (juce::Colours::white.withAlpha (0.75f)); g.setFont (plain (13.0f));
        g.drawText (juce::String::fromUTF8 (c.roman.c_str()), r.toNearestInt().withTrimmedTop (96).withHeight (20), juce::Justification::centred);
        if (s.chosen != s.best)
        {
            g.setColour (accent); g.setFont (bold (11.0f));
            g.drawText ("EDITED", r.toNearestInt().withTrimmedTop (122).withHeight (18), juce::Justification::centred);
        }
    }
}

void ChordStrip::mouseDown (const juce::MouseEvent& e)
{
    if (! res || ! res->valid) return;
    const int i = (e.x - pad) / (cardW() + gap);
    if (i >= 0 && i < (int) res->slots.size() && ! res->slots[(size_t) i].rest)
    {
        selected = i; repaint();
        if (onSelect) onSelect (i);
    }
}

// ------------------------------------------------------------- MidiDragZone
void MidiDragZone::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat().reduced (1.0f);
    g.setColour (panelCol); g.fillRoundedRectangle (r, 10.0f);
    g.setColour (accent.withAlpha (0.6f)); g.drawRoundedRectangle (r, 10.0f, 1.5f);
    g.setColour (juce::Colours::white); g.setFont (bold (15.0f));
    g.drawText ("Drag the chords as a MIDI clip into FL Studio  (grab here and drop on the Playlist or a Piano roll)",
                getLocalBounds(), juce::Justification::centred);
}

void MidiDragZone::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging || e.getDistanceFromDragStart() < 6) return;
    auto f = proc.writeMidiToTemp();
    if (! f.existsAsFile()) return;
    dragging = true;
    juce::DragAndDropContainer::performExternalDragDropOfFiles (juce::StringArray (f.getFullPathName()), false, this,
                                                                [this] { dragging = false; });
}

// ------------------------------------------------------------- Editor
ChordScoutEditor::ChordScoutEditor (ChordScoutProcessor& p)
    : AudioProcessorEditor (&p), proc (p), dragZone (p)
{
    laf.setColourScheme (juce::LookAndFeel_V4::getMidnightColourScheme());
    laf.setColour (juce::TextButton::buttonColourId, panelCol);
    laf.setColour (juce::TextButton::buttonOnColourId, accent.darker (0.3f));
    laf.setColour (juce::TextButton::textColourOnId, juce::Colours::black);
    setLookAndFeel (&laf);

    addAndMakeVisible (captureBtn); captureBtn.onClick = [this] { onCaptureButton(); };
    addAndMakeVisible (loadBtn);
    loadBtn.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser> ("Choose a vocal / acapella", juce::File(), "*.wav;*.mp3;*.flac;*.ogg;*.aif;*.aiff");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [this] (const juce::FileChooser& fc) { auto f = fc.getResult(); if (f.existsAsFile()) proc.loadFile (f); });
    };
    addAndMakeVisible (saveBtn);
    saveBtn.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser> ("Save chords as MIDI", juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("chords.mid"), "*.mid");
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
                              [this] (const juce::FileChooser& fc)
                              {
                                  auto f = fc.getResult();
                                  if (f == juce::File()) return;
                                  auto tmp = proc.writeMidiToTemp();
                                  if (tmp.existsAsFile()) tmp.copyFileTo (f);
                              });
    };
    addAndMakeVisible (resetBtn); resetBtn.onClick = [this] { proc.resetChosen(); };

    for (auto* l : { &bpmLabel, &cpbLabel, &keyLabelCaption })
    {
        addAndMakeVisible (*l); l->setColour (juce::Label::textColourId, textDim); l->setFont (plain (13.0f));
    }
    addAndMakeVisible (bpmEdit);
    bpmEdit.setInputRestrictions (6, "0123456789.");
    bpmEdit.setTextToShowWhenEmpty ("DAW tempo", textDim);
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

    addAndMakeVisible (auditionBtn);
    auditionBtn.setToggleState (proc.audition.load(), juce::dontSendNotification);
    auditionBtn.onClick = [this] { proc.audition = auditionBtn.getToggleState(); };
    addAndMakeVisible (volSlider);
    volSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    volSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    volSlider.setRange (0.0, 1.0, 0.01);
    volSlider.setValue (proc.auditionVolume.load(), juce::dontSendNotification);
    volSlider.onValueChange = [this] { proc.auditionVolume = (float) volSlider.getValue(); };

    addAndMakeVisible (statusLabel); statusLabel.setFont (plain (14.0f)); statusLabel.setColour (juce::Label::textColourId, juce::Colours::white);
    addAndMakeVisible (keyInfoLabel); keyInfoLabel.setFont (bold (15.0f)); keyInfoLabel.setColour (juce::Label::textColourId, accent);
    addAndMakeVisible (altCaption); altCaption.setFont (bold (14.0f)); altCaption.setColour (juce::Label::textColourId, juce::Colours::white);

    viewport.setViewedComponent (&strip, false);
    viewport.setScrollBarsShown (false, true);
    addAndMakeVisible (viewport);
    strip.onSelect = [this] (int i) { selectedSlot = i; refreshChips(); };

    for (int i = 0; i < 5; ++i)
    {
        addAndMakeVisible (chips[i]);
        chips[i].setClickingTogglesState (false);
        chips[i].onClick = [this, i]
        {
            if (selectedSlot >= 0 && chipCand[i] >= 0) proc.setChosen (selectedSlot, chipCand[i]);
        };
    }
    addAndMakeVisible (dragZone);

    strip.setResult (nullptr);
    refreshChips();
    setResizable (true, true);
    setResizeLimits (820, 560, 1600, 800);
    setSize (980, 600);
    startTimerHz (10);
}

ChordScoutEditor::~ChordScoutEditor()
{
    stopTimer();
    setLookAndFeel (nullptr);
}

void ChordScoutEditor::applyBpmText()
{
    const double v = bpmEdit.getText().getDoubleValue();
    proc.bpmOverride = (v >= 30.0 && v <= 300.0) ? v : 0.0;
    if (v < 30.0 || v > 300.0) bpmEdit.setText ("", false);
    proc.reanalyse();
}

void ChordScoutEditor::onCaptureButton()
{
    if (proc.getCaptureState() == ChordScoutProcessor::Idle) proc.armCapture();
    else if (proc.getCaptureState() == ChordScoutProcessor::Armed) proc.cancelCapture();
    else proc.stopCapture();
}

void ChordScoutEditor::filesDropped (const juce::StringArray& files, int, int)
{
    if (files.size() > 0) proc.loadFile (juce::File (files[0]));
}

void ChordScoutEditor::refreshChips()
{
    for (int i = 0; i < 5; ++i) { chips[i].setVisible (false); chipCand[i] = -1; }
    shown = proc.getResult();
    if (! shown || ! shown->valid || selectedSlot < 0 || selectedSlot >= (int) shown->slots.size() || shown->slots[(size_t) selectedSlot].rest)
    {
        altCaption.setText ("Click a chord card to see alternatives.", juce::dontSendNotification);
        return;
    }
    const auto& s = shown->slots[(size_t) selectedSlot];
    const int cpb = std::max (1, shown->params.chordsPerBar);
    altCaption.setText ("Bar " + juce::String (selectedSlot / cpb + 1) + " — suggested chord and alternatives (click one to use it):", juce::dontSendNotification);
    std::vector<int> list { s.best };
    for (int a : s.alts) list.push_back (a);
    for (size_t i = 0; i < list.size() && i < 5; ++i)
    {
        const auto& c = shown->cands[(size_t) list[i]];
        chipCand[i] = list[i];
        chips[i].setButtonText (juce::String (c.name) + "   " + juce::String::fromUTF8 (c.roman.c_str()) + (i == 0 ? "   (best)" : ""));
        chips[i].setColour (juce::TextButton::buttonColourId, list[i] == s.chosen ? accent.darker (0.4f) : panelCol);
        chips[i].setVisible (true);
    }
    resized();
}

void ChordScoutEditor::refreshResult()
{
    shown = proc.getResult();
    strip.setResult (shown);
    if (shown && shown->valid)
    {
        juce::String k = "Key: " + juce::String (shown->keyName()) + (shown->autoKey ? juce::String::formatted ("   (confidence %.2f)", shown->keyScore) : juce::String ("   (set by you)"));
        if (shown->autoKey && ! shown->otherKeys.empty())
        {
            k += "     also possible: ";
            for (size_t i = 0; i < shown->otherKeys.size() && i < 2; ++i)
            {
                const auto& o = shown->otherKeys[i];
                k += juce::String (ce::noteName (o.tonic, false)) + (o.minor ? " minor" : " major") + (i == 0 ? ", " : "");
            }
        }
        k += juce::String::formatted ("     |  Tempo used: %.0f BPM", shown->params.bpm);
        keyInfoLabel.setText (k, juce::dontSendNotification);
        if (selectedSlot >= (int) shown->slots.size()) selectedSlot = -1;
    }
    else
    {
        keyInfoLabel.setText ("", juce::dontSendNotification);
        selectedSlot = -1;
    }
    strip.setSelected (selectedSlot);
    refreshChips();
}

void ChordScoutEditor::timerCallback()
{
    const int st = proc.getCaptureState();
    if (st == ChordScoutProcessor::Idle)       captureBtn.setButtonText ("Capture");
    else if (st == ChordScoutProcessor::Armed) captureBtn.setButtonText ("Waiting for Play…  (cancel)");
    else                                       captureBtn.setButtonText (juce::String::formatted ("Recording %.0fs  (stop)", proc.getCapturedSeconds()));
    captureBtn.setToggleState (st != ChordScoutProcessor::Idle, juce::dontSendNotification);
    captureBtn.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xffd9534f));

    statusLabel.setText (proc.isBusy() ? "Analysing…" : proc.getStatus(), juce::dontSendNotification);

    if (proc.getResultVersion() != lastVersion)
    {
        lastVersion = proc.getResultVersion();
        refreshResult();
    }
}

void ChordScoutEditor::paint (juce::Graphics& g)
{
    g.fillAll (bgCol);
    g.setColour (accent); g.setFont (bold (24.0f));
    g.drawText ("ChordScout", 16, 10, 170, 32, juce::Justification::centredLeft);
}

void ChordScoutEditor::resized()
{
    auto a = getLocalBounds().reduced (16);
    auto top = a.removeFromTop (40);
    top.removeFromLeft (180);
    captureBtn.setBounds (top.removeFromLeft (230).reduced (0, 4)); top.removeFromLeft (8);
    loadBtn.setBounds (top.removeFromLeft (110).reduced (0, 4)); top.removeFromLeft (8);
    saveBtn.setBounds (top.removeFromLeft (110).reduced (0, 4)); top.removeFromLeft (8);
    resetBtn.setBounds (top.removeFromLeft (110).reduced (0, 4));

    a.removeFromTop (6);
    auto row = a.removeFromTop (30);
    bpmLabel.setBounds (row.removeFromLeft (34));
    bpmEdit.setBounds (row.removeFromLeft (80).reduced (0, 2)); row.removeFromLeft (16);
    cpbLabel.setBounds (row.removeFromLeft (80));
    cpbBox.setBounds (row.removeFromLeft (60).reduced (0, 2)); row.removeFromLeft (16);
    keyLabelCaption.setBounds (row.removeFromLeft (30));
    keyBox.setBounds (row.removeFromLeft (130).reduced (0, 2)); row.removeFromLeft (24);
    auditionBtn.setBounds (row.removeFromLeft (190));
    volSlider.setBounds (row.removeFromLeft (120));

    a.removeFromTop (8);
    statusLabel.setBounds (a.removeFromTop (24));
    keyInfoLabel.setBounds (a.removeFromTop (26));
    a.removeFromTop (6);
    viewport.setBounds (a.removeFromTop (strip.getHeight() + 14));
    a.removeFromTop (14);
    altCaption.setBounds (a.removeFromTop (24));
    auto chipRow = a.removeFromTop (44);
    const int cw = std::min (190, (chipRow.getWidth() - 4 * 8) / 5);
    for (int i = 0; i < 5; ++i) { chips[i].setBounds (chipRow.removeFromLeft (cw).reduced (0, 2)); chipRow.removeFromLeft (8); }
    a.removeFromTop (10);
    dragZone.setBounds (a.removeFromBottom (56));
}
