#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <cmath>

// ------------------------------------------------------------------ ChordSynth
void ChordSynth::prepare (double sr)
{
    smooth = 1.0f - std::exp (-1.0f / (0.008f * (float) sr));
    for (int i = 0; i < 24; ++i)
    {
        phase[i] = 0; gain[i] = 0; target[i] = 0;
        const int midi = i < 12 ? 60 + i : 36 + (i - 12);   // chord tones C4..B4, bass C2..B2
        inc[i] = (float) (juce::MathConstants<double>::twoPi * 440.0 * std::pow (2.0, (midi - 69) / 12.0) / sr);
    }
}

void ChordSynth::setChord (const ce::TimelineChord* c, bool chordsOn, bool bassOn)
{
    for (int k = 0; k < 24; ++k) target[k] = 0;
    if (c == nullptr || c->rest) return;
    if (chordsOn) for (int pc : c->c.pcs) target[pc] = 1.0f;
    if (bassOn)   target[12 + c->c.root] = 1.3f;
}

float ChordSynth::tick (int timbre)
{
    static const float W[3][4] = { { 1.0f, 0.35f, 0.12f, 0.0f }, { 1.0f, 0.8f, 0.6f, 0.4f }, { 1.0f, 0.5f, 0.33f, 0.25f } };
    const float* w = W[juce::jlimit (0, 2, timbre)];
    float sum = 0;
    for (int k = 0; k < 24; ++k)
    {
        gain[k] += smooth * (target[k] - gain[k]);
        if (gain[k] < 1.0e-4f && target[k] == 0.0f) continue;
        phase[k] += inc[k];
        if (phase[k] > juce::MathConstants<float>::twoPi) phase[k] -= juce::MathConstants<float>::twoPi;
        const float p = phase[k];
        const float v = k < 12 ? (w[0] * std::sin (p) + w[1] * std::sin (2 * p) + w[2] * std::sin (3 * p) + w[3] * std::sin (4 * p))
                               : std::sin (p) + 0.3f * std::sin (2 * p);
        sum += gain[k] * v;
    }
    return sum;
}

// ------------------------------------------------------------------ processor
ChordScoutProcessor::ChordScoutProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
{
    synth.prepare (44100.0);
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
    synth.prepare (sr);
    lastSlot = -2;
}

// ------------------------------------------------------------------ audio thread
void ChordScoutProcessor::processBlock (juce::AudioBuffer<float>& buf, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buf.getNumSamples();
    const int nch = buf.getNumChannels();
    const double sr = currentSampleRate;

    bool hostPlaying = false, havePpq = false;
    double ppq = 0.0, bpm = 0.0;
    int tsNum = 4, tsDen = 4;
    if (auto* ph = getPlayHead())
    {
        if (auto pos = ph->getPosition())
        {
            hostPlaying = pos->getIsPlaying();
            if (auto b = pos->getBpm()) { bpm = *b; hostBpm.store (bpm); }
            if (auto p = pos->getPpqPosition()) { ppq = *p; havePpq = true; hostPpqNow.store (ppq); }
            if (auto ts = pos->getTimeSignature()) { tsNum = ts->numerator; tsDen = ts->denominator; }
        }
    }

    // ---- capture from the DAW
    int st = state.load();
    if (st == Armed && (hostPlaying || ! havePpq))
    {
        capSampleRate = sr;
        capHavePpq = havePpq;
        capStartPpq = ppq;
        capStartPpqAtomic.store (ppq);
        capBpm = bpm > 0 ? bpm : hostBpm.load();
        capQuartersPerBar = tsDen > 0 ? (double) tsNum * 4.0 / (double) tsDen : 4.0;
        capLen.store (0);
        state.store (Recording);
        st = Recording;
    }
    if (st == Recording)
    {
        if (havePpq && ! hostPlaying)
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

    // ---- grab the current song (non-blocking)
    std::shared_ptr<const ce::Song> sg;
    std::shared_ptr<const std::vector<ce::TimelineChord>> tl;
    std::shared_ptr<const AudioData> au;
    {
        juce::SpinLock::ScopedTryLockType l (lock);
        if (l.isLocked()) { sg = song; tl = timeline; au = audio; }
    }
    const bool haveSong = sg && sg->valid && tl && ! tl->empty();

    const bool builtin = haveSong && au && builtinPlaying.load();
    const bool hostMode = haveSong && ! au && hostAudition.load() && hostPlaying && havePpq
                          && hostAligned.load() && bpm > 0;

    if (builtin || hostMode)
    {
        const auto& base = sg->base();
        const float cvol = chordVolume.load() * 0.05f;
        const float svol = songVolume.load();
        const bool vocalOn = ! muteVocal.load(), chordsOn = ! muteChords.load(), bassOn = ! muteBass.load();
        const int tb = timbre.load();
        const double slotLen = base.slotSeconds;
        const double slotQ = base.params.quartersPerBar / (double) base.params.chordsPerBar;
        const double gridOrigin = gridOriginPpq.load();

        double pos = rtPos;
        const double s = seekTo.exchange (-1.0);
        if (s >= 0) { pos = s; lastSlot = -2; }
        else if (! builtin) pos = 0;
        const double step = au ? 1.0 / sr : 0.0;

        for (int i = 0; i < n; ++i)
        {
            int slot;
            if (builtin) slot = (int) std::floor ((pos - base.gridStart) / slotLen);
            else         slot = (int) std::floor ((ppq + i * (bpm / 60.0 / sr) - gridOrigin) / slotQ);
            if (slot != lastSlot)
            {
                lastSlot = slot;
                synth.setChord (slot >= 0 && slot < (int) tl->size() ? &(*tl)[(size_t) slot] : nullptr, chordsOn, bassOn);
            }
            float out = synth.tick (tb) * cvol;
            if (builtin)
            {
                const double fi = pos * au->sr;
                const size_t i0 = (size_t) std::max(0.0, fi);
                if (i0 + 1 >= au->mono.size()) { builtinPlaying.store (false); pos = 0; break; }
                const float fr = (float) (fi - (double) i0);
                const float smp = au->mono[i0] * (1.0f - fr) + au->mono[i0 + 1] * fr;
                if (vocalOn) out += smp * svol;
                pos += step;
            }
            for (int ch = 0; ch < nch; ++ch) buf.getWritePointer (ch)[i] += out;
        }
        if (builtin) { rtPos = pos; playPosSec.store (pos); }
    }
    else
    {
        lastSlot = -2;
        synth.setChord (nullptr, false, false);
        if (au && ! builtinPlaying.load()) rtPos = playPosSec.load();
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

bool ChordScoutProcessor::hasBuiltinAudio() const
{
    juce::SpinLock::ScopedLockType l (lock);
    return audio != nullptr;
}

double ChordScoutProcessor::getPlayheadSeconds() const
{
    juce::SpinLock::ScopedLockType l (lock);
    if (audio) return playPosSec.load();
    const double ppq = hostPpqNow.load();
    if (ppq < 0 || ! song || ! song->valid || state.load() != Idle) return -1.0;
    const double bpm = song->base().params.bpm;
    return (ppq - capStartPpqAtomic.load()) * 60.0 / bpm;
}

void ChordScoutProcessor::armCapture()
{
    if (busy.load() || state.load() != Idle) return;
    builtinPlaying.store (false);
    capSampleRate = currentSampleRate;
    capCap = (size_t) (currentSampleRate * 60.0 * 6.0);     // max 6 minutes
    if (capBuf.size() < capCap) capBuf.assign (capCap, 0.0f);
    capLen.store (0);
    state.store (Armed);
    setStatus ("Armed - press Play in your DAW. Recording starts automatically and stops when playback stops.");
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
    setStatus ("Recording cancelled.");
}

void ChordScoutProcessor::startAnalysisFromCapture()
{
    const size_t len = capLen.load();
    if (len < (size_t) (capSampleRate * 2.0))
    {
        setStatus ("Recorded audio is too short (need at least 2 seconds).");
        return;
    }
    auto data = std::make_shared<AudioData>();
    data->mono.assign (capBuf.begin(), capBuf.begin() + (long) len);
    data->sr = capSampleRate;
    double bpm = bpmOverride.load() > 0 ? bpmOverride.load() : capBpm;
    double startSec = 1e9;
    bool aligned = false;
    if (capHavePpq && capBpm > 0)
    {
        const double offQ = std::fmod (capStartPpq, capQuartersPerBar);
        const double offQpos = offQ < 0 ? offQ + capQuartersPerBar : offQ;
        startSec = -offQpos * 60.0 / bpm;
        gridOriginPpq.store (capStartPpq - offQpos);
        aligned = (bpmOverride.load() <= 0.0);
    }
    startAnalysis (data, bpm, capQuartersPerBar, startSec, aligned);
    // recorded audio is not played back by the plugin (the DAW plays it): keep 'audio' empty
    juce::SpinLock::ScopedLockType l (lock);
    audio = nullptr;
}

void ChordScoutProcessor::startAnalysis (std::shared_ptr<const AudioData> data, double bpm, double qpb, double startSec, bool aligned)
{
    if (busy.exchange (true)) return;
    if (worker.joinable()) worker.join();
    setStatus ("Analysing the vocal...");
    hostAligned.store (false);
    worker = std::thread ([this, data, bpm, qpb, startSec, aligned]()
    {
        auto pt = std::make_shared<ce::PitchTrack> (ce::trackPitch (data->mono.data(), data->mono.size(), data->sr));
        ce::Params p = makeParams();
        p.bpm = bpm; p.quartersPerBar = qpb; p.startSeconds = startSec;
        auto sg = std::make_shared<ce::Song> (ce::buildSong (*pt, p));
        if (! sg->valid)
            setStatus ("No clear vocal/melody found. Try a cleaner acapella, or a louder input.");
        else
        {
            sg->peaks = std::make_shared<const std::vector<float>> (ce::makePeaks (data->mono.data(), data->mono.size(), data->sr, sg->peaksPerSecond));
            sg->duration = data->seconds();
            setStatus ("Done. Key: " + juce::String (sg->keyName()) + "  |  Click a chord for alternatives, use < > for other progressions.");
        }
        {
            juce::SpinLock::ScopedLockType l (lock);
            pitch = pt;
        }
        hostAligned.store (aligned && sg->valid);
        publish (sg);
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

void ChordScoutProcessor::publish (std::shared_ptr<const ce::Song> s)
{
    auto tl = std::make_shared<const std::vector<ce::TimelineChord>> (s->valid ? s->timeline() : std::vector<ce::TimelineChord>());
    {
        juce::SpinLock::ScopedLockType l (lock);
        song = s;
        timeline = tl;
    }
    songVersion.fetch_add (1);
}

std::shared_ptr<const ce::Song> ChordScoutProcessor::getSong() const
{
    juce::SpinLock::ScopedLockType l (lock);
    return song;
}

void ChordScoutProcessor::reanalyse()
{
    std::shared_ptr<const ce::PitchTrack> pt;
    std::shared_ptr<const ce::Song> old;
    {
        juce::SpinLock::ScopedLockType l (lock);
        pt = pitch; old = song;
    }
    if (! pt || pt->empty() || ! old || ! old->valid) return;
    ce::Params p = makeParams();
    const double ovr = bpmOverride.load();
    const auto& b = old->base().params;
    p.bpm = ovr > 0 ? ovr : b.bpm;
    p.quartersPerBar = b.quartersPerBar;
    p.startSeconds = b.startSeconds;
    auto sg = std::make_shared<ce::Song> (ce::buildSong (*pt, p));
    sg->peaks = old->peaks;
    sg->duration = old->duration;
    if (ovr > 0) hostAligned.store (false);
    publish (sg);
    if (sg->valid) setStatus ("Updated. Key: " + juce::String (sg->keyName()) + ".");
}

void ChordScoutProcessor::setSectionPick (int sec, int pick)
{
    auto cur = getSong();
    if (! cur || ! cur->valid || sec < 0 || sec >= cur->numSections()) return;
    auto copy = std::make_shared<ce::Song> (*cur);
    const int cnt = (int) copy->sectionList[(size_t) sec].size();
    copy->sectionPick[(size_t) sec] = ((pick % cnt) + cnt) % cnt;
    // a new progression replaces manual edits inside that section
    for (auto it = copy->edits.begin(); it != copy->edits.end();)
        it = (copy->sectionOfSlot (it->first) == sec) ? copy->edits.erase (it) : std::next (it);
    publish (copy);
}

void ChordScoutProcessor::setEdit (int slot, const ce::ChordSpec& c)
{
    auto cur = getSong();
    if (! cur || ! cur->valid) return;
    auto copy = std::make_shared<ce::Song> (*cur);
    copy->edits[slot] = c;
    publish (copy);
}

void ChordScoutProcessor::clearEdit (int slot)
{
    auto cur = getSong();
    if (! cur || ! cur->valid) return;
    auto copy = std::make_shared<ce::Song> (*cur);
    copy->edits.erase (slot);
    publish (copy);
}

void ChordScoutProcessor::clearAllEdits()
{
    auto cur = getSong();
    if (! cur || ! cur->valid) return;
    auto copy = std::make_shared<ce::Song> (*cur);
    copy->edits.clear();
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
    auto data = std::make_shared<AudioData>();
    data->sr = rd->sampleRate;
    data->mono.assign ((size_t) len, 0.0f);
    for (int c = 0; c < tmp.getNumChannels(); ++c)
        for (int i = 0; i < len; ++i) data->mono[(size_t) i] += tmp.getSample (c, i) / (float) tmp.getNumChannels();

    builtinPlaying.store (false);
    playPosSec.store (0.0); rtPos = 0.0;
    {
        juce::SpinLock::ScopedLockType l (lock);
        audio = data;
    }
    double bpm = bpmOverride.load() > 0 ? bpmOverride.load() : hostBpm.load();
    if (bpm <= 0) bpm = 120.0;
    startAnalysis (data, bpm, 4.0, 1e9, false);
}

void ChordScoutProcessor::togglePlay()
{
    if (! hasBuiltinAudio()) return;
    if (builtinPlaying.load()) { builtinPlaying.store (false); return; }
    seekTo.store (playPosSec.load());
    lastSlot = -2;
    builtinPlaying.store (true);
}

void ChordScoutProcessor::stopPlayback()
{
    builtinPlaying.store (false);
    playPosSec.store (0.0); rtPos = 0.0;
    seekTo.store (-1.0);
}

void ChordScoutProcessor::seek (double seconds)
{
    seconds = std::max (0.0, seconds);
    playPosSec.store (seconds);
    seekTo.store (seconds);
}

juce::File ChordScoutProcessor::writeMidiToTemp() const
{
    auto sg = getSong();
    if (! sg || ! sg->valid) return {};
    auto bytes = ce::chordsToMidi (sg->timeline(), sg->base().params.bpm, sg->base().gridStart, true);
    auto f = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("ChordScout_chords.mid");
    if (f.existsAsFile()) f.deleteFile();
    if (f.replaceWithData (bytes.data(), bytes.size())) return f;
    return {};
}

juce::File ChordScoutProcessor::writeWavToTemp() const
{
    auto sg = getSong();
    if (! sg || ! sg->valid) return {};
    const auto tl = sg->timeline();
    const double sr = 44100.0;
    const auto& base = sg->base();
    const double total = std::max (1.0, sg->duration - base.gridStart);
    const size_t n = (size_t) (total * sr);
    ChordSynth s; s.prepare (sr);
    std::vector<int16_t> pcm (n, 0);
    int last = -2;
    for (size_t i = 0; i < n; ++i)
    {
        const double t = (double) i / sr + base.gridStart;
        const int slot = (int) std::floor ((t - base.gridStart) / base.slotSeconds);
        if (slot != last)
        {
            last = slot;
            s.setChord (slot >= 0 && slot < (int) tl.size() ? &tl[(size_t) slot] : nullptr, true, true);
        }
        const float v = juce::jlimit (-1.0f, 1.0f, s.tick (timbre.load()) * 0.12f);
        pcm[i] = (int16_t) (v * 32000.0f);
    }
    juce::MemoryBlock mb;
    auto put32 = [&mb] (uint32_t v) { for (int k = 0; k < 4; ++k) { char c = (char) ((v >> (8 * k)) & 255); mb.append (&c, 1); } };
    auto put16 = [&mb] (uint16_t v) { for (int k = 0; k < 2; ++k) { char c = (char) ((v >> (8 * k)) & 255); mb.append (&c, 1); } };
    mb.append ("RIFF", 4); put32 ((uint32_t) (36 + n * 2)); mb.append ("WAVEfmt ", 8);
    put32 (16); put16 (1); put16 (1); put32 ((uint32_t) sr); put32 ((uint32_t) sr * 2); put16 (2); put16 (16);
    mb.append ("data", 4); put32 ((uint32_t) (n * 2));
    mb.append (pcm.data(), n * 2);
    auto f = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("ChordScout_chords.wav");
    if (f.existsAsFile()) f.deleteFile();
    if (f.replaceWithData (mb.getData(), mb.getSize())) return f;
    return {};
}

juce::AudioProcessorEditor* ChordScoutProcessor::createEditor() { return new ChordScoutEditor (*this); }

void ChordScoutProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    juce::XmlElement xml ("ChordScout");
    xml.setAttribute ("bpm", bpmOverride.load());
    xml.setAttribute ("cpb", chordsPerBar.load());
    xml.setAttribute ("key", keyChoice.load());
    xml.setAttribute ("host", hostAudition.load());
    xml.setAttribute ("cvol", (double) chordVolume.load());
    xml.setAttribute ("svol", (double) songVolume.load());
    xml.setAttribute ("tb", timbre.load());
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
            hostAudition = xml->getBoolAttribute ("host", false);
            chordVolume = (float) xml->getDoubleAttribute ("cvol", 0.5);
            songVolume = (float) xml->getDoubleAttribute ("svol", 0.8);
            timbre = xml->getIntAttribute ("tb", 0);
        }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new ChordScoutProcessor(); }
