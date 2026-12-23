// SPDX-License-Identifier: GPL-3.0-or-later
#include "crosspad/live/StateFeed.hpp"
#include "crosspad/live/ReadOnly.hpp"

#include "crosspad/audio/IInputGain.hpp"
#include "crosspad/audio/IInputPairs.hpp"
#include "crosspad/audio/IOutputLevels.hpp"
#include "crosspad/kit/IKitManager.hpp"
#include "crosspad/platform/PlatformServices.hpp"
#include "crosspad/sampletools/ISampleTools.hpp"
#include "crosspad/sequencer/SequencerController.hpp"
#include "crosspad/song/ISongEngine.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

namespace crosspad::live {
namespace {

std::atomic<bool> s_readOnly{false};

/// The least time between two frames of a section.
uint32_t interval(Section s)
{
    switch (s) {
        case Section::Leds:   return 33;
        case Section::Work:
        case Section::Meters: return 100;
        default:              return 0;
    }
}

/// The same but for where it is by now.
bool sameButPosition(Transport a, const Transport& b)
{
    a.progress = b.progress; a.bars = b.bars; a.frac = b.frac; a.seqBars = b.seqBars; a.songBars = b.songBars;
    uint8_t x[kMaxPayload], y[kMaxPayload];
    const size_t n = encode(a, x), m = encode(b, y);
    return n == m && !std::memcmp(x, y, n);
}

uint8_t percent(uint64_t part, uint64_t whole)
{
    return whole ? (uint8_t)std::min<uint64_t>(100, part * 100 / whole) : 0;
}

std::string underRoot(const std::string& path, const char* root)
{
    const size_t n = root ? std::strlen(root) : 0;
    return n && path.compare(0, n, root) == 0 ? path.substr(n) : path;
}

} // namespace

void setCardReadOnly(bool on) { s_readOnly.store(on); }
bool cardReadOnly() { return s_readOnly.load(std::memory_order_relaxed); }

void StateFeed::store(Section id, const uint8_t* b, size_t n, uint32_t tick, bool force)
{
    std::lock_guard<std::mutex> l(mutex_);
    Slot& s = slots_[(uint8_t)id - 1];
    if (!force && s.size == n && !std::memcmp(s.bytes, b, n)) return;
    std::memcpy(s.bytes, b, n);
    s.size = (uint16_t)n;
    s.tick = tick;
    s.due = true;
}

void StateFeed::put(const Transport& s, uint32_t tick)
{
    /* Running, the position alone is no news before kTransportMs: the computer
     * runs it on at the tempo. */
    if (haveLast_ && s.running() && sameButPosition(s, last_) && tick - lastTick_ < kTransportMs) return;
    last_ = s;
    lastTick_ = tick;
    haveLast_ = true;
    uint8_t b[kMaxPayload];
    const size_t n = encode(s, b);
    store(Section::Transport, b, n, tick, s.running());
}

void StateFeed::again()
{
    std::lock_guard<std::mutex> l(mutex_);
    for (Slot& s : slots_) { s.due = s.size > 0; s.sent = false; }
}

size_t StateFeed::next(uint8_t* out, uint32_t nowMs)
{
    std::lock_guard<std::mutex> l(mutex_);
    for (uint8_t i = 0; i < kSections; ++i) {
        const uint8_t at = (uint8_t)((turn_ + i) % kSections);
        Slot& s = slots_[at];
        const Section id = (Section)(at + 1);
        if (!s.due || (s.sent && nowMs - s.sentAt < interval(id))) continue;
        s.due = false;
        s.sent = true;
        s.sentAt = nowMs;
        turn_ = (uint8_t)((at + 1) % kSections);
        const size_t n = frame(out, id, seq_, s.tick, s.bytes, s.size);
        seq_ = (seq_ + 1) % kSeqSpan;
        return n;
    }
    return 0;
}

// ── What core knows ─────────────────────────────────────────────────────────

Transport readTransport()
{
    Transport t;
    auto& ps = getPlatformServices();
    if (const SequencerController* sq = ps.sequencer) {
        t.seqMode = (uint8_t)sq->getMode();
        t.seqState = (uint8_t)sq->getState();
        t.scene = sq->getActiveScene();
        t.pendingScene = sq->getPendingScene();
        t.sceneBars = sq->getSceneBars(t.scene);
        t.countInLeft = sq->getCountInLeft();
        t.songMode = sq->getSongMode();
        t.songPos = sq->getSongPosition();
        t.songPass = sq->getSongPass();
        t.click = sq->getClickActive();
        t.bpm = sq->getBpm();
        t.progress = std::clamp(sq->getProgress(), 0.0f, 1.0f);
    }
    if (ISongEngine* se = ps.songEngine) {
        t.playing = se->playing();
        t.songCountIn = se->countInBeatsLeft();
        t.take = (uint8_t)se->seqTake();
        t.punchable = se->seqPunchable();
        t.bars = std::max(0.0, se->positionBars());
        ISongEngine::SeqState st;
        if (se->seqState(st)) {
            t.seqsMode = std::min<uint8_t>(st.mode, 2);
            t.slot = st.slot; t.queued = st.queued; t.entry = st.entry; t.pass = st.pass;
            t.frac = std::clamp(st.frac, 0.0f, 1.0f);
            t.seqBars = (float)std::max(0.0, st.seqBars);
            t.songBars = (float)std::max(0.0, st.songBars);
        }
        /* Not waited for: the worker holds it over a rebuild, and the next
         * reading is 30 ms away. */
        static float bpm = 0.0f;
        static uint32_t from = 0, to = 0;
        std::unique_lock<std::recursive_mutex> l(se->songMutex(), std::try_to_lock);
        if (l.owns_lock()) {
            const AudioSong& s = se->song();
            bpm = s.bpm;
            from = to = 0;
            if (s.loop && s.hasRegion()) { from = s.loopStart; to = s.loopEnd; }
            else if (s.loop) to = se->playEndBars();
        }
        t.songBpm = bpm; t.loopFrom = from; t.loopTo = to;
    }
    return t;
}

Song readSong()
{
    static Song s;
    ISongEngine* se = getPlatformServices().songEngine;
    if (!se) return {};
    s.openState = (uint8_t)se->openState();
    std::unique_lock<std::recursive_mutex> l(se->songMutex(), std::try_to_lock);
    if (l.owns_lock()) {
        s.name = se->song().name;
        s.revision = se->openGeneration();
    }
    return s;
}

bool kitEdited(const KitInfo& kit)
{
    return std::any_of(std::begin(kit.pads), std::end(kit.pads), [](const auto& p) { return p.dirtyModified; });
}

bool writeDraft()
{
    IKitManager* mgr = getKitManager();
    const KitInfo* kit = mgr ? mgr->getCurrentKit() : nullptr;
    return kit && kitEdited(*kit) && mgr->writeKitCopy(*kit, kDraft);
}

Kit readKit(bool loading, int progress)
{
    Kit k;
    k.loading = loading;
    k.progress = (uint8_t)std::clamp(progress, 0, 100);
    if (IKitManager* mgr = getKitManager()) {
        if (const KitInfo* kit = mgr->getCurrentKit()) {
            k.path = kit->path;
            k.name = kit->name;
            k.edited = kitEdited(*kit);
        }
    }
    return k;
}

/// @p db in steps, as the wire has it.
static int8_t steps(float db, float step) { return (int8_t)std::clamp((int)std::lround(db / step), -127, 127); }

Sockets readSockets()
{
    Sockets s;
    const auto& ps = getPlatformServices();
    if (const IOutputLevels* ol = ps.outputLevels) {
        s.outputs = (uint8_t)std::clamp(ol->outputs(), 0, (int)Sockets::kOutputs);
        for (int i = 0; i < s.outputs; ++i)
            s.out[i] = {ol->name(i), ol->mixerOutput(i), (uint8_t)std::clamp(ol->level(i), 0, 100), ol->muted(i)};
    }
    const IInputPairs* pairs = ps.inputPairs;
    if (const IInputGain* g = ps.inputGain) {
        s.stepDb = g->stepDb() >= 0.01f ? g->stepDb() : 1.0f;
        s.maxDb = g->maxDb();
        s.inputs = (uint8_t)std::clamp(g->inputs(), 0, (int)Sockets::kInputs);
        for (int i = 0; i < s.inputs; ++i) {
            auto& in = s.in[i];
            in.channel = g->channelName(i);
            in.gain = steps(g->gainDb(i), s.stepDb);
            in.min = steps(g->minDbOf(i), s.stepDb);
            in.max = steps(g->maxDbOf(i), s.stepDb);
            in.connected = !pairs || pairs->isConnected(in.channel.c_str());
            in.sources = (uint8_t)std::clamp(g->sources(i), 0, (int)Sockets::kSources);
            in.source = in.sources ? (uint8_t)std::clamp(g->source(i), 0, in.sources - 1) : 0;
            for (int k = 0; k < in.sources; ++k) in.sourceName[k] = g->sourceName(i, k);
        }
    }
    if (pairs) {
        s.pairs = (uint8_t)std::clamp(pairs->pairs(), 0, (int)Sockets::kPairs);
        s.pair = s.pairs ? (uint8_t)std::clamp(pairs->pair(), 0, s.pairs - 1) : 0;
        for (int i = 0; i < s.pairs; ++i) s.pairName[i] = pairs->pairName(i);
        for (size_t c = 0; c < Sockets::kCodecs; ++c)
            if (const char* n = pairs->inputOn((int)c)) s.onCodec[c] = n;
    }
    return s;
}

Work readWork(const char* cardRoot)
{
    Work w;
    auto& ps = getPlatformServices();
    std::string why;
    if (ISongEngine* se = ps.songEngine) {
        const BounceStatus b = se->bounceStatus();
        w.bounce = (uint8_t)b.state;
        w.bouncePct = percent(b.framesDone, b.framesTotal);
        w.pieces = b.pieces; w.piecesDone = b.piecesDone;
        w.edit = (uint8_t)se->editState();
        w.editPct = std::min<uint8_t>(100, se->editProgress());
        if (b.state == BounceState::Running) w.subject = b.file;
        why = b.error;
        /* What decides it is the track's notes and sound: not asked 10 times a
         * second for all eight. */
        static uint8_t freeze[8] = {};
        static uint8_t next = 0;
        freeze[next] = (uint8_t)se->freezeState(next);
        next = (uint8_t)((next + 1) % 8);
        std::memcpy(w.freeze, freeze, sizeof freeze);
    }
    if (ISampleTools* st = ps.sampleTools) {
        w.tool = (uint8_t)st->job();
        w.toolPct = std::min<uint8_t>(100, st->jobProgress());
        const RecStatus r = st->recStatus();
        w.recording = r.recording; w.recWaiting = r.waiting; w.recWithSong = r.withSong;
        w.recFrames = r.frames; w.recRate = r.sampleRate; w.recFromBar = r.fromBar;
        w.previewing = st->previewing();
        w.previewFrame = w.previewing ? st->previewFrame() : 0;
        if (w.subject.empty()) w.subject = underRoot(r.file, cardRoot);
        if (why.empty()) why = r.error;
        if (why.empty() && (st->job() == ToolJob::Ready || st->job() == ToolJob::Failed)) why = underRoot(st->jobResult(), cardRoot);
    }
    for (char& c : why) if ((uint8_t)c < 0x20 || c == 0x7F) c = ' ';
    w.result = why;
    return w;
}

} // namespace crosspad::live
