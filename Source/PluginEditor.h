#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"

// Horizontal timeline of chord cards
class ChordStrip : public juce::Component
{
public:
    std::function<void (int)> onSelect;
    void setResult (std::shared_ptr<const ce::Result> r);
    void setSelected (int i) { selected = i; repaint(); }
    int getSelected() const { return selected; }
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
private:
    int cardW() const;
    std::shared_ptr<const ce::Result> res;
    int selected = -1;
    static constexpr int pad = 12, gap = 8, headerH = 22, cardH = 150;
};

// Drag this to FL Studio's playlist / piano roll to drop the chords as a MIDI clip
class MidiDragZone : public juce::Component
{
public:
    explicit MidiDragZone (ChordScoutProcessor& p) : proc (p) {}
    void paint (juce::Graphics&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override { dragging = false; }
private:
    ChordScoutProcessor& proc;
    bool dragging = false;
};

class ChordScoutEditor : public juce::AudioProcessorEditor,
                         public juce::FileDragAndDropTarget,
                         private juce::Timer
{
public:
    explicit ChordScoutEditor (ChordScoutProcessor&);
    ~ChordScoutEditor() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    bool isInterestedInFileDrag (const juce::StringArray&) override { return true; }
    void filesDropped (const juce::StringArray& files, int, int) override;

private:
    void timerCallback() override;
    void refreshResult();
    void refreshChips();
    void onCaptureButton();
    void applyBpmText();

    ChordScoutProcessor& proc;
    juce::LookAndFeel_V4 laf;

    juce::TextButton captureBtn { "Capture" }, loadBtn { "Load audio" }, saveBtn { "Save MIDI" }, resetBtn { "Reset edits" };
    juce::Label bpmLabel { {}, "BPM" }, cpbLabel { {}, "Chords / bar" }, keyLabelCaption { {}, "Key" };
    juce::TextEditor bpmEdit;
    juce::ComboBox cpbBox, keyBox;
    juce::ToggleButton auditionBtn { "Audition with playback" };
    juce::Slider volSlider;
    juce::Label statusLabel, keyInfoLabel, altCaption;
    ChordStrip strip;
    juce::Viewport viewport;
    juce::TextButton chips[5];
    int chipCand[5] { -1, -1, -1, -1, -1 };
    MidiDragZone dragZone;
    std::unique_ptr<juce::FileChooser> chooser;

    int lastVersion = -1;
    int selectedSlot = -1;
    std::shared_ptr<const ce::Result> shown;
};
