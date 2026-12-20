// SPDX-License-Identifier: GPL-3.0-or-later
//
// AudioSong's sequences (SongSeq) and the song's order (SongEntry): named
// ranges of the one timeline, on the pads. The serialisation is in
// AudioSong.cpp with the rest of song.json.

#include "crosspad/song/AudioSong.hpp"

#include <algorithm>
#include <cstdio>

namespace crosspad {

namespace {

/// Where the sequence after @p s starts on the timeline: the room it may
/// grow into and where its hidden clips end. UINT32_MAX after the last one.
uint32_t next_start(const AudioSong& song, int s)
{
    uint32_t next = UINT32_MAX;
    for (int i = 0; i < AudioSong::kSeqSlots; ++i) {
        const SongSeq& q = song.seqs[i];
        if (i != s && q.used() && q.start >= song.seqs[s].end() && q.start < next) next = q.start;
    }
    return next;
}

} // namespace

bool AudioSong::hasSeqs() const { return seqCount() > 0; }

int AudioSong::seqCount() const
{
    int n = 0;
    for (const auto& q : seqs) n += q.used() ? 1 : 0;
    return n;
}

int AudioSong::seqAt(uint32_t bar) const
{
    for (int i = 0; i < kSeqSlots; ++i)
        if (seqs[i].used() && bar >= seqs[i].start && bar < seqs[i].end()) return i;
    return -1;
}

uint32_t AudioSong::seqsEnd() const
{
    uint32_t end = songEnd();
    for (const auto& q : seqs) if (q.used()) end = std::max(end, q.end());
    return end;
}

bool AudioSong::seqAdoptWhole(uint32_t bars)
{
    if (hasSeqs() || !bars) return false;
    SongSeq q;
    q.name = "SONG";
    q.start = 0;
    q.bars = (uint16_t)std::min<uint32_t>(bars, UINT16_MAX);
    seqs[0] = q;
    order.assign(1, SongEntry{0, 1});
    return true;
}

bool AudioSong::seqCreate(int slot)
{
    if (slot < 0 || slot >= kSeqSlots || seqs[slot].used()) return false;
    SongSeq q;
    char name[16];
    std::snprintf(name, sizeof name, "SEQ %d", slot + 1);
    q.name = name;
    q.start = seqsEnd();
    q.bars = seqLastBars ? seqLastBars : 8;
    q.colour = (uint8_t)(slot % SongSeq::kColours);
    seqs[slot] = q;
    return true;
}

bool AudioSong::seqSetBars(int slot, uint32_t bars, uint32_t spBar)
{
    if (slot < 0 || slot >= kSeqSlots || !seqs[slot].used() || !bars) return false;
    SongSeq& q = seqs[slot];
    bars = std::min<uint32_t>(bars, UINT16_MAX);
    const uint32_t oldEnd = q.end(), newEnd = q.start + bars;
    /* The loop goes with the sequence: round all of it, it stays round all
     * of it; on a sequence that moves later, it moves too; inside it, it
     * never reaches past the new end. */
    const bool whole = hasRegion() && loopStart == q.start && loopEnd == oldEnd;
    if (bars > q.bars) {
        const uint32_t next = next_start(*this, slot);
        if (next != UINT32_MAX && newEnd > next) {
            shiftFrom(next, newEnd - next, spBar);
            if (hasRegion() && loopStart >= next) {
                loopStart += newEnd - next;
                loopEnd += newEnd - next;
            }
        }
    }
    if (whole) {
        loopEnd = newEnd;
    } else if (hasRegion() && loopStart >= q.start && loopEnd <= oldEnd && loopEnd > newEnd) {
        if (loopStart < newEnd) loopEnd = newEnd;
        else {
            loopStart = q.start;
            loopEnd = newEnd;
        }
    }
    q.bars = (uint16_t)bars;
    seqLastBars = (uint16_t)std::min<uint32_t>(bars, SongSeq::kMaxBars);
    return true;
}

int AudioSong::seqHiddenClips(int slot) const
{
    if (slot < 0 || slot >= kSeqSlots || !seqs[slot].used()) return 0;
    const uint32_t a = seqs[slot].end(), b = next_start(*this, slot);
    int n = 0;
    for (const auto& t : tracks)
        for (const auto& c : t.clips) n += c.bar >= a && c.bar < b ? 1 : 0;
    return n;
}

uint32_t AudioSong::seqTrackMask(int slot) const
{
    if (slot < 0 || slot >= kSeqSlots || !seqs[slot].used()) return 0;
    const SongSeq& q = seqs[slot];
    uint32_t mask = 0;
    for (int t = 0; t < kTracks; ++t) {
        const SongTrack& tr = tracks[t];
        /* A seq track with no blocks plays its scene everywhere. */
        if (tr.kind == TrackKind::Seq && tr.inUse && !tr.seqBlocks) { mask |= 1u << t; continue; }
        for (int i = 0; i < (int)tr.clips.size(); ++i) {
            if (tr.clips[i].bar < q.end() && soundingEnd(t, i) > q.start) { mask |= 1u << t; break; }
        }
    }
    return mask;
}

bool AudioSong::seqCopy(int from, int to, uint32_t spBar)
{
    if (from < 0 || from >= kSeqSlots || to < 0 || to >= kSeqSlots || from == to || !seqs[from].used()) return false;
    if (seqs[to].used()) seqClear(to, spBar);   // may move @p from earlier
    const SongSeq& src = seqs[from];
    const std::vector<RangeClip> clips = copyRange(src.start, src.end(), spBar);
    SongSeq q = src;
    q.start = seqsEnd();
    q.cleared = 0;
    pasteRange(clips, q.start);
    seqs[to] = q;
    return true;
}

bool AudioSong::seqClear(int slot, uint32_t spBar)
{
    if (slot < 0 || slot >= kSeqSlots || !seqs[slot].used()) return false;
    const SongSeq q = seqs[slot];
    const uint32_t next = next_start(*this, slot);
    const uint32_t to = next != UINT32_MAX ? next : std::max(q.end(), songEnd());
    deleteBars(q.start, to, spBar);          // frees the slot (pullSeqs())
    seqs[slot].cleared = q.bars;
    return true;
}

bool AudioSong::seqSwap(int a, int b)
{
    if (a < 0 || a >= kSeqSlots || b < 0 || b >= kSeqSlots || a == b) return false;
    std::swap(seqs[a], seqs[b]);
    for (auto& e : order) {
        if (e.seq == a) e.seq = (uint8_t)b;
        else if (e.seq == b) e.seq = (uint8_t)a;
    }
    return true;
}

int AudioSong::seqFreeSlot(int after) const
{
    for (int k = 1; k <= kSeqSlots; ++k) {
        const int i = ((after < 0 ? -1 : after) + k + kSeqSlots) % kSeqSlots;
        if (!seqs[i].used()) return i;
    }
    return -1;
}

uint32_t AudioSong::entryBars(int i) const
{
    if (i < 0 || i >= (int)order.size() || order[i].seq >= kSeqSlots) return 0;
    const SongSeq& q = seqs[order[i].seq];
    const uint32_t bars = q.used() ? q.bars : q.cleared;
    return bars * std::max<uint32_t>(order[i].repeat, 1);
}

uint32_t AudioSong::orderBars() const
{
    uint32_t n = 0;
    for (int i = 0; i < (int)order.size(); ++i) n += entryBars(i);
    return n;
}

bool AudioSong::orderInsert(int at, uint8_t seq)
{
    if (seq >= kSeqSlots || (int)order.size() >= kMaxEntries) return false;
    at = std::max(0, std::min(at, (int)order.size()));
    order.insert(order.begin() + at, SongEntry{seq, 1});
    return true;
}

bool AudioSong::orderRemove(int i)
{
    if (i < 0 || i >= (int)order.size()) return false;
    order.erase(order.begin() + i);
    return true;
}

bool AudioSong::orderMove(int i, int by)
{
    const int j = i + by;
    if (i < 0 || i >= (int)order.size() || j < 0 || j >= (int)order.size()) return false;
    std::swap(order[i], order[j]);
    return true;
}

void AudioSong::shiftFrom(uint32_t at, uint32_t by, uint32_t spBar)
{
    if (!by) return;
    for (int t = 0; t < kTracks; ++t) {
        cutClip(t, at, spBar);
        for (auto& c : tracks[t].clips) if (c.bar >= at) c.bar += by;
    }
    if (length && length > at) length += by;
    for (auto& q : seqs) if (q.used() && q.start >= at) q.start += by;
}

void AudioSong::pullSeqs(uint32_t from, uint32_t to)
{
    const uint32_t by = to - from;
    auto pull = [&](uint32_t b) { return b >= to ? b - by : (b > from ? from : b); };
    for (auto& q : seqs) {
        if (!q.used()) continue;
        const uint32_t a = pull(q.start), b = pull(q.end());
        if (b > a) {
            q.start = a;
            q.bars = (uint16_t)(b - a);
        } else {
            q.cleared = q.bars;
            q.bars = 0;
            q.start = 0;
        }
    }
}

} // namespace crosspad
