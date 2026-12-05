#pragma once
// Pure C++17 analysis engine (no JUCE dependency) so it can be unit-tested on its own.
#include <vector>
#include <string>
#include <cstdint>
#include <map>
#include <memory>

namespace ce
{
struct PitchTrack
{
    std::vector<float> t;      // seconds from start of audio
    std::vector<float> midi;   // NaN where unvoiced
    std::vector<float> prob;   // 0..1
    float tuning = 0.0f;       // singer's deviation from A=440, in semitones
    double duration = 0.0;
    bool empty() const { return t.size() < 2; }
};

struct Candidate
{
    std::string name;   // e.g. "Am7"
    std::string roman;  // e.g. "vi7"
    int root = 0;
    std::vector<int> pcs;
    float prior = 0.0f;
    float thick = 0.0f;   // small penalty for 4-note chords
};

struct Slot
{
    double t0 = 0, t1 = 0;
    bool rest = true;
    int best = -1;               // Viterbi pick
    int chosen = -1;             // what the user/plugin currently uses (starts = best)
    std::vector<int> alts;       // up to 4 alternatives, best-first
    int section = -1;
};

struct KeyGuess { float score; int tonic; bool minor; };

struct Params
{
    double bpm = 120.0;
    double quartersPerBar = 4.0;   // 4 for 4/4, 3 for 3/4, 3.0 for 6/8, ...
    int chordsPerBar = 1;          // 1 or 2
    double startSeconds = 1e9;     // >=1e8 means "auto: first voiced frame"
    int keyTonic = -1;             // -1 = auto
    bool keyMinor = false;
    int style = 0;                 // 0 best, 1 simple, 2 rich(7ths), 3 colourful, 4 relative key
};

struct Result
{
    bool valid = false;
    int tonic = 0;
    bool minor = false;
    bool autoKey = true;
    float keyScore = 0.0f;
    std::vector<KeyGuess> otherKeys;
    std::vector<Candidate> cands;
    std::vector<Slot> slots;
    int numSections = 0;
    Params params;
    double gridStart = 0.0;
    double slotSeconds = 0.0;
    std::string keyName() const;
};

std::string noteName(int pc, bool flats);

// audio -> pitch frames (mono float samples at sampleRate)
PitchTrack trackPitch(const float* mono, size_t n, double sampleRate);

// pitch frames -> chords
Result analyze(const PitchTrack& pt, const Params& p);

std::string formatTime(double seconds);

// ---- a whole song: 5 alternative progressions (styles) + per-section choice + manual edits
struct ChordSpec { std::string name, roman; int root = 0; std::vector<int> pcs; };
struct TimelineChord { double t0 = 0, t1 = 0; bool rest = true; bool edited = false; ChordSpec c; };

constexpr int NUM_STYLES = 5;
const char* styleName (int style);
ChordSpec specOf (const Result& r, int candIdx);

struct Song
{
    bool valid = false;
    std::vector<Result> styles;                 // NUM_STYLES results on the same time grid
    std::vector<std::vector<int>> sectionList;  // per section: distinct style indices, best first
    std::vector<int> sectionPick;               // per section: which entry of sectionList is shown
    std::map<int, ChordSpec> edits;             // slot -> user-chosen chord
    std::shared_ptr<const std::vector<float>> peaks;   // min/max pairs for the waveform
    double peaksPerSecond = 100.0;
    double duration = 0.0;

    const Result& base() const { return styles[0]; }
    int numSections() const { return (int) sectionList.size(); }
    int styleFor (int section) const;
    int sectionOfSlot (int slot) const;
    const Result& resultForSlot (int slot) const;
    TimelineChord chordAt (int slot) const;
    std::vector<TimelineChord> timeline() const;
    std::string keyName() const { return styles.empty() ? "" : styles[0].keyName(); }
};

Song buildSong (const PitchTrack& pt, const Params& p);
std::vector<float> makePeaks (const float* mono, size_t n, double sampleRate, double perSecond = 100.0);

// Standard MIDI File (format 0) of the timeline, starting at gridStart.
std::vector<uint8_t> chordsToMidi (const std::vector<TimelineChord>& tl, double bpm, double gridStart, bool includeBass = true);
}
