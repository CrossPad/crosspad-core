// SPDX-License-Identifier: GPL-3.0-or-later
#include "crosspad/song/ElementNav.hpp"

#include "crosspad/platform/PlatformServices.hpp"
#include "crosspad/song/AudioSong.hpp"
#include "crosspad/song/BakedView.hpp"
#include "crosspad/song/ISongEngine.hpp"
#include "crosspad/song/SongSounds.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <mutex>

namespace crosspad {

namespace {

/// Polls a request the engine refused is offered again before the job is
/// given up: it refuses while an edit or a bounce runs. Arrange polls every ~50 ms.
constexpr uint32_t kRefusalPolls = 200;
/// Tempos closer than this are the same one.
constexpr float kTempoEpsilon = 0.01f;

/// The tempo a song plays at: a song never given one stores 0 and plays at the
/// grid's default, which is what an element is fitted to and requestTempo can set.
float effectiveBpm(const AudioSong& s) { return s.bpm > 0.0f ? s.bpm : AudioSong::kDefaultBpm; }
/// Polls a job on the card (a snapshot, an edit hash, a drop) may take.
constexpr uint32_t kCardPolls = 1200;
/// Polls the fitting of stretched blocks may go without one more done before
/// the leave is given up: the card is gone, or the worker is.
constexpr uint32_t kStretchStallPolls = 2400;
/// Polls a level's kit and instrument may take to load before the leave is
/// given up: a kit read from the card, an instrument built from its samples.
constexpr uint32_t kSoundsPolls = 1200;
/// Polls the scenes edited inside an element may take to reach the card: the
/// platform's store writes them every half second or so (SongScenes::sweep()).
constexpr uint32_t kScenesPolls = 60;
constexpr char kOtherSong[] = "another song was opened meanwhile";
constexpr char kNotSaved[] = "the last edits are not on the card; once more goes on without them";

/// How the open asked for ended: Failed also when the engine stayed on the song it had.
SongOpState openEnded(const ISongEngine& se)
{
    const SongOpState st = se.openState();
    return st == SongOpState::Ready && se.openError() != SongOpenError::None ? SongOpState::Failed : st;
}
constexpr char kCalledOff[] = "the leave was called off: nothing changed";

ISongEngine* songEngine() { return getPlatformServices().songEngine; }

/// A recording keeps to the song's tempo, not the one it was made at: the
/// audio tracks that keep their speed become time-stretched. True when one did.
bool keepRecordingsToTempo(AudioSong& song)
{
    bool changed = false;
    for (SongTrack& t : song.tracks) {
        if ((t.inUse || !t.clips.empty()) && t.kind == TrackKind::Audio && t.stretch == StretchMode::Off) {
            t.stretch = StretchMode::KeepPitch;
            changed = true;
        }
    }
    return changed;
}

/// An id for a new element that no element in the library has.
std::string freshElementRef(ISongEngine& se)
{
    const auto taken = se.elements();
    uint32_t seed = (uint32_t)std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    for (;;) {
        const std::string ref = std::string(AudioSong::elementsDir()) + "/" + make_element_id(seed++);
        const bool used = std::any_of(taken.begin(), taken.end(),
                                      [&](const ElementInfo& e) { return e.ref == ref; });
        if (!used) return ref;
    }
}

/// Where an element made of [@p from, @p to) goes: the lowest audio track the
/// region touches that holds nothing outside it (its settings are then the
/// region's own, and its volume, pan and mute are set neutral: the element's
/// bake carries every source track's; its solo stays, or the tracks it silenced
/// would sound), else the lowest track nobody has made. -1 when there is neither.
int regionHost(const AudioSong& song, uint32_t from, uint32_t to, uint32_t spBar)
{
    AudioSong cleared = song;
    cleared.clearRange(from, to, spBar);
    int host = -1;
    for (const RangeClip& k : song.copyRange(from, to, spBar)) {
        if (song.tracks[k.track].kind == TrackKind::Audio && cleared.tracks[k.track].clips.empty() &&
            (host < 0 || k.track < host))
            host = k.track;
    }
    for (int t = 0; host < 0 && t < AudioSong::kTracks; ++t) {
        if (!song.tracks[t].inUse && song.tracks[t].clips.empty()) host = t;
    }
    return host;
}

constexpr char kNoHost[] = "needs a free track, or an audio track with nothing outside the region";

} // namespace

ISongEngine* ElementNav::engine()
{
    ISongEngine* se = songEngine();
    if (!se) error_ = "no song engine in this firmware";
    return se;
}

void ElementNav::syncRoot() const
{
    ISongEngine* se = songEngine();
    if (path_.empty()) path_.emplace_back();
    if (!se || job_ != Job::None) return;
    std::lock_guard<std::recursive_mutex> l(se->songMutex());
    const std::string& open = se->song().name;
    if (path_.back().open == open) return;
    /* Another song opened behind the breadcrumb -- the kit browser's SONGS,
     * ASONG OPEN, another app while Arrange was closed: a leave from the
     * element it last knew would bake that song into the element's blocks. */
    path_.assign(1, Level{open, {}, -1, 0});
    copies_.clear();
}

bool ElementNav::onLevel(const std::string& open)
{
    ISongEngine* se = songEngine();
    std::lock_guard<std::recursive_mutex> l(se->songMutex());
    return se->song().name == open;
}

const std::vector<ElementNav::Level>& ElementNav::path() const
{
    syncRoot();
    return path_;
}

int ElementNav::depth() const { return (int)path().size() - 1; }

uint8_t ElementNav::progress() const
{
    ISongEngine* se = songEngine();
    if (!se || job_ == Job::None) return 0;
    switch (phase_) {
        case Phase::Freezing: {
            const BounceStatus b = se->bounceStatus();
            return b.framesTotal ? (uint8_t)((uint64_t)b.framesDone * 100 / b.framesTotal) : 0;
        }
        case Phase::Stretching: return se->stretchProgress();
        case Phase::Baking:
        case Phase::Making:
        case Phase::Copying:
        case Phase::Rewriting:  return se->editProgress();
        default:                return 0;
    }
}

const char* ElementNav::stage() const
{
    switch (phase_) {
        case Phase::Making:
        case Phase::Listing:    return "copying";
        case Phase::Stopping:   return "stopping";
        case Phase::Snapshotting:
        case Phase::Keying:
        case Phase::LeaveScenes:
        case Phase::LeaveKeying:
        case Phase::Using:      return "keeping";
        case Phase::Asking:     return "asking";
        case Phase::Dropping:   return "linking";
        case Phase::Copying:
        case Phase::RewriteUses:
        case Phase::Rewriting:  return "copying";
        case Phase::DraftUp:    return "opening";
        case Phase::DraftRestore: return "restoring";
        case Phase::Opening:
        case Phase::Retempo:    return "opening";
        case Phase::Refit:      return "fitting";
        case Phase::Sounds:     return "loading";
        case Phase::Freezing:   return "freezing";
        case Phase::Stretching:
        case Phase::Baking:     return "baking";
        case Phase::Reopening:  return "linking";
        default:                return "";
    }
}

bool ElementNav::refuse(const std::string& why)
{
    error_ = why;
    return false;
}

bool ElementNav::addBlock(int track, uint32_t bar, uint16_t bars, const std::string& ref)
{
    ISongEngine* se = engine();
    if (!se) return false;
    std::lock_guard<std::recursive_mutex> l(se->songMutex());
    AudioSong& song = se->song();
    if (track < 0 || track >= AudioSong::kTracks) return refuse("no such track");
    SongTrack& t = song.tracks[track];
    if (t.inUse || !t.clips.empty()) {
        if (t.kind != TrackKind::Audio) return refuse("a seq track cannot hold an element: use an audio track");
    } else if (!song.addAudioTrack(track)) {
        return refuse("no such track");
    }
    SongClip c;
    c.element = ref;
    c.bar = bar;
    c.bars = bars;
    song.addClip(track, c);
    return true;
}

bool ElementNav::startEnter(const std::string& ref, int track, uint32_t bar, Job job)
{
    ISongEngine* se = engine();
    if (!se) return false;
    if (depth() == 0) {
        std::lock_guard<std::recursive_mutex> l(se->songMutex());
        songBpm_ = effectiveBpm(se->song());
    }
    ref_ = ref;
    level_ = Level{ref, {}, track, bar};
    job_ = job;
    phase_ = Phase::Stopping;
    asked_ = false;
    refusals_ = 0;
    error_.clear();
    se->stop();
    return true;
}

void ElementNav::startLeave(Job job)
{
    job_ = job;
    ref_ = path_.back().open;
    phase_ = Phase::Stopping;
    asked_ = false;
    refusals_ = 0;
    error_.clear();
    if (ISongEngine* se = songEngine()) se->stop();
}

bool ElementNav::chooseOccurrence(size_t index)
{
    if (busy()) return refuse("busy");
    syncRoot();
    if (depth() == 0) return refuse("there is no element to choose a pass of");
    if (index >= path_.back().occurrences.size()) return refuse("no such pass");
    path_.back().chosen = index;
    askContext();
    return true;
}

void ElementNav::askContext()
{
    ISongEngine* se = songEngine();
    if (!se) return;
    ContextRequest r;
    if (path_.size() > 1) {
        for (const Level& lv : path_) r.chain.push_back(lv.open);
        contextBars_ = se->playEndBars();
        const Level& focus = path_.back();
        if (!focus.occurrences.empty()) {
            /* One pass of the focus, from its frame 0 -- or from the song's
             * first frame, when the pass begins before the song does. */
            const Occurrence& o = focus.occurrences[focus.chosen];
            const int64_t length = bars_to_frames(contextBars_, se->framesPerBar());
            const int64_t lead = o.songFrame < 0 ? -o.songFrame : 0;
            const int64_t at = o.songFrame + lead;
            if (lead < length && at < (int64_t)UINT32_MAX) {
                r.songFrame = (uint32_t)at;
                r.frames = (uint32_t)std::min<int64_t>(length - lead, UINT32_MAX - at);
                r.focusFrame = (uint32_t)lead;
            }
        }
    }
    se->requestContext(r);
}

void ElementNav::followFocusLength()
{
    ISongEngine* se = songEngine();
    if (!se) return;
    syncRoot();
    if (path_.size() < 2 || !onLevel(path_.back().open)) return;
    if (se->playEndBars() != contextBars_) askContext();
}

bool ElementNav::enter(int track, uint32_t bar)
{
    if (busy()) return refuse("busy");
    ISongEngine* se = engine();
    if (!se) return false;
    std::string ref;
    {
        std::lock_guard<std::recursive_mutex> l(se->songMutex());
        const AudioSong& song = se->song();
        if (track < 0 || track >= AudioSong::kTracks) return refuse("no such track");
        for (const SongClip& c : song.tracks[track].clips) {
            if (c.isElement() && c.bar <= bar && bar < c.bar + c.bars) { ref = c.element; break; }
        }
    }
    if (ref.empty()) return refuse("no element there");
    leaveAfterEnter_ = false;
    newTitle_.clear();
    targetDepth_ = 0;
    return startEnter(ref, track, bar, Job::Enter);
}

bool ElementNav::leave()
{
    return leaveTo(depth() - 1);
}

bool ElementNav::leaveTo(int level)
{
    if (busy()) return refuse("busy");
    if (!engine()) return false;
    if (level < 0 || level >= depth()) return refuse("there is no level above");
    for (size_t i = (size_t)level + 1; i < path_.size(); ++i)
        if (path_[i].draft) return refuse("keep or undo the unfinished edit of this element first");
    targetDepth_ = level;
    startLeave(Job::Leave);
    return true;
}

bool ElementNav::insertNew(int track, uint32_t bar, const std::string& title)
{
    if (busy()) return refuse("busy");
    ISongEngine* se = engine();
    if (!se) return false;
    const std::string ref = freshElementRef(*se);
    if (!addBlock(track, bar, kNewElementBars, ref)) return false;
    se->commit();
    leaveAfterEnter_ = false;
    newTitle_ = title;
    targetDepth_ = 0;
    return startEnter(ref, track, bar, Job::Insert);
}

bool ElementNav::insertExisting(int track, uint32_t bar, const std::string& ref)
{
    if (busy()) return refuse("busy");
    if (!engine()) return false;
    return placeExisting(track, bar, ref);
}

bool ElementNav::placeExisting(int track, uint32_t bar, const std::string& ref)
{
    ISongEngine* se = engine();
    if (!se) return false;
    if (!is_element_ref(ref)) return refuse("not an element");
    syncRoot();
    const auto library = se->elements();
    auto find = [&](const std::string& r) {
        return std::find_if(library.begin(), library.end(), [&](const ElementInfo& e) { return e.ref == r; });
    };
    const auto self = find(ref);
    if (self == library.end()) return refuse("that element is not in the library");
    /* The elements the new block would play, itself included: one of them on
     * the way down would make the element play itself. */
    std::vector<std::string> reached{ref};
    for (size_t i = 0; i < reached.size(); ++i) {
        const bool onPath = std::any_of(path_.begin() + 1, path_.end(),
                                        [&](const Level& lv) { return lv.open == reached[i]; });
        if (onPath) return refuse("an element cannot hold itself");
        const auto info = find(reached[i]);
        if (info == library.end()) continue;
        for (const std::string& use : info->uses)
            if (std::find(reached.begin(), reached.end(), use) == reached.end()) reached.push_back(use);
    }
    if (!addBlock(track, bar, std::max<uint16_t>(1, self->bars), ref)) return false;
    se->commit();
    leaveAfterEnter_ = true;
    newTitle_.clear();
    targetDepth_ = depth();
    return startEnter(ref, track, bar, Job::Insert);
}

bool ElementNav::makeFromRegion(uint32_t fromBar, uint32_t toBar, const std::string& title)
{
    if (busy()) return refuse("busy");
    ISongEngine* se = engine();
    if (!se) return false;
    if (toBar <= fromBar) return refuse("the region is empty");
    syncRoot();
    {
        std::lock_guard<std::recursive_mutex> l(se->songMutex());
        track_ = regionHost(se->song(), fromBar, toBar, se->framesPerBar());
        if (track_ < 0) return refuse(kNoHost);
    }
    if (!se->requestElementFromRegion(fromBar, toBar)) return refuse("the element cannot be made now");
    bar_ = fromBar;
    regionBars_ = toBar - fromBar;
    newTitle_ = title;
    startMaking(Job::Make);
    return true;
}

bool ElementNav::insertSong(int track, uint32_t bar, const std::string& songName)
{
    if (busy()) return refuse("busy");
    ISongEngine* se = engine();
    if (!se) return false;
    syncRoot();
    {
        /* Refused before the copy, which would be left in the library. */
        std::lock_guard<std::recursive_mutex> l(se->songMutex());
        if (track < 0 || track >= AudioSong::kTracks) return refuse("no such track");
        const SongTrack& t = se->song().tracks[track];
        if ((t.inUse || !t.clips.empty()) && t.kind != TrackKind::Audio)
            return refuse("a seq track cannot hold an element: use an audio track");
    }
    std::vector<std::string> open;
    for (size_t i = 1; i < path_.size(); ++i) open.push_back(path_[i].open);
    if (!se->requestElementFromSong(songName, open)) return refuse("that song cannot be copied now");
    track_ = track;
    bar_ = bar;
    startMaking(Job::Insert);
    return true;
}

void ElementNav::startMaking(Job job)
{
    job_ = job;
    phase_ = Phase::Making;
    asked_ = true;
    refusals_ = 0;
    error_.clear();
}

/// The engine's copy of what the element is made of: when it is on the card
/// the element is laid in the song, as insertNew() and insertExisting() do.
ElementNav::Result ElementNav::making()
{
    ISongEngine* se = songEngine();
    switch (se->editState()) {
        case SongOpState::Busy: return {};
        case SongOpState::Ready: break;
        default: {
            const auto report = se->editReport();
            return fail(report.empty() ? "the element could not be made" : report.front());
        }
    }
    ref_ = se->elementMade();
    if (ref_.empty()) return fail("the element could not be made");
    /* A song opened meanwhile is not what the element was made of. */
    if (!onLevel(path_.back().open)) return failMade(kOtherSong);
    if (job_ == Job::Make) return laidFromRegion();
    /* A copied song is not in the library list yet. */
    if (!se->requestElements()) return failMade("the library cannot be read now");
    phase_ = Phase::Listing;
    refusals_ = 0;
    return {};
}

ElementNav::Result ElementNav::listing()
{
    ISongEngine* se = songEngine();
    if (!onLevel(path_.back().open)) return failMade(kOtherSong);
    /* The copy is the one element no earlier list can hold. */
    const auto library = se->elements();
    const bool listed = std::any_of(library.begin(), library.end(), [&](const ElementInfo& e) { return e.ref == ref_; });
    if (!listed) {
        if (++refusals_ < kRefusalPolls) return {};
        return failMade("the library does not list the copy");
    }
    if (!placeExisting(track_, bar_, ref_)) return failMade(error_);
    return {};
}

/// The region's blocks give way to one block of the new element, in one edit:
/// the host is checked again first, so a refusal leaves the song as it was.
ElementNav::Result ElementNav::laidFromRegion()
{
    ISongEngine* se = songEngine();
    {
        std::lock_guard<std::recursive_mutex> l(se->songMutex());
        AudioSong& song = se->song();
        const uint32_t to = bar_ + regionBars_;
        const uint32_t spBar = se->framesPerBar();
        /* A seq track that plays its scene over the whole song has no blocks
         * to give way: it gets them, empty of notes, as the scene plays. */
        AudioSong edited = song;
        edited.seqBlocksExplicit(std::max(song.playEnd(), to));
        if (regionHost(edited, bar_, to, spBar) != track_) return failMade(kNoHost);
        edited.clearRange(bar_, to, spBar);
        SongTrack& host = edited.tracks[track_];
        if (host.inUse) {
            host.volume = 1.0f;
            host.pan = 0.0f;
            host.muted = false;
        } else {
            edited.addAudioTrack(track_);
        }
        SongClip c;
        c.element = ref_;
        c.bar = bar_;
        c.bars = (uint16_t)std::min<uint32_t>(regionBars_, UINT16_MAX);
        edited.addClip(track_, c);
        song = std::move(edited);
    }
    se->commit();
    leaveAfterEnter_ = true;
    targetDepth_ = depth();
    return startEnter(ref_, track_, bar_, Job::Make) ? Result{} : failMade(error_);
}

/// A job that made an element and could not go on: the element is taken off the
/// card again, so no copy is left in the library.
ElementNav::Result ElementNav::failMade(const std::string& why)
{
    if (ISongEngine* se = songEngine()) se->requestElementDiscard(ref_);
    return fail(why);
}

ElementNav::Result ElementNav::fail(const std::string& why)
{
    Result r;
    r.done = true;
    r.job = job_;
    r.error = why;
    error_ = why;
    parentFreeze_ = false;
    job_ = Job::None;
    phase_ = Phase::Idle;
    return r;
}

ElementNav::Result ElementNav::finish()
{
    Result r;
    r.done = true;
    r.ok = true;
    r.job = job_;
    job_ = Job::None;
    phase_ = Phase::Idle;
    return r;
}

ElementNav::Result ElementNav::refused(const std::string& why)
{
    if (++refusals_ < kRefusalPolls) return {};
    return fail(why);
}

ElementNav::Result ElementNav::poll()
{
    ISongEngine* se = songEngine();
    if (job_ == Job::None) {
        /* The first tick: what the library says of itself, for the uses and the
         * snapshots left by an edit a power cut ended. */
        if (se && !usesAsked_) {
            usesAsked_ = true;
            se->requestElements();
            se->requestUses();
        }
        followFocusLength();
        return {};
    }
    if (!se) return fail("no song engine in this firmware");
    switch (phase_) {
        case Phase::Making:     return making();
        case Phase::Listing:    return listing();
        case Phase::Stopping:   return stopped();
        case Phase::Snapshotting: return snapshotting();
        case Phase::Keying:     return keying();
        case Phase::LeaveScenes: return leaveScenes();
        case Phase::LeaveKeying: return leaveKeying();
        case Phase::Using:      return usesRead();
        case Phase::Asking:     return answered();
        case Phase::Dropping:   return dropping();
        case Phase::Opening:    return opened();
        case Phase::Retempo:    return retempo();
        case Phase::Refit:      return refit();
        case Phase::Sounds:     return sounds();
        case Phase::Freezing:   return freezing();
        case Phase::Stretching: {
            /* Counted afresh, so a copy still to make is never read as none. */
            const uint32_t waiting = se->stretchWaiting();
            if (waiting) {
                if (waiting != lastWaiting_) { lastWaiting_ = waiting; refusals_ = 0; }
                if (++refusals_ < kStretchStallPolls) return {};
                return fail("the audio is not fitted to the song's tempo and the card is not making progress");
            }
            phase_ = Phase::Baking;
            asked_ = false;
            refusals_ = 0;
            return {};
        }
        case Phase::Baking:     return baking();
        case Phase::Reopening:  return reopening();
        case Phase::Copying:    return copying();
        case Phase::RewriteUses: return rewriteUses();
        case Phase::Rewriting:  return rewriting();
        case Phase::DraftUp:    return draftUp();
        case Phase::DraftRestore: return draftRestore();
        default:                return {};
    }
}

/// Entering opens the element once the song is quiet; leaving goes on up.
ElementNav::Result ElementNav::stopped()
{
    ISongEngine* se = songEngine();
    if (se->playing()) return {};
    if (job_ == Job::Leave) return toLeaving();
    /* One stays to be heard around: the song's seq tracks are frozen first, so
     * the context baked from the card finds their freezes valid. */
    if (!leaveAfterEnter_) {
        phase_ = Phase::Freezing;
        parentFreeze_ = true;
        freezeTrack_ = 0;
        asked_ = false;
        refusals_ = 0;
        return {};
    }
    return openChild();
}

/// The element is kept as it is on the card before it opens, the first time
/// only (the request keeps one already there), so that Copy has the original
/// to go back to.
ElementNav::Result ElementNav::toSnapshot()
{
    phase_ = Phase::Snapshotting;
    asked_ = false;
    refusals_ = 0;
    return {};
}

ElementNav::Result ElementNav::snapshotting()
{
    ISongEngine* se = songEngine();
    if (!asked_) {
        if (!onLevel(path_.back().open)) return fail(kOtherSong);
        wasPending_ = se->snapshotPending(ref_);
        if (!se->requestSnapshot(ref_)) return refused("the element cannot be kept as it is now");
        asked_ = true;
        refusals_ = 0;
        return {};
    }
    switch (se->editState()) {
        case SongOpState::Busy:
            if (++refusals_ < kCardPolls) return {};
            return fail("the card is not keeping the element as it is");
        case SongOpState::Ready: break;
        default:                 return fail("the element could not be kept as it is before its edit");
    }
    level_.snapshotTaken = !wasPending_ && se->snapshotPending(ref_);
    level_.draft = wasPending_ && se->snapshotPending(ref_);
    return openChild();
}

/// Every block of the song above, and every pass the focus plays in it.
void ElementNav::snapshotParent(ISongEngine& se)
{
    level_.parentBlocks.clear();
    level_.occurrences.clear();
    level_.chosen = 0;
    std::lock_guard<std::recursive_mutex> l(se.songMutex());
    const AudioSong& song = se.song();
    const uint32_t spb = se.framesPerBar();
    const uint32_t cut = bars_to_frames(song.playEnd(), spb);
    /* What the level above plays of itself: a chosen pass of it, in its own
     * time -- the song above that is all of it. An element above that is
     * heard nowhere has no pass, and nothing of it sounds. */
    const Level& above = path_.back();
    const bool bounded = path_.size() > 1;
    const bool unheard = bounded && above.occurrences.empty();
    const Occurrence heard = bounded && !unheard ? above.occurrences[above.chosen] : Occurrence{};
    const int64_t base = bounded ? heard.songFrame : 0;
    const int64_t heardFrom = heard.offset, heardTo = (int64_t)heard.offset + heard.frames;
    /* A pass with the frames it sounds on in this level's time. */
    struct Pass { Occurrence at; uint32_t from, to; };
    std::vector<Pass> entered, others;
    for (int t = 0; t < AudioSong::kTracks; ++t) {
        const SongTrack& tr = song.tracks[t];
        for (size_t i = 0; i < tr.clips.size(); ++i) {
            const SongClip& c = tr.clips[i];
            const bool focus = c.element == ref_;
            const bool seq = tr.kind == TrackKind::Seq;
            const bool ready = seq ? se.freezeState((uint8_t)t) == FreezeState::Frozen
                                   : !c.isElement() || !c.file.empty();
            level_.parentBlocks.push_back({(uint8_t)t, c.bar, c.bars, c.isElement(), seq, focus, ready});
            if (!focus || !spb || unheard) continue;
            const uint32_t start = bars_to_frames(c.bar, spb);
            const uint32_t end = clip_block_end(tr.clips, i, spb, cut);
            /* A block never baked plays once, over its own length; one baked at
             * another tempo goes round as flatten() lays it, varispeed. */
            const uint32_t beat = song.beatsPerBar ? spb / song.beatsPerBar : 0;
            const uint32_t frames = c.frames ? varispeed_frames(c.frames, c.bakeBpm, effectiveBpm(song), beat) : end - start;
            std::vector<Pass>& into = (t == level_.track && c.bar <= level_.bar && level_.bar < c.bar + c.bars)
                ? entered : others;
            element_passes(c.from, frames, spb, start, end, [&](uint32_t at, uint32_t to, uint32_t offset) {
                /* Clipped to what the level above sounds in this pass of itself. */
                const int64_t from = bounded ? std::max<int64_t>(at, heardFrom) : at;
                const int64_t until = bounded ? std::min<int64_t>(to, heardTo) : to;
                if (from >= until) return;
                const uint32_t cutIn = (uint32_t)(from - at);
                into.push_back({{(uint32_t)((uint64_t)from / spb), base + (int64_t)at - (int64_t)offset,
                                 offset + cutIn, (uint32_t)(until - from)},
                                (uint32_t)from, (uint32_t)until});
            });
        }
    }
    std::sort(others.begin(), others.end(),
              [](const Pass& a, const Pass& b) { return a.at.songFrame + a.at.offset < b.at.songFrame + b.at.offset; });
    const uint32_t enteredAt = bars_to_frames(level_.bar, spb);
    for (size_t i = 0; i < entered.size(); ++i)
        if (entered[i].from <= enteredAt && enteredAt < entered[i].to) level_.chosen = i;
    for (const Pass& p : entered) level_.occurrences.push_back(p.at);
    for (const Pass& p : others) level_.occurrences.push_back(p.at);
}

ElementNav::Result ElementNav::openChild()
{
    ISongEngine* se = songEngine();
    snapshotParent(*se);
    if (!se->requestOpenElement(ref_)) return refused("the element cannot be opened now");
    parentFreeze_ = false;
    phase_ = Phase::Opening;
    refusals_ = 0;
    return {};
}

ElementNav::Result ElementNav::opened()
{
    ISongEngine* se = songEngine();
    switch (openEnded(*se)) {
        case SongOpState::Busy:  return {};
        case SongOpState::Ready: break;
        default:                 return fail(se->openError() == SongOpenError::OpenNotSaved ? kNotSaved
                                                                                    : "the element could not be opened");
    }
    /* From here the engine is on the element: the breadcrumb says so, whatever
     * becomes of the tempo. */
    bool apart = false, other = false;
    {
        std::lock_guard<std::recursive_mutex> l(se->songMutex());
        AudioSong& song = se->song();
        other = song.name != ref_;
        if (!other) {
            level_.title = song.title;
            apart = std::fabs(effectiveBpm(song) - songBpm_) > kTempoEpsilon;
            if (apart) keepRecordingsToTempo(song);
        }
    }
    if (other) return fail(kOtherSong);
    path_.push_back(level_);
    if (!apart) return entered();
    se->commit();
    phase_ = Phase::Retempo;
    asked_ = false;
    refusals_ = 0;
    return {};
}

ElementNav::Result ElementNav::retempo()
{
    ISongEngine* se = songEngine();
    if (!asked_) {
        if (!onLevel(ref_)) return fail(kOtherSong);
        if (!se->requestTempo(songBpm_)) return refused("the tempo cannot be set now");
        asked_ = true;
        return {};
    }
    switch (se->editState()) {
        case SongOpState::Busy:  return {};
        case SongOpState::Ready: return entered();
        default:                 return fail("the element could not be fitted to the song's tempo");
    }
}

/// The element is open at the song's tempo: a new one is named, an existing
/// one just laid goes straight on to be baked.
ElementNav::Result ElementNav::entered()
{
    ISongEngine* se = songEngine();
    if (!newTitle_.empty()) {
        {
            std::lock_guard<std::recursive_mutex> l(se->songMutex());
            AudioSong& song = se->song();
            song.title = newTitle_;
            /* An element made from a region has its length already. */
            if (job_ != Job::Make) song.length = kNewElementBars;
        }
        se->commit();
        path_.back().title = newTitle_;
    }
    if (!leaveAfterEnter_) {
        phase_ = Phase::Keying;
        asked_ = false;
        refusals_ = 0;
        return {};
    }
    return toLeaving();
}

bool ElementNav::hashed(ISongEngine& se, uint64_t& out, Result& wait)
{
    wait = {};
    if (!asked_) {
        if (!se.requestEditHash()) {
            wait = refused("the element cannot be looked at now");
            return false;
        }
        asked_ = true;
        refusals_ = 0;
        return false;
    }
    switch (se.editState()) {
        case SongOpState::Busy:
            if (++refusals_ >= kCardPolls) wait = fail("the card is not answering");
            return false;
        case SongOpState::Ready: break;
        default:
            wait = fail("the element could not be looked at");
            return false;
    }
    out = se.editHash();
    return true;
}

ElementNav::Result ElementNav::keying()
{
    ISongEngine* se = songEngine();
    if (!onLevel(ref_)) return fail(kOtherSong);
    uint64_t hash = 0;
    Result wait;
    if (!hashed(*se, hash, wait)) return wait;
    path_.back().hashAtEntry = hash;
    askContext();
    return finish();
}

/// What the level was edited to, once its scenes are on the card. A leave
/// that only lays and bakes an element (insertExisting(), makeFromRegion())
/// edits nothing in it.
ElementNav::Result ElementNav::leaveKeying()
{
    ISongEngine* se = songEngine();
    if (!onLevel(ref_)) return fail(kOtherSong);
    Result wait;
    if (!hashed(*se, leaveHash_, wait)) return wait;
    const Level& lv = path_.back();
    edited_ = job_ == Job::Leave && (scenesUnsaved_ || !lv.hashAtEntry || leaveHash_ != lv.hashAtEntry);
    if (lv.copyOnLeave) {
        copying_ = true;
        copyTitle_ = element_copy_title(lv.title, takenTitles(*se));
        return toRefit();
    }
    if (!edited_) return toRefit();
    phase_ = Phase::Using;
    asked_ = false;
    refusals_ = 0;
    return {};
}

ElementNav::Result ElementNav::toLeaving()
{
    phase_ = Phase::LeaveScenes;
    asked_ = false;
    refusals_ = 0;
    edited_ = false;
    scenesUnsaved_ = false;
    copying_ = false;
    plan_ = {};
    return {};
}

/// The scenes edited inside reach the card before the edit hash reads them:
/// the store writes them on its next sweep, and opening the level above would
/// otherwise write them into the element after its question was decided. A
/// sequencer that still holds edits after kScenesPolls is an edit the hash
/// cannot see: the level is taken as edited, so a shared element is asked
/// about rather than handed the edit whenever the store does write it.
ElementNav::Result ElementNav::leaveScenes()
{
    ISongEngine* se = songEngine();
    if (!onLevel(ref_)) return fail(kOtherSong);
    if (!se->scenesSaved() && ++refusals_ < kScenesPolls) return {};
    scenesUnsaved_ = !se->scenesSaved();
    phase_ = Phase::LeaveKeying;
    asked_ = false;
    refusals_ = 0;
    return {};
}

/// The uses are read again for the question, after the stop -- a scan asked
/// for while the song streamed waits for it -- and the level above is not one
/// of the others: it is where the edit was heard. The library is read first,
/// for the copies' titles: a scan answered has the list asked before it done.
ElementNav::Result ElementNav::usesRead()
{
    ISongEngine* se = songEngine();
    if (!onLevel(ref_)) return fail(kOtherSong);
    if (!asked_) {
        if (!se->requestElements() || !se->requestUses()) return refused("who else uses the element cannot be read now");
        asked_ = true;
        refusals_ = 0;
        return {};
    }
    if (se->usesPending()) {
        if (++refusals_ < kCardPolls) return {};
        return fail("the card is not saying who else uses the element");
    }
    const std::string& parent = path_[path_.size() - 2].open;
    size_t others = 0;
    for (const ElementUse& u : se->usesOf(ref_)) others += u.user != parent;
    if (!others) return toRefit();
    std::vector<std::string> copied;
    for (const auto& kv : copies_) copied.push_back(kv.first);
    plan_ = plan_element_copies(path_.front().open, se->usesIndex(), {ref_}, copied);
    question_ = Question{path_.back().title, others, {}};
    std::vector<std::string> taken = takenTitles(*se);
    for (const std::string& ref : plan_.forks) {
        question_.copies.push_back(element_copy_title(titleOf(*se, ref), taken));
        taken.push_back(question_.copies.back());
    }
    chosen_ = false;
    phase_ = Phase::Asking;
    return {};
}

bool ElementNav::asking() const { return job_ != Job::None && phase_ == Phase::Asking && !chosen_; }

bool ElementNav::choose(Choice c)
{
    if (!asking()) return refuse("nothing is asked");
    answer_ = c;
    chosen_ = true;
    return true;
}

ElementNav::Result ElementNav::answered()
{
    if (!chosen_) return {};
    switch (answer_) {
        case Choice::None: {
            Result r = fail(kCalledOff);
            r.calledOff = true;
            return r;
        }
        case Choice::Replace: return toRefit();
        case Choice::Copy:    break;
    }
    copying_ = true;
    copyTitle_ = question_.copies.front();
    return toRefit();
}

ElementNav::Result ElementNav::toRefit()
{
    phase_ = Phase::Refit;
    asked_ = false;
    refusals_ = 0;
    return {};
}

std::vector<std::string> ElementNav::takenTitles(ISongEngine& se) const
{
    std::vector<std::string> taken;
    for (const ElementInfo& e : se.elements()) taken.push_back(e.title);
    for (const Level& lv : path_) taken.push_back(lv.title);
    return taken;
}

std::string ElementNav::titleOf(ISongEngine& se, const std::string& ref) const
{
    for (const Level& lv : path_)
        if (lv.open == ref) return lv.title;
    for (const ElementInfo& e : se.elements())
        if (e.ref == ref) return e.title;
    return {};
}

/// A tempo turned inside the element -- the top bar, a host's clock, an undo
/// back past the enter -- is put back first: the bake is whole bars at the
/// song's tempo, or its block drifts against the song a little more each pass.
ElementNav::Result ElementNav::refit()
{
    ISongEngine* se = songEngine();
    if (!asked_) {
        bool apart = false, other = false, kept = false;
        {
            std::lock_guard<std::recursive_mutex> l(se->songMutex());
            AudioSong& song = se->song();
            other = song.name != ref_;
            apart = !other && std::fabs(effectiveBpm(song) - songBpm_) > kTempoEpsilon;
            if (apart) kept = keepRecordingsToTempo(song);
        }
        if (other) return fail(kOtherSong);
        if (!apart) return toSounds();
        if (kept) se->commit();
        if (!se->requestTempo(songBpm_)) return refused("the tempo cannot be set now");
        asked_ = true;
        return {};
    }
    switch (se->editState()) {
        case SongOpState::Busy:  return {};
        case SongOpState::Ready: return toSounds();
        default:                 return fail("the element's tempo could not be put back");
    }
}

ElementNav::Result ElementNav::toSounds()
{
    phase_ = Phase::Sounds;
    refusals_ = 0;
    return {};
}

/// The level's kit and instrument are loaded before anything of it is
/// rendered: SongSounds brings them in from a timer after the song opens, and
/// a freeze made before would play the sounds of the level opened before it,
/// stamped as this one's.
ElementNav::Result ElementNav::sounds()
{
    const SongSounds* ss = getPlatformServices().songSounds;
    if (ss && !ss->settled()) {
        if (++refusals_ < kSoundsPolls) return {};
        return fail("the element's kit or instrument did not load");
    }
    phase_ = Phase::Freezing;
    freezeTrack_ = 0;
    froze_ = false;
    refroze_ = false;
    asked_ = false;
    refusals_ = 0;
    return {};
}

int ElementNav::nextToFreeze()
{
    ISongEngine* se = songEngine();
    std::lock_guard<std::recursive_mutex> l(se->songMutex());
    const AudioSong& song = se->song();
    for (int t = freezeTrack_; t < AudioSong::kTracks; ++t) {
        const SongTrack& tr = song.tracks[t];
        if (tr.kind == TrackKind::Seq && tr.inUse && !song.silenced(t) && !song.seqPlaysNothing(t) &&
            se->freezeState((uint8_t)t) != FreezeState::Frozen)
            return t;
    }
    return AudioSong::kTracks;
}

bool ElementNav::bakeableFromCard()
{
    ISongEngine* se = songEngine();
    if (job_ != Job::Leave || froze_ || se->stretchWaiting()) return false;
    std::lock_guard<std::recursive_mutex> l(se->songMutex());
    const AudioSong& song = se->song();
    for (int t = 0; t < AudioSong::kTracks; ++t) {
        const SongTrack& tr = song.tracks[t];
        if (song.silenced(t)) continue;
        if (tr.kind == TrackKind::Audio) {
            /* A stretched recording whose length the song does not hold: only
             * the engine, reading the file, knows it needs no fitted copy. */
            if (tr.stretch == StretchMode::Off) continue;
            for (const SongClip& c : tr.clips)
                if (!c.isElement() && !c.file.empty() && !c.frames) return false;
            continue;
        }
        if (!tr.inUse) continue;
        if (!tr.seqBlocks) return false;
        for (const SongClip& c : tr.clips)
            if (!c.notes) return false;
    }
    return true;
}

/// A bake mixes a seq track from its freeze: each one not frozen is, in turn.
ElementNav::Result ElementNav::freezing()
{
    ISongEngine* se = songEngine();
    if (!asked_) {
        if (!onLevel(parentFreeze_ ? path_.back().open : ref_)) return fail(kOtherSong);
        freezeTrack_ = nextToFreeze();
        if (freezeTrack_ >= AudioSong::kTracks && parentFreeze_) return toSnapshot();
        if (freezeTrack_ >= AudioSong::kTracks && bakeableFromCard()) {
            /* Nothing of it needs the engine: the level above opens at once,
             * its blocks keep the old bake, and the relink pass that open asks
             * for bakes the element from the card in the background and links
             * it -- with the song playing or not. */
            changed_ = edited_;
            left_ = ref_;
            bakeFile_.clear();
            bakeFrames_ = 0;
            phase_ = Phase::Reopening;
            asked_ = false;
            refusals_ = 0;
            return {};
        }
        if (freezeTrack_ >= AudioSong::kTracks) {
            phase_ = Phase::Stretching;
            lastWaiting_ = 0;
            refusals_ = 0;
            return {};
        }
        if (!se->freezeTrack((uint8_t)freezeTrack_))
            return refused("track " + std::to_string(freezeTrack_ + 1) + " cannot be frozen now");
        froze_ = true;
        asked_ = true;
        refusals_ = 0;
        return {};
    }
    const BounceStatus b = se->bounceStatus();
    if (b.state == BounceState::Running) return {};
    if (b.state == BounceState::Failed) return fail("freezing track " + std::to_string(freezeTrack_ + 1) + ": " + b.error);
    if (se->freezeState((uint8_t)freezeTrack_) != FreezeState::Frozen)
        return fail("track " + std::to_string(freezeTrack_ + 1) + " did not freeze");
    ++freezeTrack_;
    asked_ = false;
    return {};
}

ElementNav::Result ElementNav::baking()
{
    ISongEngine* se = songEngine();
    if (!asked_) {
        if (!onLevel(ref_)) return fail(kOtherSong);
        if (!se->requestBakeElement()) return refused("the song is busy: the element cannot be baked now");
        asked_ = true;
        return {};
    }
    switch (se->editState()) {
        case SongOpState::Busy: return {};
        case SongOpState::Ready: break;
        default: {
            /* A freeze the bake found stale -- its kit saved since, unheard --
             * is no longer frozen: frozen again, once. */
            freezeTrack_ = 0;
            if (!refroze_ && onLevel(ref_) && nextToFreeze() < AudioSong::kTracks) {
                refroze_ = true;
                phase_ = Phase::Freezing;
                asked_ = false;
                refusals_ = 0;
                return {};
            }
            const auto report = se->editReport();
            return fail(report.empty() ? "the element could not be baked" : report.front());
        }
    }
    /* A song opened while the bake was queued is what it mixed. */
    if (!onLevel(ref_)) return fail(kOtherSong);
    const ElementBake bake = se->bakeResult();
    changed_ = edited_;
    left_ = ref_;
    bakeFile_ = bake.file;
    bakeFrames_ = bake.frames;
    phase_ = Phase::Reopening;
    asked_ = false;
    refusals_ = 0;
    return {};
}

/// The drop is tried for as long as a refused request is, and then left: the
/// element and its snapshot are the same, and the next list takes it off.
ElementNav::Result ElementNav::dropping()
{
    ISongEngine* se = songEngine();
    if (!asked_) {
        if (!se->requestDropSnapshot(ref_)) {
            if (++refusals_ < kRefusalPolls) return {};
            dropDone_ = true;
            return afterLink();
        }
        asked_ = true;
        refusals_ = 0;
        return {};
    }
    if (se->editState() == SongOpState::Busy && ++refusals_ < kCardPolls) return {};
    dropDone_ = true;
    return afterLink();
}

ElementNav::Result ElementNav::reopening()
{
    ISongEngine* se = songEngine();
    if (!asked_) {
        const size_t parent = path_.size() - 2;
        const std::string& name = path_[parent].open;
        const bool taken = parent == 0 ? se->requestOpen(name) : se->requestOpenElement(name);
        if (!taken) return refused("the song above cannot be opened now");
        asked_ = true;
        return {};
    }
    switch (openEnded(*se)) {
        case SongOpState::Busy:  return {};
        case SongOpState::Ready: break;
        default:                 return fail(se->openError() == SongOpenError::OpenNotSaved ? kNotSaved
                                                                                    : "the song above could not be opened");
    }
    if (!copying_) return linked();
    phase_ = Phase::Copying;
    asked_ = false;
    refusals_ = 0;
    return {};
}

bool ElementNav::editEnded(ISongEngine& se, SongOpState& state)
{
    state = se.editState();
    if (state != SongOpState::Busy) return true;
    const uint8_t now = se.editProgress();
    if (now != lastProgress_) {
        lastProgress_ = now;
        refusals_ = 0;
    }
    return ++refusals_ >= kCardPolls;
}

/// The element as it was edited becomes a new one, and the original goes back
/// to its snapshot, once the level above is open -- its last save has the edit
/// in it -- and the scenes edited are on the card: a save of them after the
/// snapshot went back would write the edit over the original again.
ElementNav::Result ElementNav::copying()
{
    ISongEngine* se = songEngine();
    if (!onLevel(path_[path_.size() - 2].open)) return fail(kOtherSong);
    if (!asked_) {
        if (!se->scenesSaved()) {
            if (++refusals_ < kScenesPolls) return {};
            return failCopy("its scenes are not on the card");
        }
        if (!se->requestCopyElements({{ref_, copyTitle_, true}}, {}, copies_)) {
            if (++refusals_ < kRefusalPolls) return {};
            return failCopy("the song is busy");
        }
        asked_ = true;
        refusals_ = 0;
        lastProgress_ = 0;
        return {};
    }
    SongOpState state;
    if (!editEnded(*se, state)) return {};
    if (state == SongOpState::Busy) return failCopy("the card is not making progress");
    if (state != SongOpState::Ready) {
        const auto report = se->editReport();
        return failCopy(report.empty() ? "the card would not take it" : report.front());
    }
    const auto made = se->elementsCopied();
    if (!made.count(ref_)) return failCopy("the card would not take it");
    for (const auto& kv : made) copies_[kv.first] = kv.second;
    /* Every element above on the path that something else plays holds the
     * copy now, and is copied in turn as it is left. */
    for (size_t i = 1; i + 1 < path_.size(); ++i)
        if (std::find(plan_.forks.begin(), plan_.forks.end(), path_[i].open) != plan_.forks.end())
            path_[i].copyOnLeave = true;
    return linked();
}

ElementNav::Result ElementNav::failCopy(const std::string& why)
{
    const std::string title = path_.back().title.empty() ? "the element" : path_.back().title;
    path_.pop_back();
    return fail("the copy was not made (" + why + "): the edit stays in " + title + ", unfinished");
}

/// In the parent every block of the element plays the bake just made.
ElementNav::Result ElementNav::linked()
{
    ISongEngine* se = songEngine();
    {
        std::lock_guard<std::recursive_mutex> l(se->songMutex());
        if (se->song().name != path_[path_.size() - 2].open) return fail(kOtherSong);
        const std::string to = copying_ ? copies_[ref_] : ref_;
        for (SongTrack& t : se->song().tracks) {
            for (SongClip& c : t.clips) {
                if (c.element != ref_) continue;
                c.element = to;
                if (bakeFile_.empty()) continue;   // a leave that did not wait: the old bake plays until relinked
                c.file = bakeFile_;
                c.frames = bakeFrames_;
                c.bakeBpm = songBpm_;   // the tempo refit() put back before the bake
            }
        }
    }
    se->commit();
    dropDone_ = false;
    return afterLink();
}

/// The snapshot the level owns is taken off: the element is as it was, or keeps
/// its edit for everyone. A copy put it back over the original already.
ElementNav::Result ElementNav::afterLink()
{
    ISongEngine* se = songEngine();
    if (!copying_ && path_.back().snapshotTaken && !dropDone_) {
        phase_ = Phase::Dropping;
        asked_ = false;
        refusals_ = 0;
        return {};
    }
    path_.pop_back();
    if (depth() > targetDepth_) {
        ref_ = path_.back().open;
        return toLeaving();
    }
    if (depth() == 0 && !copies_.empty()) {
        phase_ = Phase::RewriteUses;
        asked_ = false;
        refusals_ = 0;
        return {};
    }
    /* Opening the level dropped the stem of the one left; an element is
     * heard around again (its stem unchanged by what was edited inside it,
     * so found in the cache). */
    askContext();
    se->requestUses();
    return finish();
}

void ElementNav::reset()
{
    path_.clear();
    job_ = Job::None;
    phase_ = Phase::Idle;
    asked_ = false;
    parentFreeze_ = false;
    refusals_ = 0;
    contextBars_ = 0;
    usesAsked_ = false;
    copies_.clear();
    error_.clear();
}

/// Read afresh at the song: the copies made on the way up are on the card, and
/// the elements of the song that still play an original are found from them.
ElementNav::Result ElementNav::rewriteUses()
{
    ISongEngine* se = songEngine();
    if (!onLevel(path_.front().open)) return fail(kOtherSong);
    if (!asked_) {
        if (!se->requestElements() || !se->requestUses())
            return refused("who uses the elements copied cannot be read now");
        asked_ = true;
        refusals_ = 0;
        return {};
    }
    if (se->usesPending()) {
        if (++refusals_ < kCardPolls) return {};
        return fail("the card is not saying who uses the elements copied");
    }
    std::vector<std::string> copied;
    for (const auto& kv : copies_) copied.push_back(kv.first);
    const ElementCopyPlan plan = plan_element_copies(path_.front().open, se->usesIndex(), {}, copied);
    if (plan.forks.empty() && plan.rewrites.empty()) return rewritten();
    std::vector<ElementFork> forks;
    std::vector<std::string> taken = takenTitles(*se);
    for (const std::string& ref : plan.forks) {
        forks.push_back({ref, element_copy_title(titleOf(*se, ref), taken), false});
        taken.push_back(forks.back().title);
    }
    if (!se->requestCopyElements(forks, plan.rewrites, copies_)) return refused("the song is busy: its other elements cannot be copied now");
    phase_ = Phase::Rewriting;
    refusals_ = 0;
    lastProgress_ = 0;
    return {};
}

ElementNav::Result ElementNav::rewriting()
{
    ISongEngine* se = songEngine();
    SongOpState state;
    if (!editEnded(*se, state)) return {};
    if (state != SongOpState::Ready) {
        const auto report = se->editReport();
        const std::string why = state == SongOpState::Busy ? "the card is not making progress"
                              : report.empty() ? "the card would not take them" : report.front();
        return fail("the rest of the song still plays the originals (" + why + ")");
    }
    for (const auto& kv : se->elementsCopied()) copies_[kv.first] = kv.second;
    return rewritten();
}

ElementNav::Result ElementNav::rewritten()
{
    ISongEngine* se = songEngine();
    bool moved = false;
    {
        std::lock_guard<std::recursive_mutex> l(se->songMutex());
        if (se->song().name != path_.front().open) return fail(kOtherSong);
        for (SongTrack& t : se->song().tracks) {
            for (SongClip& c : t.clips) {
                const auto to = c.isElement() ? copies_.find(c.element) : copies_.end();
                if (to == copies_.end()) continue;
                c.element = to->second;
                moved = true;
            }
        }
    }
    if (moved) se->commit();
    copies_.clear();
    askContext();
    se->requestElements();
    se->requestUses();
    return finish();
}

bool ElementNav::draftWaiting() const
{
    syncRoot();
    return job_ == Job::None && path_.size() > 1 && path_.back().draft;
}

bool ElementNav::resolveDraft(bool keepEdit)
{
    if (busy()) return refuse("busy");
    if (!draftWaiting()) return refuse("there is no unfinished edit here");
    ISongEngine* se = engine();
    if (!se) return false;
    Level& lv = path_.back();
    if (keepEdit) {
        /* Edited since it was entered, whatever the hash said then. */
        lv.draft = false;
        lv.snapshotTaken = true;
        lv.hashAtEntry = 0;
        return true;
    }
    ref_ = lv.open;
    level_ = Level{lv.open, {}, lv.track, lv.bar};
    job_ = Job::Enter;
    leaveAfterEnter_ = false;
    newTitle_.clear();
    targetDepth_ = 0;
    phase_ = Phase::DraftUp;
    asked_ = false;
    refusals_ = 0;
    error_.clear();
    se->stop();
    return true;
}

/// The level above opened as it is: nothing of the element is baked or linked.
ElementNav::Result ElementNav::draftUp()
{
    ISongEngine* se = songEngine();
    if (se->playing()) return {};
    const size_t parent = path_.size() - 2;
    if (!asked_) {
        if (!onLevel(ref_)) return fail(kOtherSong);
        const bool taken = parent == 0 ? se->requestOpen(path_[parent].open) : se->requestOpenElement(path_[parent].open);
        if (!taken) return refused("the song above cannot be opened now");
        asked_ = true;
        return {};
    }
    switch (openEnded(*se)) {
        case SongOpState::Busy:  return {};
        case SongOpState::Ready: break;
        default:                 return fail(se->openError() == SongOpenError::OpenNotSaved ? kNotSaved
                                                                                    : "the song above could not be opened");
    }
    if (!onLevel(path_[parent].open)) return fail(kOtherSong);
    path_.pop_back();
    phase_ = Phase::DraftRestore;
    asked_ = false;
    refusals_ = 0;
    return {};
}

/// The snapshot goes back once the edit's scenes are on the card (a save of
/// them after it would undo it), then the element is entered again.
ElementNav::Result ElementNav::draftRestore()
{
    ISongEngine* se = songEngine();
    if (!asked_) {
        if (!se->scenesSaved()) {
            if (++refusals_ < kScenesPolls) return {};
            return fail("the element's scenes are not on the card: its edit stays");
        }
        if (!se->requestRestore(ref_)) return refused("the element cannot be put back now: its edit stays");
        asked_ = true;
        refusals_ = 0;
        return {};
    }
    switch (se->editState()) {
        case SongOpState::Busy:
            if (++refusals_ < kCardPolls) return {};
            return fail("the card is not putting the element back: its edit stays");
        case SongOpState::Ready: break;
        default:                 return fail("the element could not be put back: its edit stays");
    }
    return startEnter(ref_, level_.track, level_.bar, Job::Enter) ? Result{} : fail(error_);
}

ElementNav& elementNav()
{
    static ElementNav nav;
    return nav;
}

} // namespace crosspad
