#include "Source/ChordEngine.h"
#include <cmath>
#include <cstdio>
#include <random>
using namespace ce;
int main()
{
    const double sr = 44100, bpm = 100, bar = 2.4;
    struct B { const char* n; int notes[4]; };
    std::vector<B> prog = {{"C",{64,67,64,60}},{"Am",{69,64,69,72}},{"F",{65,69,65,72}},{"G",{67,71,67,62}}};
    int bars = 12;
    size_t n = (size_t) ((bars * bar + 1.0) * sr);
    std::vector<float> x(n, 0.f);
    std::mt19937 rng(1); std::normal_distribution<float> nz(0, 0.002f);
    double ph = 0;
    for (size_t i = 0; i < n; ++i)
    {
        double t = i / sr - 0.5;
        float s = 0;
        if (t >= 0 && t < bars * bar)
        {
            int b = (int) (t / bar); double inb = t - b * bar; int k = (int) (inb / 0.6); double ink = inb - k * 0.6;
            if (k < 4 && ink < 0.5)
            {
                int note = prog[b % 4].notes[k] + 0;
                double f = 440 * std::pow(2.0, (note - 69) / 12.0);
                ph += 2 * M_PI * f / sr;
                float env = std::min(1.0, std::min(ink / 0.02, (0.5 - ink) / 0.03));
                s = 0.3f * env * (std::sin(ph) + 0.5f * std::sin(2 * ph) + 0.25f * std::sin(3 * ph));
            }
        }
        x[i] = s + nz(rng);
    }
    PitchTrack pt = trackPitch(x.data(), x.size(), sr);
    int voiced = 0; for (float m : pt.midi) if (!std::isnan(m)) ++voiced;
    printf("frames %zu voiced %d tuning %.3f\n", pt.t.size(), voiced, pt.tuning);
    Params p; p.bpm = bpm; p.startSeconds = 0.5;
    Result r = analyze(pt, p);
    printf("key: %s (%.2f) sections %d\n", r.keyName().c_str(), r.keyScore, r.numSections);
    for (auto& s : r.slots) if (!s.rest) printf("%s ", r.cands[s.chosen].name.c_str());
    printf("\n");
    auto mid = chordsToMidi(r);
    printf("midi bytes %zu\n", mid.size());
    FILE* f = fopen("/tmp/test.mid", "wb"); fwrite(mid.data(), 1, mid.size(), f); fclose(f);
    p.chordsPerBar = 2; p.keyTonic = 0; p.keyMinor = false;
    Result r2 = analyze(pt, p);
    for (auto& s : r2.slots) if (!s.rest) printf("%s ", r2.cands[s.chosen].name.c_str());
    printf("\n");
    // silence test
    std::vector<float> z(100000, 0.f);
    PitchTrack pz = trackPitch(z.data(), z.size(), sr); Result rz = analyze(pz, Params());
    printf("silence valid=%d\n", (int) rz.valid);
}
