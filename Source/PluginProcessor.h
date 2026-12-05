#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <thread>
#include <atomic>
#include <memory>
#include "ChordEngine.h"

struct AudioData
{
    std::vector<float> mono;
    double sr = 44100.0;
    double seconds() const { return sr > 0 ? (double) mono.size() / sr : 0.0; }
};

// small additive synth used for chord/bass audition and WAV export
struct ChordSynth
{
    float phase[24] {}, gain[24] {}, target[24] {}, inc[24] {};
    float smooth = 0.01f;
    void prepare (double sr);
    void setChord (const ce::TimelineChord* c, bool chordsOn, bool bassOn);
    float tick (int timbre);
};

class ChordScoutProcessor : public juce::AudioProcessor, private juce::Timer
{
public:
    enum CaptureState { Idle = 0, Armed = 1, Recording = 2 };

    ChordScoutProcessor();
    ~ChordScoutProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "ChordScout"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    // ---- UI-facing API (message thread)
    void armCapture();
    void stopCapture();
    void cancelCapture();
    void loadFile (const juce::File& f);
    void reanalyse();
    bool isBusy() const { return busy.load(); }
    int  getCaptureState() const { return state.load(); }
    double getCapturedSeconds() const;
    juce::String getStatus() const;
    int  getSongVersion() const { return songVersion.load(); }
    std::shared_ptr<const ce::Song> getSong() const;
    bool hasBuiltinAudio() const;

    void setSectionPick (int section, int pick);
    void setEdit (int slot, const ce::ChordSpec& c);
    void clearEdit (int slot);
    void clearAllEdits();

    // built-in playback (loaded file)
    void togglePlay();
    void stopPlayback();
    void seek (double seconds);
    bool isPlayingBuiltin() const { return builtinPlaying.load(); }
    double getPlayheadSeconds() const;        // -1 if unknown

    juce::File writeMidiToTemp() const;
    juce::File writeWavToTemp() const;
    double getHostBpm() const { return hostBpm.load(); }

    // settings (persisted)
    std::atomic<double> bpmOverride { 0.0 };
    std::atomic<int>    chordsPerBar { 1 };
    std::atomic<int>    keyChoice { -1 };       // -1 auto, else tonic*2 + minor
    std::atomic<bool>   hostAudition { false }; // play chords along with the DAW transport (recorded mode)
    std::atomic<float>  chordVolume { 0.5f };
    std::atomic<float>  songVolume { 0.8f };
    std::atomic<bool>   muteVocal { false }, muteChords { false }, muteBass { false };
    std::atomic<int>    timbre { 0 };

private:
    void timerCallback() override;
    void startAnalysisFromCapture();
    void startAnalysis (std::shared_ptr<const AudioData> data, double bpm, double qpb, double startSec, bool aligned);
    void publish (std::shared_ptr<const ce::Song> s);
    ce::Params makeParams() const;

    // capture from the DAW
    std::vector<float> capBuf;
    size_t capCap = 0;
    std::atomic<size_t> capLen { 0 };
    std::atomic<int> state { Idle };
    std::atomic<bool> captureDone { false };
    double capSampleRate = 44100.0;
    double capStartPpq = 0.0, capBpm = 120.0, capQuartersPerBar = 4.0;
    bool capHavePpq = false;
    std::atomic<double> hostBpm { 120.0 };
    std::atomic<double> hostPpqNow { -1.0 };
    std::atomic<double> capStartPpqAtomic { 0.0 };
    double currentSampleRate = 44100.0;

    // analysis
    std::thread worker;
    std::atomic<bool> busy { false };
    std::atomic<bool> workerFinished { false };
    mutable juce::SpinLock lock;
    std::shared_ptr<const ce::Song> song;
    std::shared_ptr<const std::vector<ce::TimelineChord>> timeline;
    std::shared_ptr<const ce::PitchTrack> pitch;
    std::shared_ptr<const AudioData> audio;       // loaded file (built-in mode)
    std::atomic<int> songVersion { 0 };
    std::atomic<bool> hostAligned { false };
    std::atomic<double> gridOriginPpq { 0.0 };
    juce::String statusText { "Load an audio file (acapella / vocal), or press Record and play it in the DAW." };
    mutable juce::SpinLock statusLock;
    void setStatus (const juce::String& s) { juce::SpinLock::ScopedLockType l (statusLock); statusText = s; }

    // built-in playback state
    std::atomic<bool> builtinPlaying { false };
    std::atomic<double> playPosSec { 0.0 };
    std::atomic<double> seekTo { -1.0 };
    double rtPos = 0.0;

    ChordSynth synth;
    int lastSlot = -2;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ChordScoutProcessor)
};
