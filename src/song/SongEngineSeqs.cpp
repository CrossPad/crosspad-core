// SPDX-License-Identifier: GPL-3.0-or-later
//
// SongEngine, the sequences (AudioSong::seqs) played live from the pads or
// one after another as the song's order: a plan of steps, each a stretch of
// one sequence, laid over the flattened timeline. The state is
// SongEngine::Impl (SongEngineImpl.hpp).
//
// The plan is linear: play frame 0 is where the mode began and it never
// wraps. Live, the worker keeps it a few seconds ahead of the ring with
// further passes (THEN); a launch cuts it at its line, puts the new sequence
// there and mixes the ring again from that frame, so the change is heard on
// its sample. The sequencer follows the same frames (the seq spans are cut
// and moved with the audio).

#include "SongEngineImpl.hpp"

#include <memory>

namespace crosspad {

namespace {

/// The first used slot after @p slot, wrapping; @p slot itself when it is
/// the only one.
int next_used(const AudioSong& song, int slot)
{
    for (int k = 1; k <= AudioSong::kSeqSlots; ++k) {
        const int i = (slot + k) % AudioSong::kSeqSlots;
        if (song.seqs[i].used()) return i;
    }
    return slot;
}

} // namespace

bool SongEngine::Impl::seqLaunch(uint8_t slot) {
    if (slot >= AudioSong::kSeqSlots || !opened_.load() || !ensureWorker() || !yieldFreeze()) return false;
    seqLaunchReq_.store(slot);
    p.wake();
    return true;
}

void SongEngine::Impl::seqCancel() {
    seqCancelReq_.store(true);
    p.wake();
}

bool SongEngine::Impl::seqPlaySong(int entry, int slotIfEmpty) {
    if (!opened_.load() || !ensureWorker() || !yieldFreeze()) return false;
    seqSongFallback_.store(slotIfEmpty);
    seqSongReq_.store(std::max(0, entry));
    p.wake();
    return true;
}

bool SongEngine::Impl::seqState(ISongEngine::SeqState& out) {
    out = ISongEngine::SeqState{};
    out.mode = seqMode_.load();
    out.playing = playing();
    if (out.mode == kSeqOff) return true;
    const uint32_t pos = pos_.load(std::memory_order_relaxed);
    std::lock_guard<std::mutex> pl(planMutex_);
    const uint32_t spb = planSpb_;
    if (!spb) return true;
    out.songBars = (double)pos / spb;
    if (queued_ >= 0 && pos < queuedAt_) out.queued = queued_;
    if (!out.playing) return true;
    for (const PlanStep& st : plan_) {
        if (pos < st.dst || pos >= st.dst + st.len) continue;
        const uint32_t in = st.phase + (pos - st.dst);
        out.slot = st.slot;
        out.entry = st.entry;
        out.pass = (uint8_t)std::min<uint16_t>(st.pass, 255);
        out.seqBars = (double)in / spb;
        out.frac = st.full ? std::min(1.0f, (float)in / (float)st.full) : 0.0f;
        break;
    }
    return true;
}

void SongEngine::Impl::planExtend(uint32_t until) {
    while (!plan_.empty() && planEnd() < until) {
        const PlanStep last = plan_.back();
        if (last.slot < 0) break;
        const SongSeq& q = song_.seqs[last.slot];
        if (!q.used() || q.then == SeqThen::Stop) break;
        PlanStep st;
        st.dst = planEnd();
        st.slot = last.slot;
        st.pass = (uint16_t)(last.pass + 1);
        if (q.then == SeqThen::Next) {
            st.slot = (int8_t)next_used(song_, last.slot);
            st.pass = 0;
        }
        st.full = st.len = song_.seqs[st.slot].bars * planSpb_;
        if (!st.len) break;
        plan_.push_back(st);
    }
}

uint32_t SongEngine::Impl::planRelength() {
    if (!planSpb_) return UINT32_MAX;
    const uint32_t soonest = pos_.load() + sampleRate_ * kLaunchLeadMs / 1000;
    uint32_t from = UINT32_MAX;
    for (size_t i = 0; i < plan_.size(); ++i) {
        PlanStep& st = plan_[i];
        if (from != UINT32_MAX) {
            const uint32_t dst = plan_[i - 1].dst + plan_[i - 1].len;
            if (queued_ >= 0 && st.dst == queuedAt_) queuedAt_ = dst;
            st.dst = dst;
        }
        if (st.slot < 0 || st.dst + st.len <= soonest) continue;
        const SongSeq& q = song_.seqs[st.slot];
        const uint32_t full = q.bars * planSpb_;
        if (!q.used() || full == st.full) continue;
        /* A pass a launch cut short keeps its line, unless it now ends sooner;
         * one the playhead is already past the new end of ends at once. */
        const bool cut = st.len + st.phase < st.full;
        uint32_t len = full > st.phase ? full - st.phase : 0;
        if (cut) len = std::min(len, st.len);
        if (st.dst + len < soonest) len = soonest - st.dst;
        st.full = full;
        if (len == st.len) continue;
        from = std::min(from, st.dst + std::min(len, st.len));
        st.len = len;
    }
    return from;
}

Arrangement SongEngine::Impl::planArrangement(uint32_t spb) {
    /* A tempo changed under the plan: the same bars, at the new length. */
    if (planSpb_ && spb && planSpb_ != spb) {
        auto scale = [&](uint32_t v) { return (uint32_t)((uint64_t)v * spb / planSpb_); };
        for (auto* pl : {&plan_, &prevPlan_})
            for (PlanStep& st : *pl) {
                st.dst = scale(st.dst);
                st.len = scale(st.len);
                st.phase = scale(st.phase);
                st.full = scale(st.full);
            }
        queuedAt_ = scale(queuedAt_);
    }
    if (spb) planSpb_ = spb;

    /* The whole timeline, every sequence in it and no loop region. */
    /* On the heap: a song is 2 kB, and a CDC verb's commit runs this on the
     * 4 kB main task (a stack overflow there in live mode). */
    const auto whole = std::make_unique<AudioSong>(song_);
    whole->loopStart = whole->loopEnd = 0;
    whole->length = std::max(whole->playEnd(), whole->seqsEnd());
    const Arrangement src = flatten(*whole);

    Arrangement a;
    a.samplesPerBar = src.samplesPerBar;
    a.loop = false;
    a.frozenMask = src.frozenMask;
    a.seqMapped = src.seqMapped;
    a.end = planEnd();
    for (PlanStep& st : plan_) {
        if (st.slot < 0) continue;
        const SongSeq& q = song_.seqs[st.slot];
        if (!q.used()) continue;                  // cleared since: silence
        st.src = q.start * src.samplesPerBar + st.phase;
        const uint32_t from = st.src;
        /* Never past the sequence's own end: what lies after it is hidden. */
        const uint32_t to = std::min(from + st.len, q.end() * src.samplesPerBar);
        if (to <= from) continue;
        const int64_t shift = (int64_t)st.dst - from;
        for (int t = 0; t < kTracks; ++t) {
            for (const Segment& sg : src.tracks[t]) {
                const uint32_t x = std::max(sg.start, from), y = std::min(sg.end, to);
                if (x >= y) continue;
                Segment o = sg;
                o.start = (uint32_t)(x + shift);
                o.end = (uint32_t)(y + shift);
                o.offset = sg.offset + (x - sg.start);
                a.tracks[t].push_back(std::move(o));
            }
        }
        for (const auto& sp : src.seqSpans) {
            const uint32_t x = std::max(sp.a, from), y = std::min(sp.b, to);
            if (x >= y) continue;
            PatternSequencer::SongSpan o = sp;
            o.a = (uint32_t)(x + shift);
            o.b = (uint32_t)(y + shift);
            o.scene = sp.scene + (x - sp.a);      // the phase its notes are at there
            a.seqSpans.push_back(std::move(o));
        }
    }
    return a;
}

void SongEngine::Impl::seqWork() {
    const int songFrom = seqSongReq_.exchange(kNoSongReq);
    const int launch = seqLaunchReq_.exchange(-1);
    const bool cancel = seqCancelReq_.exchange(false);
    const uint32_t lead = sampleRate_ * kLaunchLeadMs / 1000;
    const uint32_t ahead = sampleRate_ * kPlanAheadMs / 1000;

    /* A new plan from frame 0, played from its start. */
    auto start = [&](uint8_t mode, std::vector<PlanStep> steps, uint32_t spb) {
        {
            std::lock_guard<std::recursive_mutex> l(songMutex_);
            {
                std::lock_guard<std::mutex> pl(planMutex_);
                plan_ = std::move(steps);
                prevPlan_.clear();
                planSpb_ = spb;
                queued_ = -1;
                if (mode == kSeqLive) planExtend(ahead);
            }
            seqMode_.store(mode);
            rebuild();
        }
        startPlayback(0);
    };

    if (songFrom != kNoSongReq) {
        std::vector<PlanStep> steps;
        uint32_t spb = 0;
        {
            std::lock_guard<std::recursive_mutex> l(songMutex_);
            spb = song_.samplesPerBar(sampleRate_);
            uint32_t at = 0;
            auto put = [&](int slot, int entry, uint16_t pass, uint32_t bars) {
                PlanStep st;
                st.dst = at;
                st.full = st.len = bars * spb;
                st.slot = (int8_t)slot;
                st.entry = (int16_t)entry;
                st.pass = pass;
                if (st.len) steps.push_back(st);
                at += st.len;
            };
            for (int i = songFrom; i < (int)song_.order.size(); ++i) {
                const SongEntry& e = song_.order[i];
                const SongSeq& q = song_.seqs[e.seq];
                for (uint16_t r = 0; r < std::max<uint8_t>(e.repeat, 1); ++r)
                    put(q.used() ? e.seq : -1, i, r, q.used() ? q.bars : q.cleared);
            }
            const int fb = seqSongFallback_.load();
            if (song_.order.empty() && fb >= 0 && fb < AudioSong::kSeqSlots && song_.seqs[fb].used())
                put(fb, -1, 0, song_.seqs[fb].bars);
        }
        if (!steps.empty() && spb) start(kSeqSong, std::move(steps), spb);
    }

    if (launch >= 0) {
        bool restart = false;
        uint32_t at = 0;
        std::vector<PlanStep> fresh;
        uint32_t freshSpb = 0;
        {
            std::lock_guard<std::recursive_mutex> l(songMutex_);
            const SongSeq& q = song_.seqs[launch];
            const uint32_t spb = song_.samplesPerBar(sampleRate_);
            if (q.used() && spb) {
                PlanStep st;
                st.full = st.len = q.bars * spb;
                st.slot = (int8_t)launch;
                if (!playing() || seqMode_.load() == kSeqOff) {
                    /* Nothing of the sequences plays: this one, from its bar 1. */
                    fresh.push_back(st);
                    freshSpb = spb;
                } else {
                    const uint32_t pos = pos_.load();
                    const uint32_t soonest = pos + lead;
                    {
                        std::lock_guard<std::mutex> pl(planMutex_);
                        /* A launch still waiting is replaced, not stacked. */
                        if (queued_ >= 0 && queuedAt_ > soonest && !prevPlan_.empty()) plan_ = prevPlan_;
                        prevPlan_ = plan_;
                        const PlanStep* cur = nullptr;
                        for (const PlanStep& s : plan_)
                            if (soonest >= s.dst && soonest < s.dst + s.len) cur = &s;
                        at = soonest;
                        if (cur && cur->slot >= 0 && q.launch != SeqLaunch::Now) {
                            if (q.launch == SeqLaunch::End) {
                                at = cur->dst + cur->len;
                            } else {
                                const uint8_t bpb = song_.beatsPerBar ? song_.beatsPerBar : AudioSong::kDefaultBeatsPerBar;
                                const uint32_t unit = q.launch == SeqLaunch::Beat ? spb / bpb : spb;
                                /* The playing sequence's own grid: its bar 1 is at dst - phase. */
                                const int64_t origin = (int64_t)cur->dst - cur->phase;
                                const int64_t n = (soonest - origin + unit - 1) / unit;
                                at = (uint32_t)(origin + n * unit);
                            }
                        }
                        while (!plan_.empty() && plan_.back().dst >= at) plan_.pop_back();
                        if (!plan_.empty() && planEnd() > at) plan_.back().len = at - plan_.back().dst;
                        st.dst = at;
                        plan_.push_back(st);
                        queued_ = (int8_t)launch;
                        queuedAt_ = at;
                        planExtend(pos + ahead);
                    }
                    seqMode_.store(kSeqLive);
                    rebuild();
                    restart = true;
                }
            }
        }
        if (!fresh.empty()) start(kSeqLive, std::move(fresh), freshSpb);
        else if (restart) {
            remixAt_.store(at);
            remixReq_.store(true, std::memory_order_release);
        }
    }

    if (cancel && seqMode_.load() == kSeqLive) {
        uint32_t at = UINT32_MAX;
        {
            std::lock_guard<std::recursive_mutex> l(songMutex_);
            {
                std::lock_guard<std::mutex> pl(planMutex_);
                if (queued_ >= 0 && queuedAt_ > pos_.load() + lead && !prevPlan_.empty()) {
                    at = queuedAt_;
                    plan_ = prevPlan_;
                    prevPlan_.clear();
                    queued_ = -1;
                    planExtend(pos_.load() + ahead);
                }
            }
            if (at != UINT32_MAX) rebuild();
        }
        if (at != UINT32_MAX) {
            remixAt_.store(at);
            remixReq_.store(true, std::memory_order_release);
        }
    }
}

void SongEngine::Impl::seqKeepAhead() {
    if (seqMode_.load() != kSeqLive) return;
    const uint32_t pos = pos_.load();
    const uint32_t ahead = sampleRate_ * kPlanAheadMs / 1000;
    std::lock_guard<std::recursive_mutex> l(songMutex_);
    bool grew = false;
    {
        std::lock_guard<std::mutex> pl(planMutex_);
        if (queued_ >= 0 && pos >= queuedAt_) {
            queued_ = -1;
            prevPlan_.clear();
        }
        if (planEnd() >= pos + ahead / 2) return;
        const size_t was = plan_.size();
        planExtend(pos + ahead);
        grew = plan_.size() != was;
        /* What has played long ago is no use to anyone. */
        const uint32_t keep = sz.songRingFrames;
        while (plan_.size() > 2 && plan_.front().dst + plan_.front().len + keep < pos) plan_.erase(plan_.begin());
    }
    if (grew) rebuild();
}

} // namespace crosspad
