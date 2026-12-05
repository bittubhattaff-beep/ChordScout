#include "ChordEngine.h"
#include <cmath>
#include <algorithm>
#include <limits>
#include <array>
#include <numeric>
#include <cstdio>

static constexpr double kPi = 3.14159265358979323846;

namespace ce
{
static const char* SHARP[12] = {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
static const char* FLAT[12]  = {"C","Db","D","Eb","E","F","Gb","G","Ab","A","Bb","B"};
static const double MAJOR_PROFILE[12] = {6.35,2.23,3.48,2.33,4.38,4.09,2.52,5.19,2.39,3.66,2.29,2.88};
static const double MINOR_PROFILE[12] = {6.33,2.68,3.52,5.38,2.60,3.53,2.54,4.75,3.98,2.69,3.34,3.17};

std::string noteName(int pc, bool flats) { pc = ((pc % 12) + 12) % 12; return flats ? FLAT[pc] : SHARP[pc]; }

static bool usesFlats(int tonic, bool minor)
{
    if (!minor) return tonic == 5 || tonic == 10 || tonic == 3 || tonic == 8 || tonic == 1;
    return tonic == 2 || tonic == 7 || tonic == 0 || tonic == 5 || tonic == 10 || tonic == 3;
}

std::string Result::keyName() const { return noteName(tonic, usesFlats(tonic, minor)) + (minor ? " minor" : " major"); }

std::string formatTime(double s)
{
    if (s < 0) s = 0;
    int m = (int) (s / 60.0), sec = (int) std::fmod(s, 60.0);
    char b[32]; snprintf(b, sizeof b, "%d:%02d", m, sec);
    return b;
}

// ---------------------------------------------------------------- pitch (YIN)
PitchTrack trackPitch(const float* x0, size_t n0, double sr0)
{
    PitchTrack out;
    out.duration = sr0 > 0 ? (double) n0 / sr0 : 0.0;
    if (n0 < 4096 || sr0 <= 0) return out;

    // cheap decimation to ~22 kHz (box filter + pick every k-th)
    int k = std::max(1, (int) std::floor(sr0 / 20000.0));
    std::vector<float> x;
    x.reserve(n0 / k + 1);
    for (size_t i = 0; i + k <= n0; i += k)
    {
        float s = 0; for (int j = 0; j < k; ++j) s += x0[i + j];
        x.push_back(s / (float) k);
    }
    const double sr = sr0 / k;
    const size_t n = x.size();

    const int W = 1024, hop = 512;
    const int tauMin = std::max(2, (int) (sr / 1000.0));
    const int tauMax = std::min((int) (sr / 70.0), W);
    const float thr = 0.15f;

    // loudness gate
    std::vector<float> rms;
    float peak = 0;
    for (size_t s = 0; s + W + tauMax <= n; s += hop)
    {
        double e = 0; for (int j = 0; j < W; ++j) e += (double) x[s + j] * x[s + j];
        float r = (float) std::sqrt(e / W);
        rms.push_back(r); peak = std::max(peak, r);
    }
    const float gate = std::max(0.003f, 0.03f * peak);

    std::vector<float> d(tauMax + 1), cm(tauMax + 1);
    const float NaN = std::numeric_limits<float>::quiet_NaN();
    size_t fi = 0;
    for (size_t s = 0; s + W + tauMax <= n; s += hop, ++fi)
    {
        float tsec = (float) ((s + W / 2) / sr);
        out.t.push_back(tsec);
        if (rms[fi] < gate) { out.midi.push_back(NaN); out.prob.push_back(0); continue; }

        for (int tau = 1; tau <= tauMax; ++tau)
        {
            double sum = 0;
            const float* a = &x[s]; const float* b = &x[s + tau];
            for (int j = 0; j < W; ++j) { float df = a[j] - b[j]; sum += (double) df * df; }
            d[tau] = (float) sum;
        }
        cm[0] = 1.0f;
        double run = 0;
        for (int tau = 1; tau <= tauMax; ++tau)
        {
            run += d[tau];
            cm[tau] = run > 1e-12 ? (float) (d[tau] * tau / run) : 1.0f;
        }
        int best = -1;
        for (int tau = tauMin; tau < tauMax; ++tau)
        {
            if (cm[tau] < thr)
            {
                while (tau + 1 < tauMax && cm[tau + 1] < cm[tau]) ++tau;
                best = tau; break;
            }
        }
        if (best < 0)
        {   // fall back to the global minimum if it is reasonably clear
            float mv = 1e9f; int mi = -1;
            for (int tau = tauMin; tau < tauMax; ++tau) if (cm[tau] < mv) { mv = cm[tau]; mi = tau; }
            if (mi > 0 && mv < 0.30f) best = mi;
        }
        if (best < 0) { out.midi.push_back(NaN); out.prob.push_back(0); continue; }

        double tauF = best;
        if (best > 1 && best < tauMax)
        {
            double a = cm[best - 1], b = cm[best], c = cm[best + 1];
            double den = a - 2 * b + c;
            if (std::fabs(den) > 1e-9) tauF = best + 0.5 * (a - c) / den;
        }
        double f0 = sr / tauF;
        float midi = (float) (69.0 + 12.0 * std::log2(f0 / 440.0));
        out.midi.push_back(midi);
        out.prob.push_back(std::min(1.0f, std::max(0.0f, 1.0f - cm[best])));
    }

    // tuning estimate (circular mean of the fractional part)
    double sx = 0, sy = 0;
    for (size_t i = 0; i < out.midi.size(); ++i)
    {
        if (std::isnan(out.midi[i])) continue;
        double frac = out.midi[i] - std::round(out.midi[i]);
        double ang = 2 * kPi * frac;
        sx += out.prob[i] * std::cos(ang); sy += out.prob[i] * std::sin(ang);
    }
    float tun = (sx == 0 && sy == 0) ? 0.0f : (float) (std::atan2(sy, sx) / (2 * kPi));
    out.tuning = tun;
    for (auto& m : out.midi) if (!std::isnan(m)) m -= tun;
    return out;
}

// ---------------------------------------------------------------- chord tables
struct Tpl { int off; int q; const char* roman; float prior; };
// q: 0 maj,1 min,2 dim,3 maj7,4 min7,5 dom7
static const std::vector<int> QI[6] = {{0,4,7},{0,3,7},{0,3,6},{0,4,7,11},{0,3,7,10},{0,4,7,10}};
static const char* QS[6] = {"","m","dim","maj7","m7","7"};

static const std::vector<Tpl> MAJOR_T = {
    {0,0,"I",0.10f},{2,1,"ii",0.06f},{4,1,"iii",0.00f},{5,0,"IV",0.09f},{7,0,"V",0.10f},{9,1,"vi",0.08f},{11,2,"vii\xC2\xB0",-0.08f},
    {0,3,"Imaj7",0.00f},{2,4,"ii7",0.02f},{4,4,"iii7",-0.04f},{5,3,"IVmaj7",0.00f},{7,5,"V7",0.05f},{9,4,"vi7",0.03f},
    {10,0,"bVII",-0.02f},{8,0,"bVI",-0.04f},{5,1,"iv",-0.03f},{3,0,"bIII",-0.06f},
    {4,0,"III (V/vi)",-0.08f},{9,0,"VI (V/ii)",-0.10f},{2,0,"II (V/V)",-0.08f},{0,5,"I7 (V/IV)",-0.10f}};
static const std::vector<Tpl> MINOR_T = {
    {0,1,"i",0.10f},{2,2,"ii\xC2\xB0",-0.08f},{3,0,"III",0.05f},{5,1,"iv",0.08f},{7,1,"v",0.02f},{7,0,"V",0.06f},{8,0,"VI",0.07f},{10,0,"VII",0.07f},
    {0,4,"i7",0.02f},{5,4,"iv7",0.02f},{7,5,"V7",0.04f},{3,3,"IIImaj7",-0.02f},{8,3,"VImaj7",-0.02f},{10,5,"VII7",-0.04f},
    {5,0,"IV (dorian)",-0.04f},{0,0,"I (picardy)",-0.12f}};

static std::vector<Candidate> buildCands(int tonic, bool minor, int style)
{
    bool fl = usesFlats(tonic, minor);
    std::vector<Candidate> v;
    for (const auto& t : (minor ? MINOR_T : MAJOR_T))
    {
        Candidate c;
        c.root = (tonic + t.off) % 12;
        for (int i : QI[t.q]) c.pcs.push_back((c.root + i) % 12);
        c.name = noteName(c.root, fl) + QS[t.q];
        c.roman = t.roman;
        const bool seventh = t.q >= 3;
        const bool colour = (t.prior <= -0.02f) && ! seventh && t.q != 2;   // borrowed / secondary chords
        float prior = t.prior;
        if (style == 1)      { if (seventh) prior -= 0.5f; if (colour) prior -= 0.4f; }
        else if (style == 2) { if (seventh) prior += 0.14f; }
        else if (style == 3) { if (colour) prior += 0.16f; }
        c.prior = prior;
        c.thick = (seventh && style != 2) ? 0.06f : 0.0f;
        v.push_back(c);
    }
    return v;
}

static std::vector<KeyGuess> detectKeys(const std::array<double,12>& w)
{
    std::vector<KeyGuess> res;
    double mw = std::accumulate(w.begin(), w.end(), 0.0) / 12.0;
    for (int m = 0; m < 2; ++m)
    {
        const double* prof = m ? MINOR_PROFILE : MAJOR_PROFILE;
        double mp = 0; for (int i = 0; i < 12; ++i) mp += prof[i]; mp /= 12.0;
        for (int t = 0; t < 12; ++t)
        {
            double sxy = 0, sxx = 0, syy = 0;
            for (int i = 0; i < 12; ++i)
            {
                double a = w[i] - mw, b = prof[((i - t) % 12 + 12) % 12] - mp; // profile rotated so tonic sits at index t
                sxy += a * b; sxx += a * a; syy += b * b;
            }
            double r = (sxx > 0 && syy > 0) ? sxy / std::sqrt(sxx * syy) : 0;
            res.push_back({(float) r, t, m == 1});
        }
    }
    std::sort(res.begin(), res.end(), [](const KeyGuess& a, const KeyGuess& b) { return a.score > b.score; });
    return res;
}

static float scoreSlot(const std::array<double,12>& w, const Candidate& c)
{
    double tot = 0; for (double v : w) tot += v;
    double in = 0; for (int p : c.pcs) in += w[p];
    double out = tot - in;
    double s = in - 0.6 * out + 0.30 * w[c.root] + 0.10 * w[c.pcs[1]];
    return (float) (s - c.thick + c.prior);
}

static float transBonus(const Candidate& a, const Candidate& b, bool same)
{
    if (same) return 0.04f;
    int d = ((b.root - a.root) % 12 + 12) % 12;
    switch (d) { case 0: return 0.02f; case 5: return 0.12f; case 7: return 0.07f; case 2: return 0.05f;
                 case 9: return 0.05f; case 10: return 0.03f; case 3: return 0.03f; default: return 0.0f; }
}

Result analyze(const PitchTrack& pt, const Params& p)
{
    Result R; R.params = p;
    if (pt.empty()) return R;
    const size_t F = pt.t.size();
    std::vector<int> pc(F, 0);
    std::vector<float> wt(F, 0.f);
    double firstVoiced = -1;
    std::array<double,12> glob{}; glob.fill(0);
    for (size_t i = 0; i < F; ++i)
    {
        if (std::isnan(pt.midi[i])) continue;
        pc[i] = ((int) std::lround(pt.midi[i]) % 12 + 12) % 12;
        wt[i] = pt.prob[i];
        glob[pc[i]] += wt[i];
        if (firstVoiced < 0) firstVoiced = pt.t[i];
    }
    if (firstVoiced < 0) return R;

    auto keys = detectKeys(glob);
    if (p.keyTonic >= 0) { R.tonic = p.keyTonic; R.minor = p.keyMinor; R.autoKey = false; R.keyScore = 0; }
    else { R.tonic = keys[0].tonic; R.minor = keys[0].minor; R.keyScore = keys[0].score; R.autoKey = true; }
    if (p.style == 4)   // relative key reading of the same melody
    {
        if (R.minor) { R.tonic = (R.tonic + 3) % 12; R.minor = false; }
        else         { R.tonic = (R.tonic + 9) % 12; R.minor = true; }
    }
    for (size_t i = 0; i < keys.size() && R.otherKeys.size() < 3; ++i)
        if (!(keys[i].tonic == R.tonic && keys[i].minor == R.minor)) R.otherKeys.push_back(keys[i]);
    R.cands = buildCands(R.tonic, R.minor, p.style);

    const double beat = 60.0 / p.bpm;
    const double slotLen = beat * p.quartersPerBar / std::max(1, p.chordsPerBar);
    double start = (p.startSeconds > 1e8) ? firstVoiced : p.startSeconds;
    R.gridStart = start; R.slotSeconds = slotLen;
    const double hopT = pt.t[1] - pt.t[0];
    const double fps = slotLen / hopT;
    int nSlots = (int) std::ceil((pt.duration - start) / slotLen);
    if (nSlots < 1) return R;
    // trim trailing empty tail later via 'rest'

    std::vector<std::array<double,12>> W(nSlots);
    R.slots.resize(nSlots);
    // bucket frames
    for (int k = 0; k < nSlots; ++k) { W[k].fill(0); R.slots[k].t0 = start + k * slotLen; R.slots[k].t1 = R.slots[k].t0 + slotLen; }
    std::vector<double> mass(nSlots, 0.0);
    for (size_t i = 0; i < F; ++i)
    {
        if (wt[i] <= 0) continue;
        int k = (int) std::floor((pt.t[i] - start) / slotLen);
        if (k < 0 || k >= nSlots) continue;
        double boost = (pt.t[i] < R.slots[k].t0 + beat) ? 1.5 : 1.0;
        W[k][pc[i]] += wt[i] * boost;
        mass[k] += wt[i];
    }
    std::vector<int> active;
    for (int k = 0; k < nSlots; ++k)
    {
        R.slots[k].rest = mass[k] < 0.12 * fps;
        if (!R.slots[k].rest)
        {
            double tot = 0; for (double v : W[k]) tot += v;
            for (double& v : W[k]) v /= tot;
            active.push_back(k);
        }
    }
    if (active.empty()) return R;

    const int N = (int) R.cands.size(), T = (int) active.size();
    std::vector<std::vector<float>> E(T, std::vector<float>(N));
    for (int t = 0; t < T; ++t) for (int j = 0; j < N; ++j) E[t][j] = scoreSlot(W[active[t]], R.cands[j]);

    std::vector<std::vector<float>> tr(N, std::vector<float>(N));
    for (int i = 0; i < N; ++i) for (int j = 0; j < N; ++j) tr[i][j] = transBonus(R.cands[i], R.cands[j], i == j);

    std::vector<std::vector<float>> dp(T, std::vector<float>(N, 0.f));
    std::vector<std::vector<int>> bp(T, std::vector<int>(N, 0));
    dp[0] = E[0];
    for (int t = 1; t < T; ++t)
        for (int j = 0; j < N; ++j)
        {
            float bv = -1e9f; int bi = 0;
            for (int i = 0; i < N; ++i) { float v = dp[t-1][i] + tr[i][j]; if (v > bv) { bv = v; bi = i; } }
            dp[t][j] = bv + E[t][j]; bp[t][j] = bi;
        }
    std::vector<int> path(T);
    path[T-1] = (int) (std::max_element(dp[T-1].begin(), dp[T-1].end()) - dp[T-1].begin());
    for (int t = T - 1; t > 0; --t) path[t-1] = bp[t][path[t]];

    for (int t = 0; t < T; ++t)
    {
        Slot& s = R.slots[active[t]];
        s.best = path[t]; s.chosen = s.best;
        std::vector<int> ord(N); std::iota(ord.begin(), ord.end(), 0);
        std::sort(ord.begin(), ord.end(), [&](int a, int b) { return E[t][a] > E[t][b]; });
        for (int j : ord) if (j != s.best && s.alts.size() < 4) s.alts.push_back(j);
    }

    // sections: split at rests of >= 1 bar, cap at 8 bars
    int cpb = std::max(1, p.chordsPerBar), sec = 0, inSec = 0, restRun = 0;
    for (int k = 0; k < nSlots; ++k)
    {
        if (R.slots[k].rest) { if (++restRun >= cpb && inSec > 0) { ++sec; inSec = 0; } continue; }
        restRun = 0;
        R.slots[k].section = sec;
        if (++inSec >= 8 * cpb) { ++sec; inSec = 0; }
    }
    R.numSections = sec + (inSec > 0 ? 1 : 0);
    R.valid = true;
    return R;
}

// ---------------------------------------------------------------- MIDI export
static void vlq(std::vector<uint8_t>& o, uint32_t v)
{
    uint8_t b[5]; int n = 0; b[n++] = v & 0x7F;
    while ((v >>= 7) > 0) b[n++] = (uint8_t) ((v & 0x7F) | 0x80);
    while (n--) o.push_back(b[n]);
}
static void be32(std::vector<uint8_t>& o, uint32_t v) { for (int s = 24; s >= 0; s -= 8) o.push_back((uint8_t) (v >> s)); }
static void be16(std::vector<uint8_t>& o, uint16_t v) { o.push_back((uint8_t) (v >> 8)); o.push_back((uint8_t) v); }

std::vector<uint8_t> chordsToMidi(const std::vector<TimelineChord>& tl, double bpm, double gridStart, bool includeBass)
{
    const int PPQ = 480;
    struct Ev { uint32_t tick; int on; int note; };
    std::vector<Ev> evs;
    const double ticksPerSec = bpm / 60.0 * PPQ;
    for (const auto& s : tl)
    {
        if (s.rest) continue;
        const auto& c = s.c;
        uint32_t a = (uint32_t) std::max(0.0, (double) std::llround((s.t0 - gridStart) * ticksPerSec));
        uint32_t b = (uint32_t) std::max(0.0, (double) std::llround((s.t1 - gridStart) * ticksPerSec));
        if (b > a + 10) b -= 5;
        for (int pc : c.pcs)
        {
            int note = 60 + ((pc - 60) % 12 + 12) % 12;
            evs.push_back({a, 1, note}); evs.push_back({b, 0, note});
        }
        if (includeBass)
        {
            int note = 36 + ((c.root - 36) % 12 + 12) % 12;
            evs.push_back({a, 1, note}); evs.push_back({b, 0, note});
        }
    }
    std::stable_sort(evs.begin(), evs.end(), [](const Ev& x, const Ev& y) { if (x.tick != y.tick) return x.tick < y.tick; return x.on < y.on; });

    std::vector<uint8_t> trk;
    uint32_t mpqn = (uint32_t) std::llround(60000000.0 / bpm);
    vlq(trk, 0); trk.push_back(0xFF); trk.push_back(0x51); trk.push_back(3);
    trk.push_back((mpqn >> 16) & 255); trk.push_back((mpqn >> 8) & 255); trk.push_back(mpqn & 255);
    uint32_t last = 0;
    for (const auto& e : evs)
    {
        vlq(trk, e.tick - last); last = e.tick;
        trk.push_back(e.on ? 0x90 : 0x80); trk.push_back((uint8_t) e.note); trk.push_back(e.on ? 90 : 0);
    }
    vlq(trk, 0); trk.push_back(0xFF); trk.push_back(0x2F); trk.push_back(0);

    std::vector<uint8_t> f;
    const char* mthd = "MThd"; for (int i = 0; i < 4; ++i) f.push_back(mthd[i]);
    be32(f, 6); be16(f, 0); be16(f, 1); be16(f, PPQ);
    const char* mtrk = "MTrk"; for (int i = 0; i < 4; ++i) f.push_back(mtrk[i]);
    be32(f, (uint32_t) trk.size());
    f.insert(f.end(), trk.begin(), trk.end());
    return f;
}

// ---------------------------------------------------------------- song
const char* styleName(int s)
{
    static const char* n[NUM_STYLES] = {"Best match", "Simple triads", "Rich (7ths)", "Colourful", "Relative key"};
    return n[std::max(0, std::min(NUM_STYLES - 1, s))];
}

ChordSpec specOf(const Result& r, int idx)
{
    ChordSpec s;
    if (idx < 0 || idx >= (int) r.cands.size()) return s;
    const auto& c = r.cands[(size_t) idx];
    s.name = c.name; s.roman = c.roman; s.root = c.root; s.pcs = c.pcs;
    return s;
}

int Song::styleFor(int sec) const
{
    if (sec < 0 || sec >= (int) sectionList.size()) return 0;
    const auto& l = sectionList[(size_t) sec];
    int pick = sec < (int) sectionPick.size() ? sectionPick[(size_t) sec] : 0;
    pick = std::max(0, std::min((int) l.size() - 1, pick));
    return l[(size_t) pick];
}

int Song::sectionOfSlot(int slot) const
{
    if (styles.empty() || slot < 0 || slot >= (int) styles[0].slots.size()) return -1;
    return styles[0].slots[(size_t) slot].section;
}

const Result& Song::resultForSlot(int slot) const
{
    int sec = sectionOfSlot(slot);
    return styles[(size_t) (sec < 0 ? 0 : styleFor(sec))];
}

TimelineChord Song::chordAt(int slot) const
{
    TimelineChord t;
    const auto& s0 = styles[0].slots[(size_t) slot];
    t.t0 = s0.t0; t.t1 = s0.t1;
    if (s0.rest) return t;
    auto it = edits.find(slot);
    if (it != edits.end()) { t.rest = false; t.edited = true; t.c = it->second; return t; }
    const Result& R = resultForSlot(slot);
    const Slot& s = R.slots[(size_t) slot];
    if (s.rest || s.best < 0) return t;
    t.rest = false; t.c = specOf(R, s.best);
    return t;
}

std::vector<TimelineChord> Song::timeline() const
{
    std::vector<TimelineChord> v;
    if (! valid) return v;
    for (int i = 0; i < (int) styles[0].slots.size(); ++i) v.push_back(chordAt(i));
    return v;
}

Song buildSong(const PitchTrack& pt, const Params& base)
{
    Song S;
    for (int st = 0; st < NUM_STYLES; ++st)
    {
        Params p = base; p.style = st;
        S.styles.push_back(analyze(pt, p));
    }
    if (! S.styles[0].valid) return S;
    for (int st = 1; st < NUM_STYLES; ++st)
        if (! S.styles[(size_t) st].valid || S.styles[(size_t) st].slots.size() != S.styles[0].slots.size())
            S.styles[(size_t) st] = S.styles[0];

    const int nSec = S.styles[0].numSections;
    S.sectionList.assign((size_t) nSec, {});
    S.sectionPick.assign((size_t) nSec, 0);
    for (int sec = 0; sec < nSec; ++sec)
    {
        std::vector<std::string> seen;
        for (int st = 0; st < NUM_STYLES; ++st)
        {
            std::string sig;
            const auto& R = S.styles[(size_t) st];
            for (size_t i = 0; i < R.slots.size(); ++i)
                if (S.styles[0].slots[i].section == sec && R.slots[i].best >= 0)
                    sig += R.cands[(size_t) R.slots[i].best].name + "|";
            if (std::find(seen.begin(), seen.end(), sig) == seen.end())
            {
                seen.push_back(sig);
                S.sectionList[(size_t) sec].push_back(st);
            }
        }
    }
    S.peaksPerSecond = 100.0;
    S.duration = pt.duration;
    S.valid = true;
    return S;
}

std::vector<float> makePeaks(const float* x, size_t n, double sr, double perSec)
{
    const size_t per = (size_t) std::max(1.0, sr / perSec);
    const size_t bins = n / per + 1;
    std::vector<float> out(bins * 2, 0.0f);
    for (size_t b = 0; b < bins; ++b)
    {
        float lo = 0, hi = 0;
        const size_t a = b * per, e = std::min(n, a + per);
        for (size_t i = a; i < e; ++i) { lo = std::min(lo, x[i]); hi = std::max(hi, x[i]); }
        out[b * 2] = lo; out[b * 2 + 1] = hi;
    }
    return out;
}
}
