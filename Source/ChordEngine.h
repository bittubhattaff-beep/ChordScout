#pragma once
// Pure C++17 analysis engine (no JUCE dependency) so it can be unit-tested on its own.
#include <vector>
#include <string>
#include <cstdint>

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

// Build a Standard MIDI File (format 0) of the currently chosen chords.
std::vector<uint8_t> chordsToMidi(const Result& r, bool includeBass = true);

std::string formatTime(double seconds);
}
