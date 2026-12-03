#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <thread>
#include <atomic>
#include <memory>
#include "ChordEngine.h"

class ChordScoutProcessor : public juce::AudioProcessor, private juce::Timer
{
public:
    enum CaptureState { Idle = 0, Armed = 1, Recording = 2 };

    ChordScoutProcessor();
    ~ChordScoutProcessor() override;

    // --- AudioProcessor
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

    // --- UI-facing API (message thread)
    void armCapture();            // wait for host play, then record
    void stopCapture();           // stop recording and analyse
    void cancelCapture();
    void loadFile (const juce::File& f);
    void reanalyse();             // re-run chord analysis from the stored pitch track (fast)
    bool isBusy() const { return busy.load(); }
    int  getCaptureState() const { return state.load(); }
    double getCapturedSeconds() const;
    juce::String getStatus() const;
    int  getResultVersion() const { return resultVersion.load(); }
    std::shared_ptr<const ce::Result> getResult() const;
    void setChosen (int slot, int candIdx);
    void resetChosen();
    juce::File writeMidiToTemp() const;   // returns File() if nothing to write
    double getHostBpm() const { return hostBpm.load(); }

    // settings (message thread; persisted)
    std::atomic<double> bpmOverride { 0.0 };   // 0 = use host
    std::atomic<int>    chordsPerBar { 1 };
    std::atomic<int>    keyChoice { -1 };      // -1 auto, else tonic*2 + (minor?1:0)
    std::atomic<bool>   audition { false };
    std::atomic<float>  auditionVolume { 0.5f };

private:
    void timerCallback() override;
    void startAnalysisFromCapture();
    void startAnalysis (std::vector<float> audio, double sr, double bpm, double qpb, double startSec, bool hostAligned);
    void publish (std::shared_ptr<const ce::Result> r);
    ce::Params makeParams() const;

    // capture
    std::vector<float> capBuf;
    size_t capCap = 0;
    std::atomic<size_t> capLen { 0 };
    std::atomic<int> state { Idle };
    std::atomic<bool> captureDone { false };
    double capSampleRate = 44100.0;
    double capStartPpq = 0.0, capBpm = 120.0, capQuartersPerBar = 4.0;
    bool capHavePpq = false;
    std::atomic<double> hostBpm { 120.0 };
    double currentSampleRate = 44100.0;

    // analysis
    std::thread worker;
    std::atomic<bool> busy { false };
    std::atomic<bool> workerFinished { false };
    mutable juce::SpinLock resultLock;
    std::shared_ptr<const ce::Result> result;
    std::shared_ptr<const ce::PitchTrack> pitch;
    std::atomic<int> resultVersion { 0 };
    // alignment info of the current result (for audition)
    std::atomic<bool> hostAligned { false };
    std::atomic<double> gridOriginPpq { 0.0 };
    juce::String statusText { "Ready. Press Capture, then play your vocal in the DAW — or drop an audio file here." };
    mutable juce::SpinLock statusLock;
    void setStatus (const juce::String& s) { juce::SpinLock::ScopedLockType l (statusLock); statusText = s; }

    // audition synth
    float oscPhase[24] {};
    float gains[24] {};
    float targets[24] {};
    int lastSlot = -2;
    float oscInc[24] {};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ChordScoutProcessor)
};
