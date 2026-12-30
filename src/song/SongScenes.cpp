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

/// The open song's scenes file; "" while no song is open.
std::string SongScenes::wantedFile(const std::string& cardRoot, bool& hasSeqTrack)
{
    hasSeqTrack = false;
    ISongEngine* se = getPlatformServices().songEngine;
    if (!se) return cardRoot + kLegacyFile;
    if (se->openState() != SongOpState::Ready) return {};
    std::lock_guard<std::recursive_mutex> l(se->songMutex());
    const AudioSong& song = se->song();
    if (song.dir.empty()) return {};
    hasSeqTrack = song.seqTracks() > 0;
    return song.dir + "/" + SequenceStore::fileName();
}

bool SongScenes::save(const char* why)
{
    if (current_.empty()) return false;
    if (live::cardReadOnly()) { seq_.clearDirty(); return true; }
    /* Another card may hold a song of the same name: only the file these scenes
     * were read from or saved as is written over. */
    uint64_t there = 0;
    const bool ok = fileMarkOf(current_, there) && (!there || there == mark_) &&
                    SequenceStore::save(seq_, current_, &mark_);
    if (ok) {
        seq_.clearDirty();
        log(false, std::string("saved (") + why + "): " + current_);
    } else {
        /* Left dirty on purpose: the next sweep tries again, which is what
         * makes a card reinserted after a write failure pick the take up. */
        if (!saveFailed_) log(true, std::string("save failed (") + why + "): " + current_);
    }
    saveFailed_ = !ok;
    return ok;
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

/// The open song changed (or its scenes were never read): the last one's
/// changes land in its folder -- unless that went with a delete or a rename --
/// and this one's scenes come in.
void SongScenes::switchTo(const std::string& cardRoot, const std::string& path, bool hasSeqTrack)
{
    /* Without a card nothing is there, and none of it is known to be gone. */
    if (!cardAnswers(cardRoot)) return;
    /* Not saved, they stay up and the sweep tries again: this song's scenes
     * would take the place of the only copy. Asked for once more, the song gets
     * its own whatever the card says: it may never take a file again. */
    if (!current_.empty() && seq_.dirty() && !missing(folderOf(current_)) && !save("song change")) {
        ISongEngine* se = getPlatformServices().songEngine;
        const uint32_t gen = se ? se->openGeneration() : 0;
        if (heldFor_ != path) { heldFor_ = path; heldGen_ = gen; }
        if (gen == heldGen_) return;
        log(true, current_ + ": its last edits are given up");
    }
    heldFor_.clear();
    uint64_t mark = 0;
    const SequenceLoad got = fileMarkOf(path, mark) ? SequenceStore::open(seq_, path) : SequenceLoad::Unreadable;
    mark_ = mark;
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
        return;
    case SequenceLoad::Absent:
        if (!mark && cardAnswers(cardRoot)) adopt(cardRoot, path, hasSeqTrack);
        return;
    }
}

void SongScenes::sweep(const std::string& cardRoot)
{
    bool hasSeqTrack = false;
    const std::string want = wantedFile(cardRoot, hasSeqTrack);
    /* Another song's scenes come in only while nothing plays them: a swap
     * under a running pattern would cut it mid-bar, and one under a take
     * would split it between two songs. */
    if (!want.empty() && want != current_) {
        if (seq_.state() == SequencerState::Idle) switchTo(cardRoot, want, hasSeqTrack);
        return;
    }
    if (current_.empty()) return;
    if (reread_.exchange(false, std::memory_order_acquire)) {
        uint64_t mark = 0;
        const SequenceLoad got = fileMarkOf(current_, mark) ? SequenceStore::open(seq_, current_) : SequenceLoad::Unreadable;
        mark_ = mark;
        switch (got) {
        case SequenceLoad::Loaded: seq_.clearDirty(); return;
        /* The file is somebody else's newer one: what is up here is not saved
         * over it. Read as another song's is, until it reads. */
        case SequenceLoad::Unreadable: setCurrent(""); return;
        case SequenceLoad::Absent: break;
        }
    }

    const bool forced = saveNow_.exchange(false, std::memory_order_acquire);
    if (!forced && !seq_.dirty()) return;
    /* Never mid-take: the pattern is still growing, and the file would be a
     * snapshot of half a performance. Closing the take marks it dirty again,
     * so nothing is lost by waiting. */
    if (seq_.isRecording()) { seq_.markDirty(); return; }
    /* Nor mid-bounce: the take needs every write the card can do, and it
     * dirties the scenes itself (selectScene). It lands after. */
    ISongEngine* song = getPlatformServices().songEngine;
    if (song && song->bounceStatus().state == BounceState::Running) { seq_.markDirty(); return; }
    /* Nor while the song streams: a write there was followed by reads of the
     * song's own ring of 0.7 s, the card busy after it (SD_TRACE slow_wr=
     * seq_store, hil_track_transitions edit, 2026-10-28). It lands at the
     * stop, as the song's own save does. */
    if (song && song->playing()) {
        seq_.markDirty();
        if (forced) saveNow_.store(true, std::memory_order_release);
        return;
    }

    save(forced ? "requested" : "dirty");
}

} // namespace crosspad
