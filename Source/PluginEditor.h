#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"

// Waveform + bar ruler + chord blocks + bass line, all on one time axis
class TimelineView : public juce::Component
{
public:
    static constexpr int pad = 10, rulerH = 26, vocalH = 96, chordsH = 74, bassH = 40;
    static constexpr int totalH = rulerH + vocalH + chordsH + bassH;

    std::function<void (int)> onSelectSlot;
    std::function<void (double)> onSeek;

    void setSong (std::shared_ptr<const ce::Song> s);
    void setZoom (double pixelsPerSecond);
    void setPlayhead (double seconds);
    void setSelected (int slot);
    double getZoom() const { return pps; }
    double timeToX (double t) const { return pad + (t - originT) * pps; }
    double xToTime (double x) const { return (x - pad) / pps + originT; }

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;

private:
    struct Span { double t0 = 1e18, t1 = -1e18; };
    void updateSize();
    int slotAtTime (double t) const;

    std::shared_ptr<const ce::Song> song;
    std::vector<ce::TimelineChord> tl;
    std::vector<Span> spans;
    double pps = 45.0, originT = 0.0, playhead = -1.0;
    float peakMax = 1.0f;
    int selected = -1;
};

// Drag-and-drop source for MIDI / WAV files (click = save dialog)
class ExportZone : public juce::Component
{
public:
    ExportZone (juce::String label, std::function<juce::File()> make) : text (label), makeFile (std::move (make)) {}
    std::function<void()> onClick;
    void paint (juce::Graphics&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
private:
    juce::String text;
    std::function<juce::File()> makeFile;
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
    void refreshSong();
    void refreshControls();
    void selectSlot (int slot);
    void selectSection (int sec, bool scroll);
    void onRecordButton();
    void applyBpmText();
    void saveCopyOf (const juce::File& tmp, const juce::String& wildcard, const juce::String& defName);

    ChordScoutProcessor& proc;
    juce::LookAndFeel_V4 laf;

    juce::TextButton loadBtn { "Load audio" }, recBtn { "Record from DAW" }, playBtn { "Play" }, stopBtn { "Stop" };
    juce::TextButton progPrev { "<" }, progNext { ">" }, secPrev { "<" }, secNext { ">" }, resetBtn { "Reset my edits" };
    juce::TextButton muteVocal { "M" }, muteChords { "M" }, muteBass { "M" };
    juce::Label bpmLabel { {}, "BPM" }, cpbLabel { {}, "Chords/bar" }, keyCaption { {}, "Key" };
    juce::Label zoomLabel { {}, "Zoom" }, soundLabel { {}, "Chord sound" }, cvolLabel { {}, "Chords vol" }, svolLabel { {}, "Song vol" };
    juce::TextEditor bpmEdit;
    juce::ComboBox cpbBox, keyBox, soundBox;
    juce::ToggleButton hostAuditionBtn { "Play chords with DAW (recorded mode)" };
    juce::Slider zoomSlider, cvolSlider, svolSlider;
    juce::Label statusLabel, keyInfoLabel, progLabel, secLabel, altCaption;

    TimelineView timeline;
    juce::Viewport viewport;
    juce::TextButton chips[5];
    ce::ChordSpec chipSpec[5];
    int chipIsBest[5] {};
    ExportZone midiZone, wavZone;
    std::unique_ptr<juce::FileChooser> chooser;

    int lastVersion = -1;
    int selectedSlot = -1, selectedSection = 0;
    std::shared_ptr<const ce::Song> shown;
    juce::Rectangle<int> laneArea;
};
