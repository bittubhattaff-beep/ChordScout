#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <cmath>

ChordScoutProcessor::ChordScoutProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
{
    startTimerHz (10);
}

ChordScoutProcessor::~ChordScoutProcessor()
{
    stopTimer();
    if (worker.joinable()) worker.join();
}

bool ChordScoutProcessor::isBusesLayoutSupported (const BusesLayout& l) const
{
    auto in = l.getMainInputChannelSet(), out = l.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo()) return false;
    return in == out;
}

void ChordScoutProcessor::prepareToPlay (double sr, int)
{
    currentSampleRate = sr;
    for (int i = 0; i < 24; ++i)
    {
        gains[i] = 0; targets[i] = 0; oscPhase[i] = 0;
        const int midi = i < 12 ? 60 + i : 36 + (i - 12);   // chord tones C4..B4, bass C2..B2
        oscInc[i] = (float) (juce::MathConstants<double>::twoPi * 440.0 * std::pow (2.0, (midi - 69) / 12.0) / sr);
    }
    lastSlot = -2;
}

// ------------------------------------------------------------------ audio thread
void ChordScoutProcessor::processBlock (juce::AudioBuffer<float>& buf, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buf.getNumSamples();
    const int nch = buf.getNumChannels();
    const double sr = currentSampleRate;

    bool playing = false, havePpq = false;
    double ppq = 0.0, bpm = 0.0;
    int tsNum = 4, tsDen = 4;
    if (auto* ph = getPlayHead())
    {
        if (auto pos = ph->getPosition())
        {
            playing = pos->getIsPlaying();
            if (auto b = pos->getBpm()) { bpm = *b; hostBpm.store (bpm); }
            if (auto p = pos->getPpqPosition()) { ppq = *p; havePpq = true; }
            if (auto ts = pos->getTimeSignature()) { tsNum = ts->numerator; tsDen = ts->denominator; }
        }
    }

    // ---- capture
    int st = state.load();
    if (st == Armed && (playing || ! havePpq))
    {
        // (if the host gives no transport info we start immediately)
        capSampleRate = sr;
        capHavePpq = havePpq;
        capStartPpq = ppq;
        capBpm = bpm > 0 ? bpm : hostBpm.load();
        capQuartersPerBar = tsDen > 0 ? (double) tsNum * 4.0 / (double) tsDen : 4.0;
        capLen.store (0);
        state.store (Recording);
        st = Recording;
    }
    if (st == Recording)
    {
        if (havePpq && ! playing)
        {
            state.store (Idle);
            captureDone.store (true);
        }
        else
        {
            size_t len = capLen.load();
            const size_t room = capCap > len ? capCap - len : 0;
            const int take = (int) std::min<size_t> ((size_t) n, room);
            const float* l = buf.getReadPointer (0);
            const float* r = nch > 1 ? buf.getReadPointer (1) : l;
            for (int i = 0; i < take; ++i) capBuf[len + (size_t) i] = 0.5f * (l[i] + r[i]);
            len += (size_t) take;
            capLen.store (len);
            if (take < n) { state.store (Idle); captureDone.store (true); }
        }
    }

    // ---- audition: play the chosen chords in sync with the host timeline
    if (audition.load() && playing && havePpq && hostAligned.load() && bpm > 0)
    {
        std::shared_ptr<const ce::Result> r;
        {
            juce::SpinLock::ScopedTryLockType l (resultLock);
            if (l.isLocked()) r = result;
        }
        if (r && r->valid)
        {
            const double slotQ = r->params.quartersPerBar / (double) r->params.chordsPerBar;
            const double ppqPerSample = bpm / 60.0 / sr;
            const double gridOrigin = gridOriginPpq.load();
            const float vol = auditionVolume.load() * 0.05f;
            const float smooth = 1.0f - std::exp (-1.0f / (0.006f * (float) sr));
            for (int i = 0; i < n; ++i)
            {
                const double q = ppq + i * ppqPerSample - gridOrigin;
                int slot = (int) std::floor (q / slotQ);
                if (slot != lastSlot)
                {
                    lastSlot = slot;
                    for (int k = 0; k < 24; ++k) targets[k] = 0;
                    if (slot >= 0 && slot < (int) r->slots.size())
                    {
                        const auto& s = r->slots[(size_t) slot];
                        if (! s.rest && s.chosen >= 0)
                        {
                            const auto& c = r->cands[(size_t) s.chosen];
                            for (int pc : c.pcs) targets[pc] = 1.0f;
                            targets[12 + c.root] = 1.2f;
                        }
                    }
                }
                float sum = 0;
                for (int k = 0; k < 24; ++k)
                {
                    gains[k] += smooth * (targets[k] - gains[k]);
                    if (gains[k] < 1.0e-4f && targets[k] == 0.0f) continue;
                    oscPhase[k] += oscInc[k];
                    if (oscPhase[k] > juce::MathConstants<float>::twoPi) oscPhase[k] -= juce::MathConstants<float>::twoPi;
                    const float p = oscPhase[k];
                    sum += gains[k] * (std::sin (p) + 0.4f * std::sin (2 * p) + 0.2f * std::sin (3 * p));
                }
                sum *= vol;
                for (int ch = 0; ch < nch; ++ch) buf.getWritePointer (ch)[i] += sum;
            }
        }
    }
    else
    {
        lastSlot = -2;
        for (int k = 0; k < 24; ++k) { gains[k] *= 0.9f; targets[k] = 0; }
    }
}

// ------------------------------------------------------------------ message thread
void ChordScoutProcessor::timerCallback()
{
    if (workerFinished.exchange (false))
    {
        if (worker.joinable()) worker.join();
        busy.store (false);
    }
    if (captureDone.exchange (false))
        startAnalysisFromCapture();
}

double ChordScoutProcessor::getCapturedSeconds() const
{
    return capSampleRate > 0 ? (double) capLen.load() / capSampleRate : 0.0;
}

juce::String ChordScoutProcessor::getStatus() const
{
    juce::SpinLock::ScopedLockType l (statusLock);
    return statusText;
}

void ChordScoutProcessor::armCapture()
{
    if (busy.load() || state.load() != Idle) return;
    capSampleRate = currentSampleRate;
    capCap = (size_t) (currentSampleRate * 60.0 * 6.0);     // max 6 minutes
    if (capBuf.size() < capCap) capBuf.assign (capCap, 0.0f);
    capLen.store (0);
    state.store (Armed);
    setStatus ("Armed — press Play in your DAW. Recording starts automatically and stops when playback stops.");
}

void ChordScoutProcessor::stopCapture()
{
    if (state.load() == Idle) return;
    state.store (Idle);
    captureDone.store (true);
}

void ChordScoutProcessor::cancelCapture()
{
    state.store (Idle);
    setStatus ("Capture cancelled.");
}

void ChordScoutProcessor::startAnalysisFromCapture()
{
    const size_t len = capLen.load();
    if (len < (size_t) (capSampleRate * 2.0))
    {
        setStatus ("Captured audio is too short (need at least 2 seconds).");
        return;
    }
    std::vector<float> audio (capBuf.begin(), capBuf.begin() + (long) len);
    double bpm = bpmOverride.load() > 0 ? bpmOverride.load() : capBpm;
    double startSec = 1e9;
    bool aligned = false;
    if (capHavePpq && capBpm > 0)
    {
        const double offQ = std::fmod (capStartPpq, capQuartersPerBar);      // quarters since last bar line
        const double offQpos = offQ < 0 ? offQ + capQuartersPerBar : offQ;
        startSec = -offQpos * 60.0 / bpm;
        gridOriginPpq.store (capStartPpq - offQpos);
        aligned = (bpmOverride.load() <= 0.0);
    }
    startAnalysis (std::move (audio), capSampleRate, bpm, capQuartersPerBar, startSec, aligned);
}

void ChordScoutProcessor::startAnalysis (std::vector<float> audio, double sr, double bpm, double qpb, double startSec, bool aligned)
{
    if (busy.exchange (true)) return;
    if (worker.joinable()) worker.join();
    setStatus ("Analysing…");
    hostAligned.store (false);
    worker = std::thread ([this, audio = std::move (audio), sr, bpm, qpb, startSec, aligned]()
    {
        auto pt = std::make_shared<ce::PitchTrack> (ce::trackPitch (audio.data(), audio.size(), sr));
        {
            juce::SpinLock::ScopedLockType l (resultLock);
            pitch = pt;
        }
        ce::Params p = makeParams();
        p.bpm = bpm; p.quartersPerBar = qpb; p.startSeconds = startSec;
        auto r = std::make_shared<ce::Result> (ce::analyze (*pt, p));
        if (! r->valid)
            setStatus ("No clear vocal/melody found. Try a cleaner vocal, or louder input.");
        else
            setStatus ("Done. Key: " + juce::String (r->keyName()) + ".  Click a chord to see alternatives.");
        hostAligned.store (aligned && r->valid);
        publish (r);
        workerFinished.store (true);
    });
}

ce::Params ChordScoutProcessor::makeParams() const
{
    ce::Params p;
    p.chordsPerBar = chordsPerBar.load();
    const int kc = keyChoice.load();
    if (kc >= 0) { p.keyTonic = kc / 2; p.keyMinor = (kc % 2) == 1; }
    return p;
}

void ChordScoutProcessor::publish (std::shared_ptr<const ce::Result> r)
{
    {
        juce::SpinLock::ScopedLockType l (resultLock);
        result = r;
    }
    resultVersion.fetch_add (1);
}

void ChordScoutProcessor::reanalyse()
{
    std::shared_ptr<const ce::PitchTrack> pt;
    std::shared_ptr<const ce::Result> old;
    {
        juce::SpinLock::ScopedLockType l (resultLock);
        pt = pitch; old = result;
    }
    if (! pt || pt->empty() || ! old) return;
    ce::Params p = makeParams();
    const double ovr = bpmOverride.load();
    p.bpm = ovr > 0 ? ovr : old->params.bpm;
    p.quartersPerBar = old->params.quartersPerBar;
    p.startSeconds = old->params.startSeconds;
    auto r = std::make_shared<ce::Result> (ce::analyze (*pt, p));
    if (ovr > 0) hostAligned.store (false);
    publish (r);
    if (r->valid) setStatus ("Updated. Key: " + juce::String (r->keyName()) + ".");
}

std::shared_ptr<const ce::Result> ChordScoutProcessor::getResult() const
{
    juce::SpinLock::ScopedLockType l (resultLock);
    return result;
}

void ChordScoutProcessor::setChosen (int slot, int candIdx)
{
    std::shared_ptr<const ce::Result> cur = getResult();
    if (! cur || slot < 0 || slot >= (int) cur->slots.size()) return;
    auto copy = std::make_shared<ce::Result> (*cur);
    copy->slots[(size_t) slot].chosen = candIdx;
    publish (copy);
}

void ChordScoutProcessor::resetChosen()
{
    std::shared_ptr<const ce::Result> cur = getResult();
    if (! cur) return;
    auto copy = std::make_shared<ce::Result> (*cur);
    for (auto& s : copy->slots) if (! s.rest) s.chosen = s.best;
    publish (copy);
}

void ChordScoutProcessor::loadFile (const juce::File& f)
{
    if (busy.load() || state.load() != Idle) return;
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (f));
    if (rd == nullptr || rd->lengthInSamples < 4096) { setStatus ("Could not read that audio file."); return; }
    const juce::int64 maxLen = (juce::int64) (rd->sampleRate * 60.0 * 8.0);
    const int len = (int) std::min<juce::int64> (rd->lengthInSamples, maxLen);
    juce::AudioBuffer<float> tmp ((int) std::max<unsigned> (1u, rd->numChannels), len);
    rd->read (&tmp, 0, len, 0, true, true);
    std::vector<float> mono ((size_t) len, 0.0f);
    for (int c = 0; c < tmp.getNumChannels(); ++c)
        for (int i = 0; i < len; ++i) mono[(size_t) i] += tmp.getSample (c, i) / (float) tmp.getNumChannels();
    double bpm = bpmOverride.load() > 0 ? bpmOverride.load() : hostBpm.load();
    if (bpm <= 0) bpm = 120.0;
    startAnalysis (std::move (mono), rd->sampleRate, bpm, 4.0, 1e9, false);
}

juce::File ChordScoutProcessor::writeMidiToTemp() const
{
    auto r = getResult();
    if (! r || ! r->valid) return {};
    auto bytes = ce::chordsToMidi (*r, true);
    auto f = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("ChordScout_chords.mid");
    if (f.existsAsFile()) f.deleteFile();
    if (f.replaceWithData (bytes.data(), bytes.size())) return f;
    return {};
}

juce::AudioProcessorEditor* ChordScoutProcessor::createEditor() { return new ChordScoutEditor (*this); }

void ChordScoutProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    juce::XmlElement xml ("ChordScout");
    xml.setAttribute ("bpm", bpmOverride.load());
    xml.setAttribute ("cpb", chordsPerBar.load());
    xml.setAttribute ("key", keyChoice.load());
    xml.setAttribute ("aud", audition.load());
    xml.setAttribute ("vol", (double) auditionVolume.load());
    copyXmlToBinary (xml, dest);
}

void ChordScoutProcessor::setStateInformation (const void* data, int size)
{
    if (auto xml = getXmlFromBinary (data, size))
        if (xml->hasTagName ("ChordScout"))
        {
            bpmOverride = xml->getDoubleAttribute ("bpm", 0.0);
            chordsPerBar = xml->getIntAttribute ("cpb", 1);
            keyChoice = xml->getIntAttribute ("key", -1);
            audition = xml->getBoolAttribute ("aud", false);
            auditionVolume = (float) xml->getDoubleAttribute ("vol", 0.5);
        }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new ChordScoutProcessor(); }
