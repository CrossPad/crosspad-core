// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/**
 * @file LiveSongEngine.hpp
 * @brief The song engine of a computer that shows a CrossPad.
 *
 * What an app edits (the arrangement, in memory) and what it reads from the
 * card go to the engine underneath, whose card is read-only (ReadOnly.hpp).
 * What plays, records, renders or writes is the CrossPad's: asking for it here
 * does nothing, because the same finger asked for it there, and how it goes is
 * answered from the BoardModel. Apps need not know which engine they have.
 * Until the state channel is there (older firmware) it is the engine underneath.
 */

#include "crosspad/live/Asked.hpp"
#include "crosspad/song/ISongEngine.hpp"

#include <atomic>

namespace crosspad::live {

class LiveSongEngine final : public ISongEngine {
public:
    LiveSongEngine(ISongEngine& inner, const BoardModel& board) : in_(inner), b_(board) {}

    /// The platform's loop: opens the song the CrossPad has open. True when a
    /// song was asked for now.
    bool follow();
    /// The open song read from the card again: the CrossPad wrote it, and what is here is not that.
    void reopen();
    /// The CrossPad's song is not on this side's card.
    bool songMissing() const { return missing_.load(); }

    // ── The card, read ──
    bool requestProjects() override { return in_.requestProjects(); }
    std::vector<std::string> projects() override { return in_.projects(); }
    bool requestElements() override { return in_.requestElements(); }
    std::vector<ElementInfo> elements() override { return in_.elements(); }
    bool requestUses() override { return in_.requestUses(); }
    std::vector<ElementUse> usesOf(const std::string& ref) override { return in_.usesOf(ref); }
    bool usesPending() const override { return in_.usesPending(); }
    ElementUses usesIndex() override { return in_.usesIndex(); }
    bool snapshotPending(const std::string& ref) override { return in_.snapshotPending(ref); }
    bool requestClips() override { return in_.requestClips(); }
    std::vector<ClipInfo> clips() override { return in_.clips(); }
    uint32_t listGeneration() const override { return in_.listGeneration(); }
    uint32_t openGeneration() const override { return in_.openGeneration(); }
    void clipsCame() override { in_.clipsCame(); }
    bool clipPeaks(const std::string& file, ClipPeaks& out) override { return in_.clipPeaks(file, out); }
    uint32_t peaksGeneration() const override { return in_.peaksGeneration(); }
    uint32_t framesPerBar() override { return in_.framesPerBar(); }
    uint32_t playEndBars() override { return in_.playEndBars(); }
    ElementClipState elementClipState(uint8_t t, size_t c) override { return in_.elementClipState(t, c); }
    std::string elementClipWhy(uint8_t t, size_t c) override { return in_.elementClipWhy(t, c); }
    bool elementClipRebakes(uint8_t t, size_t c) override { return in_.elementClipRebakes(t, c); }
    ElementBake bakeResult() override { return in_.bakeResult(); }
    bool requestEditHash() override { return in_.requestEditHash(); }
    uint64_t editHash() override { return in_.editHash(); }
    const char* debugLine() const override { return in_.debugLine(); }

    // ── The arrangement, in memory ──
    AudioSong& song() override { return in_.song(); }
    std::recursive_mutex& songMutex() override { return in_.songMutex(); }
    void commit() override { in_.commit(); }
    bool undo() override { return in_.undo(); }
    bool redo() override { return in_.redo(); }
    uint32_t undoSteps() const override { return in_.undoSteps(); }
    uint32_t redoSteps() const override { return in_.redoSteps(); }
    bool openSeqEdit(uint8_t t, uint32_t bar, uint8_t scene) override { return in_.openSeqEdit(t, bar, scene); }
    void syncSeqEdit() override { in_.syncSeqEdit(); }
    void closeSeqEdit() override { in_.closeSeqEdit(); }
    int32_t seqEditBar() const override { return in_.seqEditBar(); }
    void setSongScreen(bool up) override { if (!on()) in_.setSongScreen(up); }
    bool scenesSaved() const override { return on() || in_.scenesSaved(); }

    // ── Opening: the CrossPad's song, when it says so ──
    bool requestOpen(const std::string& n) override { return on() || in_.requestOpen(n); }
    bool requestOpenElement(const std::string& r) override { return on() || in_.requestOpenElement(r); }
    SongOpState openState() const override;
    SongOpenError openError() const override;
    SongSaveState saveState() const override { return on() ? SongSaveState::Saved : in_.saveState(); }
    void setScenesSaveState(SongSaveState s) override { in_.setScenesSaveState(s); }
    bool songDeleted(uint32_t generation) const override { return in_.songDeleted(generation); }

    // ── Work on the card: the CrossPad does it ──
    bool requestBakeElement() override { return on() ? asked() : in_.requestBakeElement(); }
    bool requestElementFromRegion(uint32_t a, uint32_t b) override { return on() ? asked() : in_.requestElementFromRegion(a, b); }
    bool requestElementFromSong(const std::string& n, const std::vector<std::string>& o) override
    { return on() ? asked() : in_.requestElementFromSong(n, o); }
    bool requestElementDiscard(const std::string& r) override { return on() ? asked() : in_.requestElementDiscard(r); }
    std::string elementMade() override { return on() ? std::string() : in_.elementMade(); }
    bool requestSnapshot(const std::string& r) override { return on() ? asked() : in_.requestSnapshot(r); }
    bool requestRestore(const std::string& r) override { return on() ? asked() : in_.requestRestore(r); }
    bool requestDropSnapshot(const std::string& r) override { return on() ? asked() : in_.requestDropSnapshot(r); }
    bool requestCopyElements(const std::vector<ElementFork>& f, const std::vector<std::string>& w,
                             const std::map<std::string, std::string>& c) override
    { return on() ? asked() : in_.requestCopyElements(f, w, c); }
    std::map<std::string, std::string> elementsCopied() override
    { return on() ? std::map<std::string, std::string>() : in_.elementsCopied(); }
    bool requestDeleteElement(const std::string& r) override { return on() ? asked() : in_.requestDeleteElement(r); }
    bool requestRename(const std::string& n) override { return on() ? asked() : in_.requestRename(n); }
    bool requestDelete() override { return on() ? asked() : in_.requestDelete(); }
    /// In memory, as the arrangement's other edits.
    bool requestTempo(float bpm) override { return in_.requestTempo(bpm); }
    bool requestMerge(uint32_t m, uint32_t a, uint32_t b) override { return on() ? asked() : in_.requestMerge(m, a, b); }
    bool requestExportLiveSet() override { return on() ? asked() : in_.requestExportLiveSet(); }
    bool requestExportWav() override { return on() ? asked() : in_.requestExportWav(); }
    bool requestImport(const std::string& f, uint32_t s, uint32_t e, uint8_t t, uint32_t b, uint32_t l) override
    { return on() ? asked() : in_.requestImport(f, s, e, t, b, l); }
    SongOpState editState() const override;
    uint8_t editProgress() const override { return on() ? b_.work().editPct : in_.editProgress(); }
    std::vector<std::string> editReport() override;
    uint8_t backgroundProgress() const override { return on() ? 0 : in_.backgroundProgress(); }
    bool backgroundBusy() const override { return !on() && in_.backgroundBusy(); }
    void idleBaking(bool allowed) override { if (!on()) in_.idleBaking(allowed); }
    uint32_t stretchWaiting() const override { return on() ? 0 : in_.stretchWaiting(); }
    uint8_t stretchProgress() const override { return on() ? 0 : in_.stretchProgress(); }
    bool requestContext(const ContextRequest& r) override { return on() || in_.requestContext(r); }
    void contextSolo(bool v) override { if (!on()) in_.contextSolo(v); }
    ContextState contextState() const override { return on() ? ContextState::None : in_.contextState(); }
    std::string contextWhy() override { return on() ? std::string() : in_.contextWhy(); }

    // ── Bounce and freeze ──
    bool bounceScene(uint8_t s, uint8_t t) override { return on() || in_.bounceScene(s, t); }
    bool bounceSeqTrack(uint8_t t) override { return on() || in_.bounceSeqTrack(t); }
    bool freezeTrack(uint8_t t) override { return on() || in_.freezeTrack(t); }
    bool freezeTrackLive(uint8_t t) override { return on() || in_.freezeTrackLive(t); }
    FreezeState freezeState(uint8_t t) override;
    BounceStatus bounceStatus() override;
    void cancelBounce() override { if (!on()) in_.cancelBounce(); }

    // ── Playback ──
    bool liveStart() override { return on() || in_.liveStart(); }
    bool liveLaunch(uint8_t t, const std::string& f, uint16_t b) override { return on() || in_.liveLaunch(t, f, b); }
    bool liveStop(uint8_t t) override { return on() || in_.liveStop(t); }
    void liveQuant(uint8_t b) override { in_.liveQuant(b); }
    bool liveState(LiveState& out) override { return in_.liveState(out); }
    bool seqLaunch(uint8_t s) override { return on() || in_.seqLaunch(s); }
    void seqCancel() override { if (!on()) in_.seqCancel(); }
    bool seqPlaySong(int e, int s) override { return on() || in_.seqPlaySong(e, s); }
    bool seqState(SeqState& out) override;
    bool play(uint32_t from) override { return on() || in_.play(from); }
    bool playWithTake(uint32_t from, SyncTake t) override { return on() || in_.playWithTake(from, t); }
    bool playCountedIn(uint32_t from, SyncTake t, uint8_t b) override { return on() || in_.playCountedIn(from, t, b); }
    uint8_t countInBeatsLeft() const override { return on() ? b_.transport().songCountIn : in_.countInBeatsLeft(); }
    void stop() override { if (!on()) in_.stop(); }
    bool playing() const override { return on() ? b_.transport().playing : in_.playing(); }
    double positionBars() const override { return on() ? b_.transport().bars : in_.positionBars(); }
    uint32_t framesPlayed() const override { return on() ? positionFrames() : in_.framesPlayed(); }
    uint32_t positionFrames() const override;
    uint32_t streamAheadFrames() const override { return on() ? UINT32_MAX : in_.streamAheadFrames(); }
    uint32_t underruns() const override { return on() ? 0 : in_.underruns(); }
    uint32_t openFailures() const override { return on() ? 0 : in_.openFailures(); }
    void trackLevels(int t, float& l, float& r) override { if (on()) l = r = 0.0f; else in_.trackLevels(t, l, r); }
    void ringVoices(uint8_t& s, uint8_t& n) override { if (on()) s = n = 0; else in_.ringVoices(s, n); }

    // ── Takes ──
    bool recordSeq(uint32_t from, SyncTake t, uint8_t b) override { return on() || in_.recordSeq(from, t, b); }
    bool seqPunch(SyncTake t) override { return on() || in_.seqPunch(t); }
    SyncTake seqTake() const override { return on() ? (SyncTake)b_.transport().take : in_.seqTake(); }
    bool seqPunchable() const override { return on() ? b_.transport().punchable : in_.seqPunchable(); }

private:
    bool on() const { return b_.live(); }
    bool asked() { waiting_.now(); return true; }

    ISongEngine& in_;
    const BoardModel& b_;
    std::string asking_;                      ///< the name follow() asked for last
    uint32_t askedRevision_ = 0;
    uint32_t looked_ = ~0u;               ///< the opening whose folder was looked for
    std::atomic<bool> missing_{false};
    Asked waiting_{b_};
};

} // namespace crosspad::live
