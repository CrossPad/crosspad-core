// SPDX-License-Identifier: GPL-3.0-or-later
#include "crosspad/live/LiveSongEngine.hpp"

#include "crosspad/platform/IFileSystem.hpp"

namespace crosspad::live {

bool LiveSongEngine::follow()
{
    if (!on()) return false;
    const Song s = b_.song();
    if (s.name.empty() || (SongOpState)s.openState != SongOpState::Ready) return false;
    if (in_.openState() == SongOpState::Busy) return false;
    std::string here, dir;
    {
        std::lock_guard<std::recursive_mutex> l(in_.songMutex());
        here = in_.song().name;
        dir = in_.song().dir;
    }
    const bool same = here == s.name;
    /* A song that is not on this card is open too, empty. */
    if (const uint32_t opened = in_.openGeneration(); same && opened != looked_) {
        looked_ = opened;
        missing_.store(getFileSystem().stat(dir.c_str(), nullptr) == FsStat::Missing);
    }
    if (same || (asking_ == s.name && askedRevision_ == s.revision)) return false;
    asking_ = s.name;
    askedRevision_ = s.revision;
    /* requestOpen() takes an element's ref too: it is the folder's name. */
    return in_.requestOpen(s.name);
}

void LiveSongEngine::reopen()
{
    std::string name;
    {
        std::lock_guard<std::recursive_mutex> l(in_.songMutex());
        name = in_.song().name;
    }
    if (!name.empty() && in_.openState() != SongOpState::Busy) in_.requestOpen(name);
}

SongOpState LiveSongEngine::openState() const
{
    if (!on()) return in_.openState();
    const auto there = (SongOpState)b_.song().openState;
    if (there != SongOpState::Ready || missing_.load()) return there;
    if (in_.openError() != SongOpenError::None) return SongOpState::Failed;   // still on the song before
    return in_.openState();
}

SongOpenError LiveSongEngine::openError() const
{
    return on() ? SongOpenError::None : in_.openError();
}

SongOpState LiveSongEngine::editState() const
{
    const SongOpState here = in_.editState();
    if (!on() || here == SongOpState::Busy) return here;
    if (waiting_.pending()) return SongOpState::Busy;
    const auto there = (SongOpState)b_.work().edit;
    return there == SongOpState::Idle ? here : there;
}

std::vector<std::string> LiveSongEngine::editReport()
{
    if (!on()) return in_.editReport();
    const std::string r = b_.work().result;
    return r.empty() ? std::vector<std::string>() : std::vector<std::string>{r};
}

FreezeState LiveSongEngine::freezeState(uint8_t t)
{
    if (!on()) return in_.freezeState(t);
    return t < 8 ? (FreezeState)b_.work().freeze[t] : FreezeState::None;
}

BounceStatus LiveSongEngine::bounceStatus()
{
    if (!on()) return in_.bounceStatus();
    const Work w = b_.work();
    BounceStatus s;
    s.state = (BounceState)w.bounce;
    s.framesDone = w.bouncePct;
    s.framesTotal = 100;
    s.pieces = w.pieces;
    s.piecesDone = w.piecesDone;
    if (s.state == BounceState::Running) s.file = w.subject;
    else s.error = s.state == BounceState::Failed ? w.result : std::string();
    return s;
}

bool LiveSongEngine::seqState(SeqState& out)
{
    if (!on()) return in_.seqState(out);
    const Transport t = b_.transport();
    out = {};
    out.playing = t.playing;
    out.mode = t.seqsMode;
    out.slot = t.slot; out.queued = t.queued; out.entry = t.entry; out.pass = t.pass;
    out.frac = t.frac;
    out.seqBars = t.seqBars; out.songBars = t.songBars;
    return true;
}

uint32_t LiveSongEngine::positionFrames() const
{
    if (!on()) return in_.positionFrames();
    const Transport t = b_.transport();
    return t.playing ? (uint32_t)(t.bars * in_.framesPerBar()) : 0;
}

} // namespace crosspad::live
