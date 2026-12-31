// SPDX-License-Identifier: GPL-3.0-or-later
#include "crosspad/live/ReadOnly.hpp"
#include "crosspad/song/SongScenes.hpp"

#include "crosspad/kit/KitPathUtils.hpp"
#include "crosspad/platform/IFileSystem.hpp"
#include "crosspad/platform/PlatformServices.hpp"
#include "crosspad/sequencer/PatternSequencer.hpp"
#include "crosspad/sequencer/SequenceStore.hpp"
#include "crosspad/song/ISongEngine.hpp"

#include "../util/JsonFile.hpp"

#include <cstdio>
#include <utility>

namespace crosspad {

namespace {

std::string folderOf(const std::string& path)
{
    const size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

bool missing(const std::string& path)
{
    return getFileSystem().stat(path.c_str(), nullptr) == FsStat::Missing;
}

bool cardAnswers(const std::string& root)
{
    return getFileSystem().stat(root.c_str(), nullptr) == FsStat::Found;
}

} // namespace

void SongScenes::kitChanged(const std::string& kitJsonPath)
{
    std::lock_guard<std::mutex> lock(pathMutex_);
    pendingKit_ = kitJsonPath;
}

std::string SongScenes::currentFile() const
{
    std::lock_guard<std::mutex> lock(pathMutex_);
    return shownFile_;
}

void SongScenes::setCurrent(const std::string& path)
{
    current_ = path;
    std::lock_guard<std::mutex> lock(pathMutex_);
    shownFile_ = path;
}

SongScenes::Wanted SongScenes::wanted(const std::string& cardRoot)
{
    Wanted out;
    ISongEngine* se = getPlatformServices().songEngine;
    if (!se) { out.path = cardRoot + kLegacyFile; return out; }
    if (se->openState() != SongOpState::Ready) return out;
    std::lock_guard<std::recursive_mutex> l(se->songMutex());
    const AudioSong& song = se->song();
    if (song.dir.empty()) return out;
    out.hasSeqTrack = song.seqTracks() > 0;
    out.path = song.dir + "/" + SequenceStore::fileName();
    out.generation = se->openGeneration();
    return out;
}

bool SongScenes::save(const char* why)
{
    if (current_.empty()) return false;
    if (live::cardReadOnly()) { seq_.clearDirty(); return true; }
    const uint32_t edits = seq_.editGeneration();
    const SongSaveState was = saving_;
    if (SequenceStore::save(seq_, current_, &own_)) {
        seq_.clearDirty();
        if (seq_.editGeneration() != edits) seq_.markDirty();     // played while it was written
        saving_ = SongSaveState::Saved;
        saveAgain_.done();
        log(false, std::string("saved (") + why + "): " + current_);
        return true;
    }
    /* Left dirty on purpose: a later sweep tries again, which is what makes a
     * card reinserted after a write failure pick the take up. */
    saving_ = own_.foreign() ? SongSaveState::OtherSong : SongSaveState::Failing;
    saveAgain_.failed();
    if (saving_ != was)
        log(true, std::string(own_.foreign() ? "not this song's, left as it is (" : "save failed (") + why + "): " + current_);
    return false;
}

/// The scenes that are up, kept in memory until the card takes them. False when
/// there is no memory for them, or they changed meanwhile.
bool SongScenes::park()
{
    if (parked_.size() >= kMaxParked) return false;
    const uint32_t edits = seq_.editGeneration();
    std::shared_ptr<const PackedScenes> scenes = SequenceStore::pack(seq_);
    if (!scenes || seq_.editGeneration() != edits) return false;
    log(true, current_ + ": kept in memory until the card takes them");
    parked_.push_back({current_, std::move(scenes), own_});
    /* Said before the sequencer has nothing to save: scenesSaved() is asked in between. */
    if (ISongEngine* se = getPlatformServices().songEngine)
        se->setScenesSaveState(saving_ == SongSaveState::Failing ? saving_ : SongSaveState::ScenesWait);
    seq_.clearDirty();
    return true;
}

SongScenes::Landing SongScenes::land(Parked& parked)
{
    if (missing(folderOf(parked.path))) return Landing::OtherSong;
    if (SequenceStore::savePacked(*parked.scenes, parked.path, &parked.own)) {
        log(false, "saved at last: " + parked.path);
        return Landing::Saved;
    }
    return parked.own.foreign() ? Landing::OtherSong : Landing::Failed;
}

void SongScenes::landParked(const std::string& cardRoot)
{
    if (parked_.empty() || !cardAnswers(cardRoot) || !parkedAgain_.due()) return;
    parkedFailing_ = false;
    for (size_t i = parked_.size(); i-- > 0;) {
        const Landing end = land(parked_[i]);
        if (end == Landing::Saved) parked_.erase(parked_.begin() + (long)i);
        parkedFailing_ = parkedFailing_ || end == Landing::Failed;
    }
    if (parked_.empty()) parkedAgain_.done(); else parkedAgain_.failed();
}

/// A song without scenes of its own: a take played before any song was open
/// stays and is its; from before they were the song's, it gets the old shared
/// ones; a card older still, its kit's; else none.
void SongScenes::adopt(const std::string& cardRoot, const std::string& path, bool hasSeqTrack)
{
    const std::string legacy = cardRoot + kLegacyFile;
    const std::string mark = cardRoot + kAdoptedMark;
    const bool first = missing(mark);
    /* An element is newer than the shared file and holds no song's grooves from
     * before: it was given the card's old scenes, other than its kit tracks name. */
    if (path.find(std::string("/") + AudioSong::elementsDir() + "/") != std::string::npos) {
        seq_.resetScenes();
        seq_.clearDirty();
        log(false, path + ": an element, no scenes of its own");
        setCurrent(path);
        return;
    }
    const bool played = current_.empty() && seq_.dirty() && seq_.eventCount() > 0;
    const SequenceLoad shared =
        !played && (first || hasSeqTrack) ? SequenceStore::open(seq_, legacy) : SequenceLoad::Absent;
    if (shared == SequenceLoad::Unreadable) {
        /* They may be this song's: none are shown and none saved, and the sweep
         * asks again -- until they read, or something is played, which is then
         * the song's own. */
        if (warned_ != legacy) log(true, legacy + " is there but unreadable; " + path + " waits for it");
        warned_ = legacy;
        if (!current_.empty()) { seq_.resetScenes(); seq_.clearDirty(); }
        setCurrent("");
        saving_ = SongSaveState::ScenesNotRead;
        return;
    }
    if (played) {
        seq_.markDirty();
        setCurrent(path);
        log(false, path + ": keeps the " + std::to_string(seq_.eventCount()) + " events played before it opened");
    } else if (shared == SequenceLoad::Loaded) {
        seq_.markDirty();
        setCurrent(path);
        log(false, path + ": adopted " + std::to_string(seq_.eventCount()) + " events from " + legacy);
    } else {
        std::string kit;
        {
            std::lock_guard<std::mutex> lock(pathMutex_);
            kit = pendingKit_;
        }
        if (first && !kit.empty() &&
            SequenceStore::load(seq_, kitAssetPath(kit, SequenceStore::fileName()))) {
            seq_.markDirty();
            log(false, path + ": adopted " + std::to_string(seq_.eventCount()) + " events from the kit");
        } else {
            seq_.resetScenes();
            seq_.clearDirty();
            log(false, path + ": no scenes yet");
        }
        setCurrent(path);
    }
    /* Shared scenes nobody could read yet are still to be handed on. */
    if (first && !(played && warned_ == legacy) && !live::cardReadOnly()) {
        if (FILE* f = std::fopen(mark.c_str(), "w")) std::fclose(f);
    }
}

/// Whether the scenes that are up may go: they are on the card or parked, or
/// their song was deleted.
bool SongScenes::leaveCurrent()
{
    if (current_.empty() || !seq_.dirty()) return true;
    ISongEngine* se = getPlatformServices().songEngine;
    if (se && se->songDeleted(generation_)) return true;
    if (!missing(folderOf(current_)) && save("song change")) return !seq_.dirty();
    if (!park()) return false;
    parkedFailing_ = parkedFailing_ || saving_ == SongSaveState::Failing;
    parkedAgain_.done();
    return true;
}

/// Scenes parked for @p path are newer than its file, when that is theirs: they
/// come in for it. False when the file is what there is to read.
bool SongScenes::bringParked(const std::string& path)
{
    for (size_t i = parked_.size(); i-- > 0;) {
        if (parked_[i].path != path) continue;
        const Landing end = land(parked_[i]);
        if (end == Landing::OtherSong) continue;
        const bool up = end == Landing::Failed;
        if (up) {
            SequenceStore::openPacked(seq_, *parked_[i].scenes);
            own_ = std::move(parked_[i].own);
            seq_.markDirty();
            saving_ = SongSaveState::Failing;
            setCurrent(path);
            log(false, path + ": its scenes were still in memory");
        }
        parked_.erase(parked_.begin() + (long)i);
        return up;
    }
    return false;
}

/// The open song changed, was opened again, or its scenes were never read: the
/// last one's changes land in its folder, or are parked, and this one's come in.
void SongScenes::switchTo(const std::string& cardRoot, const Wanted& want)
{
    /* Without a card nothing is there, and none of it is known to be gone. */
    if (!cardAnswers(cardRoot)) return;
    const bool left = leaveCurrent();
    lastUp_ = !left && parked_.size() >= kMaxParked;
    if (!left) return;
    const std::string& path = want.path;
    reread_.store(false, std::memory_order_relaxed);
    generation_ = want.generation;
    saving_ = SongSaveState::Saved;
    saveAgain_.done();
    if (bringParked(path)) return;
    SequenceLoad got = readOwn(path, own_) ? SequenceStore::open(seq_, path) : SequenceLoad::Unreadable;
    /* Nothing there, of a card that has gone meanwhile, says nothing. */
    if (got == SequenceLoad::Absent && (own_.wasThere() || !cardAnswers(cardRoot))) got = SequenceLoad::Unreadable;
    switch (got) {
    case SequenceLoad::Loaded:
        setCurrent(path);
        log(false, "loaded " + std::to_string(seq_.eventCount()) + " events from " + path);
        return;
    case SequenceLoad::Unreadable:
        /* This song's grooves are in that file. Not reading it is no reason to
         * write over it, nor to leave the last song's scenes up to be edited
         * and never saved: nothing is shown and nothing saved until it reads,
         * and the sweep asks again -- on the board at boot this is usually the
         * FAT handles, taken by the kit load for a moment. */
        if (warned_ != path) log(true, path + " is there but unreadable; not saving until it reads");
        warned_ = path;
        seq_.resetScenes();
        setCurrent("");
        saving_ = SongSaveState::ScenesNotRead;
        return;
    case SequenceLoad::Absent:
        adopt(cardRoot, path, want.hasSeqTrack);
        return;
    }
}

void SongScenes::sweep(const std::string& cardRoot)
{
    pass(cardRoot);
    if (ISongEngine* se = getPlatformServices().songEngine)
        se->setScenesSaveState(lastUp_                           ? SongSaveState::LastScenesUp
                               : saving_ != SongSaveState::Saved ? saving_
                               : parked_.empty()                 ? SongSaveState::Saved
                               : parkedFailing_                  ? SongSaveState::Failing
                                                                 : SongSaveState::ScenesWait);
}

void SongScenes::pass(const std::string& cardRoot)
{
    ISongEngine* song = getPlatformServices().songEngine;
    const bool bouncing = song && song->bounceStatus().state == BounceState::Running;
    const bool playing = song && song->playing();
    if (!bouncing && !playing) landParked(cardRoot);

    const Wanted want = wanted(cardRoot);
    if (!want.path.empty() && !current_.empty() && want.path != current_ && want.generation &&
        want.generation == generation_) {
        /* The same open under another path: the song was renamed, and its file
         * and what is not saved yet went with it. */
        setCurrent(want.path);
    }
    /* Another song's scenes come in only while nothing plays them: a swap
     * under a running pattern would cut it mid-bar, and one under a take
     * would split it between two songs. */
    if (!want.path.empty() && (want.path != current_ || want.generation != generation_)) {
        if (seq_.state() == SequencerState::Idle) switchTo(cardRoot, want);
        return;
    }
    lastUp_ = false;
    if (current_.empty()) return;
    if (reread_.exchange(false, std::memory_order_acquire)) {
        OwnFile was = own_;
        switch (readOwn(current_, own_) ? SequenceStore::open(seq_, current_) : SequenceLoad::Unreadable) {
        case SequenceLoad::Loaded: saving_ = SongSaveState::Saved; return;
        /* The file is somebody else's newer one: what is up here is not saved
         * over it. Read as another song's is, until it reads. */
        case SequenceLoad::Unreadable: setCurrent(""); return;
        case SequenceLoad::Absent: own_ = std::move(was); break;        // gone, and still the one these are for
        }
    }

    if (song && song->songDeleted(generation_)) return;      // nothing goes back into its folder
    const bool forced = saveNow_.exchange(false, std::memory_order_acquire);
    if (!forced && !seq_.dirty()) return;
    /* Never mid-take: the pattern is still growing, and the file would be a
     * snapshot of half a performance. Closing the take marks it dirty again,
     * so nothing is lost by waiting. */
    if (seq_.isRecording()) { seq_.markDirty(); return; }
    /* Nor mid-bounce: the take needs every write the card can do, and it
     * dirties the scenes itself (selectScene). It lands after. */
    if (bouncing) { seq_.markDirty(); return; }
    /* Nor while the song streams: a write there was followed by reads of the
     * song's own ring of 0.7 s, the card busy after it (SD_TRACE slow_wr=
     * seq_store, hil_track_transitions edit, 2026-10-28). It lands at the
     * stop, as the song's own save does. */
    if (playing) {
        seq_.markDirty();
        if (forced) saveNow_.store(true, std::memory_order_release);
        return;
    }
    if (!live::cardReadOnly() && !cardAnswers(cardRoot)) {
        saving_ = SongSaveState::Failing;
        seq_.markDirty();
        return;
    }
    if (!forced && !saveAgain_.due()) return;

    save(forced ? "requested" : "dirty");
}

} // namespace crosspad
