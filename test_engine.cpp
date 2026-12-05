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
    int bars = 20;
    size_t n = (size_t) ((bars * bar + 1.0) * sr);
    std::vector<float> x(n, 0.f);
    std::mt19937 rng(1); std::normal_distribution<float> nz(0, 0.002f);
    double ph = 0;
    for (size_t i = 0; i < n; ++i)
    {
        double t = i / sr - 0.5; float s = 0;
        if (t >= 0 && t < bars * bar)
        {
            int b = (int) (t / bar); double inb = t - b * bar; int k = (int) (inb / 0.6); double ink = inb - k * 0.6;
            bool gap = (b == 9);   // a silent bar -> section break
            if (!gap && k < 4 && ink < 0.5)
            {
                int note = prog[b % 4].notes[k];
                double f = 440 * std::pow(2.0, (note - 69) / 12.0);
                ph += 2 * M_PI * f / sr;
                float env = (float) std::min(1.0, std::min(ink / 0.02, (0.5 - ink) / 0.03));
                s = 0.3f * env * (std::sin(ph) + 0.5f * std::sin(2 * ph) + 0.25f * std::sin(3 * ph));
            }
        }
        x[i] = s + nz(rng);
    }
    PitchTrack pt = trackPitch(x.data(), x.size(), sr);
    Params p; p.bpm = bpm; p.startSeconds = 0.5;
    Song S = buildSong(pt, p);
    printf("valid=%d key=%s sections=%d\n", (int) S.valid, S.keyName().c_str(), S.numSections());
    for (int sec = 0; sec < S.numSections(); ++sec)
    {
        printf("section %d: %zu progressions:", sec + 1, S.sectionList[sec].size());
        for (int st : S.sectionList[sec])
        {
            printf("\n   [%s] ", styleName(st));
            for (size_t i = 0; i < S.styles[st].slots.size(); ++i)
                if (S.styles[0].slots[i].section == sec) printf("%s ", S.styles[st].cands[S.styles[st].slots[i].best].name.c_str());
        }
        printf("\n");
    }
    S.sectionPick[0] = 1;
    S.edits[0] = specOf(S.styles[0], 3);
    auto tl = S.timeline();
    printf("timeline %zu, slot0=%s edited=%d, slot1=%s\n", tl.size(), tl[0].c.name.c_str(), (int) tl[0].edited, tl[1].c.name.c_str());
    auto mid = chordsToMidi(tl, bpm, S.base().gridStart);
    printf("midi bytes %zu\n", mid.size());
    auto pk = makePeaks(x.data(), x.size(), sr);
    printf("peaks %zu\n", pk.size());
    std::vector<float> z(100000, 0.f);
    PitchTrack pz = trackPitch(z.data(), z.size(), sr); Song sz = buildSong(pz, Params());
    printf("silence valid=%d\n", (int) sz.valid);
}
