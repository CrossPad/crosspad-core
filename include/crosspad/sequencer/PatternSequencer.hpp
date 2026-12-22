// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "crosspad/pad/PadPerformance.hpp"
#include "crosspad/sequencer/ISequencerEngine.hpp"
#include "crosspad/sequencer/MetronomeNode.hpp"
#include "crosspad/sequencer/SequencerController.hpp"
#include "crosspad/sequencer/SequencerTypes.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace crosspad {

/// A loop recorder for the pads, on the metronome's clock.
///
/// This is the portable software `ISequencerEngine` the interface always
/// anticipated -- the Arduino build wraps ML_MidiSeq, this one needs no engine
/// underneath because MetronomeNode already counts samples in the render. Both
/// the click a player follows and the grid their take is quantised to are then
/// read from the same counter, so a hit cannot land on the grid and off the
/// click at once.
///
/// **Scenes, not layers.** One sequence sounds at a time and each carries its
/// own bar count; selecting another queues it and the swap happens at the loop
/// end, never mid-bar. That is what makes per-scene lengths simple: the active
/// scene's length *is* the loop, pushed into the metronome so the click's
/// downbeat and the pattern's bar one are the same instant. Layering scenes
/// with different lengths would be polymetric and is deliberately not what this
/// does.
///
/// Threading, which is the whole reason for the ring below: hits arrive on
/// whichever thread runs the pads and must be stamped *there*, at the moment
/// they happen, or the timestamp inherits the queue latency it was supposed to
/// measure. Playback runs on whatever thread calls poll(). So noteIn() only
/// pushes into a single-producer/single-consumer ring and poll() drains it --
/// no lock is taken on either side, and neither can block the other.
///
/// Editing a scene (bars, double, halve, removing one, loading) and poll() are
/// another matter: both rewrite the event arrays, so they take editMutex_.
/// poll() runs on a task, never the audio thread, and an edit holds the lock
/// for one pass over at most kMaxEvents events -- microseconds a poll can wait.
class PatternSequencer : public ISequencerEngine {
public:
    /// Fired for every note due, from the thread that calls poll(). `on` false
    /// is the release: a pad that is pressed and never released stays latched
    /// as held, which lights its LED for good and leaves every reader of
    /// "is this pad pressed" answering yes forever.
    using NoteSink = void (*)(void* ctx, uint8_t pad, uint8_t velocity, bool on);
    /// The same, with how each press is to sound (PadPerformance): a hit
    /// recorded under 16 levels plays its source pad, at its level, whatever
    /// mode the pads are in by then. A release carries a plain one.
    using PerformedSink = void (*)(void* ctx, uint8_t pad, uint8_t velocity, bool on,
                                   PadPerformance performance);
    /// The same, with the route it plays through: a song's kit tracks and
    /// its Pitch track play through different engines (SongSpan::route), so
    /// the note has to say which. Route 0 is the kits'; a sink without
    /// routes plays only it.
    using RoutedSink = void (*)(void* ctx, uint8_t route, uint8_t pad, uint8_t velocity, bool on,
                                PadPerformance performance);
    /// Routes a note can play through: the kits' engine (0), a Pitch track's
    /// instrument (2). 1 was a second kit's until core 2.33 and plays nothing.
    static constexpr uint8_t kRoutes = 3;
    /// What a hit coming in would sound as (PadManager::performanceFor());
    /// @p velocity becomes the one that would sound.
    using PerformanceSource = PadPerformance (*)(void* ctx, uint8_t pad, uint8_t& velocity);

    /// Scene slots. Not MAX_SEQ_INDEX + 1 any more: that constant is the
    /// controller's own bookkeeping for solo and sequence navigation, while
    /// this is how many scenes a kit may hold. How many it actually holds is
    /// sceneCount(), which a player grows and shrinks; the rest of the slots
    /// cost their .bss and nothing else.
    static constexpr uint8_t  kNumSequences = 8;
    static constexpr uint16_t kMaxEvents    = 192;   ///< per scene
    static constexpr uint8_t  kInputRing    = 32;    ///< hits in flight
    static constexpr uint8_t  kMaxBars      = 8;     ///< per scene
    static constexpr uint8_t  kDefaultBars  = 4;
    /// Ticks per quarter note, for storage only. A saved pattern must survive
    /// being loaded at another tempo or sample rate, and a position in samples
    /// does not -- so the file holds ticks and the conversion happens on the
    /// way in and out. 96 divides a sixteenth (24) and a triplet (32) exactly.
    static constexpr uint16_t kPpq = SequencerLimits::PPQ;

    void attach(MetronomeNode* clock) { clock_ = clock; }
    /// The controller mirrors transport state for the UI. It is the caller's
    /// half of the contract the interface already assumes: the engine reports
    /// where it got to, the controller holds it.
    void setController(SequencerController* c) { controller_ = c; }
    void setSink(NoteSink fn, void* ctx) { sink_ = fn; performedSink_ = nullptr; routedSink_ = nullptr; sinkCtx_ = ctx; }
    void setSink(PerformedSink fn, void* ctx) { performedSink_ = fn; sink_ = nullptr; routedSink_ = nullptr; sinkCtx_ = ctx; }
    void setSink(RoutedSink fn, void* ctx) { routedSink_ = fn; sink_ = nullptr; performedSink_ = nullptr; sinkCtx_ = ctx; }
    /// The route the scene plays through on the clock's loop (no song map):
    /// the seq view of a Pitch block plays the instrument.
    void setSceneRoute(uint8_t route) { sceneRoute_.store(route < kRoutes ? route : 0, std::memory_order_relaxed); }
    uint8_t sceneRoute() const { return sceneRoute_.load(std::memory_order_relaxed); }
    /// Asked at every hit: a take keeps what the hit sounded as, not only
    /// which pad it was. Without one every hit is plain.
    void setPerformanceSource(PerformanceSource fn, void* ctx) { perfSource_ = fn; perfCtx_ = ctx; }

    // ── Input, called from the pad thread ─────────────────────────────────

    /// Stamp a hit with the clock position it happened at. Cheap and wait-free;
    /// safe to call when nothing is recording (it is dropped in poll()).
    void noteIn(uint8_t pad, uint8_t velocity);
    /// Stamp the pad's release the same way: a note recorded with its press
    /// gets how long it was held, and plays back held that long -- what a
    /// chord, or a sample on HOLD, needs. A release with no recorded press
    /// open is dropped.
    void noteOut(uint8_t pad);
    /// The name main's recorder gave noteOut() (bc0789a): the same release.
    void noteRelease(uint8_t pad) { noteOut(pad); }

    // ── Driven from a timer or the audio task ─────────────────────────────

    /// Fires everything due since the last call, records whatever came in, and
    /// wraps at the loop point. Call it often -- the firing jitter is exactly
    /// this function's period.
    void poll();

    // ── ISequencerEngine ──────────────────────────────────────────────────

    void setLength(uint8_t beats) override;
    void setQuantization(Quantization q) override { quant_ = q; }
    /// What a take is being snapped to, or Off. For the UI and tests.
    Quantization quantization() const { return quant_; }
    void setLoop(bool loop) override { loop_ = loop; }
    /// Any pre-length turns the count-in on: it is whole bars of the metre
    /// the click is in (countInBars()), whatever length the caller had in mind.
    void setPreLen(uint8_t len) override { setCountIn(len > 0); }
    void setCountIn(bool on) override { countIn_.store(on, std::memory_order_relaxed); }
    bool countIn() const override { return countIn_.load(std::memory_order_relaxed); }
    void setCountInBars(uint8_t bars) override {
        countInBars_.store(bars >= kMaxCountInBars ? kMaxCountInBars : (bars ? bars : 1),
                           std::memory_order_relaxed);
    }
    uint8_t countInBars() const override { return countInBars_.load(std::memory_order_relaxed); }
    uint8_t countInBeats() const override {
        return countIn() && clock_ ? (uint8_t)(clock_->beatsPerBar() * countInBars()) : 0;
    }
    static constexpr uint8_t kMaxCountInBars = 2;

    /// Swing is a scene's own -- a song's seq track plays a scene of its own,
    /// so each track has its feel: these four are the scene on show's
    /// (activeScene()), sceneSwing() / setSceneSwing() any one's.
    void setSwing(uint8_t percent) override { setSceneSwing(activeSeq_, percent, sceneSwingPerBeat(activeSeq_)); }
    uint8_t swing() const override { return sceneSwing(activeSeq_); }
    void setSwingPerBeat(uint8_t perBeat) override { setSceneSwing(activeSeq_, sceneSwing(activeSeq_), perBeat); }
    uint8_t swingPerBeat() const override { return sceneSwingPerBeat(activeSeq_); }
    /// Scene @p seq's swing: @p percent of the scale (clamped to kMaxSwing),
    /// on the subdivision @p perBeat names (2 eighths, 4 sixteenths, 8
    /// thirty-seconds; any other keeps the one it had). Saved with the scene
    /// (SequenceStore).
    void setSceneSwing(uint8_t seq, uint8_t percent, uint8_t perBeat);
    uint8_t sceneSwing(uint8_t seq) const {
        return seq < kNumSequences ? swing_[seq].load(std::memory_order_relaxed) : 0;
    }
    uint8_t sceneSwingPerBeat(uint8_t seq) const {
        return seq < kNumSequences ? swingPerBeat_[seq].load(std::memory_order_relaxed) : 2;
    }
    /// The pads scene @p seq's swing moves (a bit a pad); the rest play
    /// straight. Saved with the scene.
    void setSceneSwingPads(uint8_t seq, uint16_t mask);
    uint16_t sceneSwingPads(uint8_t seq) const {
        return seq < kNumSequences ? swingPads_[seq].load(std::memory_order_relaxed) : 0xFFFF;
    }
    void setSwingPads(uint16_t mask) override { setSceneSwingPads(activeSeq_, mask); }
    uint16_t swingPads() const override { return sceneSwingPads(activeSeq_); }

    /// 100 puts a hit on its line; less keeps that share of how far off it was.
    void setQuantizeStrength(uint8_t percent) override {
        strength_.store(percent > 100 ? 100 : percent, std::memory_order_relaxed);
    }
    uint8_t quantizeStrength() const override { return strength_.load(std::memory_order_relaxed); }

    /// Mute and solo are how the pattern is heard now, not part of it: kept
    /// until the kit changes (resetScenes()), never saved.
    void setPadMuted(uint8_t pad, bool muted) override {
        if (pad >= 16) return;
        if (muted) muted_.fetch_or((uint16_t)(1u << pad), std::memory_order_relaxed);
        else       muted_.fetch_and((uint16_t)~(1u << pad), std::memory_order_relaxed);
    }
    bool padMuted(uint8_t pad) const override {
        return pad < 16 && (muted_.load(std::memory_order_relaxed) >> pad) & 1u;
    }
    void setSoloPad(uint8_t pad) override {
        solo_.store(pad < 16 ? pad : SequencerLimits::NO_SOLO, std::memory_order_relaxed);
    }
    uint8_t soloPad() const override { return solo_.load(std::memory_order_relaxed); }
    /// Whether the scene's notes on @p pad are played: the soloed pad only,
    /// or every pad not muted.
    bool padAudible(uint8_t pad) const {
        const uint8_t solo = soloPad();
        return solo < 16 ? pad == solo : !padMuted(pad);
    }
    /// The scale is 0..100 and 100 is as far as a sampler's swing knob goes:
    /// the off-beat three quarters of the way through the pair. Past that it
    /// would land on the next subdivision, which is not a feel any more -- it
    /// is the note moved.
    static constexpr uint8_t kMaxSwing = 100;
    uint8_t countInLeft() const override {
        return (state_ == SequencerState::PreBeat && clock_) ? clock_->countInBeatsLeft() : 0;
    }

    /// Recording always targets the scene that is sounding -- you record into
    /// what you hear -- so this only moves the selection.
    void selectSeqRecord(uint8_t seq) override { select(seq); }
    /// Whether a scene takes part in "next scene" cycling. An empty scene you
    /// are not using is worth stepping over rather than through.
    void selectDirect(uint8_t seq, bool enabled) override {
        if (seq < kNumSequences) sceneEnabled_[seq] = enabled;
    }
    /// Queue a scene. It becomes active at the end of the current loop, or at
    /// once when nothing is running.
    void select(uint8_t seq) override;
    void selectScene(uint8_t seq) override { select(seq); }

    void playback() override;
    /// Play from @p pos samples into the loop, stopping first if running:
    /// the scene follows another timeline (the audio song) instead of
    /// starting at its own bar one. With @p countInBeats the clock counts
    /// them first and the scene waits in PreBeat, as a take does.
    void playbackAt(uint32_t pos, uint8_t countInBeats = 0);
    void record() override;
    void overdub() override;
    void stop() override;
    void reset() override;

    // ── Laid on a song's timeline ─────────────────────────────────────────

    /// A note of a song's seq block as the song plays it: samples into the
    /// block's notes, which are @c SongSpan::loop long. Straight -- the swing
    /// is put on as it plays, as on a scene's.
    struct SongNote { uint32_t pos = 0; uint32_t len = 0; uint8_t pad = 0; uint8_t vel = 0; uint8_t perf = 0; };
    using SongNotes = std::shared_ptr<const std::vector<SongNote>>;
    /// Where under a song notes sound: song samples [a, b), and the sample of
    /// them it is at on @c a. @c notes are the block's own, sorted, @c loop
    /// samples long and played round; null is the scene that is sounding.
    struct SongSpan {
        uint32_t a = 0, b = 0, scene = 0;
        SongNotes notes;
        uint32_t loop = 0;
        uint8_t  route = 0;   ///< the kit it plays (RoutedSink): its track's
        uint8_t  track = 0xFF;   ///< the song track it is of (SongEngine), 0xFF none
        uint8_t  swingScene = 0xFF;   ///< whose swing its notes play with: its track's scene, 0xFF the one on show
    };
    /// Play only what is under @p spans of the song it is laid on, instead
    /// of looping the scene on the click: a seq track cut into blocks
    /// (AudioSong). The song's position is counted here, from the
    /// playbackAt() position (playback(): from zero) on the same clock, and
    /// wraps at @p wrapFrom to @p wrapTo the way the song does; @p wrapFrom 0
    /// runs off the end into silence. The click, a scene's take and the loop
    /// bookkeeping stay on the scene's own loop -- a take records where the
    /// clock is, as without; a take onto the song (beginSongTake()) records
    /// where the song is.
    void setSongMap(const std::vector<SongSpan>& spans, uint32_t wrapFrom, uint32_t wrapTo);
    /// setSongMap() with @p now, and @p later in its place once @p afterSamples
    /// more of the song have played: what the song's ring has mixed ahead
    /// (SongEngine), so a track that goes from its notes to its freeze -- or
    /// back -- changes over where its audio does, not 1.5 s before it. A
    /// setSongMap(), clearSongMap() or another call drops a later map still
    /// waiting.
    void setSongMapThen(const std::vector<SongSpan>& now, std::vector<SongSpan> later, uint32_t afterSamples,
                        uint32_t wrapFrom, uint32_t wrapTo);
    /// Samples until a later map (setSongMapThen()) takes over; 0 none waits.
    uint32_t songMapLaterIn() const;
    void clearSongMap();
    /// The map plays nothing while muted, and keeps counting: Arrange's REC
    /// replaces what is under the take, so it is not heard under it either.
    void setSongMapMuted(bool muted) { mapMuted_.store(muted ? 0xFF : 0, std::memory_order_relaxed); }
    bool songMapMuted() const { return mapMuted_.load(std::memory_order_relaxed) != 0; }
    /// The same a route at a time, a bit each: a REC on one kit track keeps
    /// what is under it quiet while the other track plays on.
    void setSongRoutesMuted(uint8_t mask) { mapMuted_.store(mask, std::memory_order_relaxed); }
    uint8_t songRoutesMuted() const { return mapMuted_.load(std::memory_order_relaxed); }
    /// Notes of @p route (song samples) the song should have struck already:
    /// a take's pass that landed -- with the map that holds it -- only after
    /// the head had passed their place, as a REC's lap one lands just after
    /// lap two began and its beat one went unheard until lap three. One no
    /// more than @p window samples behind where the head was when the map
    /// was last set is struck at the next poll, late; one at or past that
    /// place is the map's to strike, one further behind waits a lap.
    void strikePassed(uint8_t route, const std::vector<SongNote>& notes, uint32_t window);

    // ── A take onto the song (Arrange's REC and DUB) ──────────────────────

    /// A hit taken onto the song: where the song was (samples, quantised and
    /// unswung as a scene's take is), how long it was held, and which lap of
    /// the song's loop it was played in (songTakeLaps() when it was struck).
    struct SongTakeNote { uint32_t pos = 0; uint32_t len = 0; uint8_t pad = 0; uint8_t vel = 0; uint8_t perf = 0; uint16_t lap = 0; };
    /// Keep every hit from now on at the song position it is played at --
    /// laid on the song map, which must be set -- instead of in a scene. Room
    /// for @p capacity notes is made here, on the caller's thread, because the
    /// poll that drains the hits never allocates; past it a hit is dropped.
    /// A hit is taken back off the swing of scene @p scene -- the track's it
    /// records onto -- as a scene's take is off its own. False when the room
    /// cannot be had.
    bool beginSongTake(size_t capacity, uint8_t scene);
    /// Hand over every note taken and released since the last call, oldest
    /// first. @p closeHeld ends the notes still held where the song is now,
    /// and hands them over as well: the take is over.
    void takeSongNotes(std::vector<SongTakeNote>& out, bool closeHeld);
    /// Stop keeping hits; what was not handed over is dropped.
    void endSongTake();
    bool songTaking() const { return songTaking_.load(std::memory_order_acquire); }
    /// Times the song has wrapped since beginSongTake(): a take going round a
    /// loop region is one pass a lap. A note held over the wrap ends there.
    uint16_t songTakeLaps() const { return takeLap_.load(std::memory_order_acquire); }
    /// Where the song is, in samples, as the map counts it.
    uint32_t songMapPosition() const;

    void clearAll(uint8_t startPad, uint8_t endPad) override;
    void clearSeq(uint8_t seqIdx, uint8_t endPad) override;

    void setClickAudible(bool audible) override { if (clock_) clock_->setAudible(audible); }
    /// The tempo everything is counted at, and the one a kit carries in
    /// kit.json. Not a plain forward to the clock: a beat becomes a different
    /// number of samples, so whatever is already recorded is rescaled with it.
    void setClickBpm(float bpm) override;
    void resetClick() override { if (clock_) clock_->resetPosition(); }
    float getClickBpm() const override { return clock_ ? clock_->bpm() : 120.0f; }
    int getClickPos() const override { return clock_ ? (int)clock_->currentBeat() : 0; }
    void setClickLevel(float level) override { if (clock_) clock_->setLevel(level); }
    float clickLevel() const override { return clock_ ? clock_->level() : 0.0f; }
    void setClickDivision(uint8_t div) override { if (clock_) clock_->setDivision(div); }
    uint8_t clickDivision() const override { return clock_ ? clock_->division() : 1; }
    void setClickSound(ClickSound c) override { if (clock_) clock_->setSound(c); }
    ClickSound clickSound() const override { return clock_ ? clock_->sound() : ClickSound::Click; }

    // ── State, for the UI and HIL ─────────────────────────────────────────

    SequencerMode  mode()  const { return mode_; }
    SequencerState state() const { return state_; }
    uint8_t  sceneCount() const override { return sceneCount_; }
    bool     addScene() override;
    bool     removeScene(uint8_t seq) override;
    /// For the store: how many scenes the file held.
    void     setSceneCount(uint8_t n);
    uint8_t  activeScene()  const override { return activeSeq_; }
    uint8_t  pendingScene() const override { return pendingSeq_; }
    uint8_t  recordSequence() const { return activeSeq_; }
    bool     sceneEnabled(uint8_t s) const { return s < kNumSequences && sceneEnabled_[s]; }
    uint16_t eventCount(uint8_t s) const { return s < kNumSequences ? counts_[s] : 0; }
    uint16_t sceneEventCount(uint8_t s) const override { return eventCount(s); }
    bool     sceneEvent(uint8_t seq, uint16_t i, float& at, uint8_t& pad, uint8_t& vel) const override;
    uint16_t eventCount() const;
    /// Bars of the scene that is sounding.
    uint8_t  bars() const { return sceneBars(activeSeq_); }
    uint8_t  sceneBars(uint8_t seq) const override { return seq < kNumSequences ? bars_[seq] : 0; }
    /// 0..1 through the loop, for a playhead.
    float    progress() const override;

    /// Bars of the scene that is sounding. Applied at once: the loop this sets
    /// is the loop the click counts.
    void setBars(uint8_t bars) { setSceneBars(activeSeq_, bars); }
    void setSceneBars(uint8_t seq, uint8_t bars) override;
    /// Twice as long by playing it twice: every event copied one old loop
    /// later. Refused while that scene is taking a recording, and when the
    /// bars or the events would not fit, rather than doubling half a pattern.
    bool doubleScene(uint8_t seq) override;
    /// Half as long, keeping the first half; false below two bars.
    bool halveScene(uint8_t seq) override;
    /// Held erase: set from the UI, read where hits are drained.
    void setErasing(bool on) override { erasing_.store(on, std::memory_order_relaxed); }
    bool erasing() const override { return erasing_.load(std::memory_order_relaxed); }

    // ── Note repeat ───────────────────────────────────────────────────────
    /// A pad held plays again on every line of this grid, as on the MPC:
    /// on the clock's lines while the pattern runs, every so many beats of
    /// the tempo from the press while it is stopped. A take records each
    /// repeat as a hit one line apart, the press itself one line long. Off:
    /// a hit is one hit. Set from the UI, any thread.
    ///
    /// A repeat is the press again: it sounds as the press did (under 16
    /// levels the source pad at its level) on the scene's route, a take keeps
    /// it on its line of the quantise grid unless this pad already has a note
    /// there, and a pad pressed with ERASE held does not repeat. Switching it
    /// on from Off forgets the pads held so far: only a press made from then
    /// on rolls, so one whose release never reached noteOut() cannot.
    using NoteRepeat = crosspad::NoteRepeat;
    void setNoteRepeat(NoteRepeat r) override
    {
        const uint8_t v = (uint8_t)(r < NoteRepeat::Count ? r : NoteRepeat::Off);
        if (v && !repeat_.load(std::memory_order_relaxed)) repHeld_.store(0, std::memory_order_release);
        repeat_.store(v);
    }
    NoteRepeat noteRepeat() const override { return (NoteRepeat)repeat_.load(std::memory_order_relaxed); }
    /// Lines of @p r to a beat; 0 for Off.
    static uint8_t repeatPerBeat(NoteRepeat r);
    /// A pad is held with note repeat on: poll as often as while playing.
    bool noteRepeatActive() const
    {
        return repeat_.load(std::memory_order_relaxed) != 0 && repHeld_.load(std::memory_order_relaxed) != 0;
    }

    // ── Song ──────────────────────────────────────────────────────────────
    // Edited under editMutex_ like the scenes; each block is one atomic word
    // and the length another, so the UI reads them without the lock.
    static constexpr uint8_t kSongMax        = 32;
    static constexpr uint8_t kSongMaxRepeats = 16;

    uint8_t songLength() const override { return songLen_.load(std::memory_order_acquire); }
    bool    songBlock(uint8_t i, uint8_t& scene, uint8_t& repeats) const override;
    bool    songInsert(uint8_t i, uint8_t scene, uint8_t repeats) override;
    bool    songRemove(uint8_t i) override;
    bool    songSet(uint8_t i, uint8_t scene, uint8_t repeats) override;
    void    setSongMode(bool on) override;
    bool    songMode() const override { return songMode_.load(std::memory_order_relaxed); }
    void    setSongLoop(bool on) override { songLoop_.store(on); markDirty(); }
    bool    songLoop() const override { return songLoop_.load(); }
    uint8_t songPosition() const override { return songPos_.load(std::memory_order_relaxed); }
    uint8_t songPass() const override { return songPass_.load(std::memory_order_relaxed); }
    void    songLocate(uint8_t i) override;

    /// How long event @p i is held, as a share of its scene; 0 for a hit.
    float sceneEventLength(uint8_t seq, uint16_t i) const override;
    bool sceneNote(uint8_t seq, uint16_t i, uint32_t& ticks, uint32_t& lenTicks,
                   uint8_t& pad, uint8_t& vel) const override;
    int  addSceneNote(uint8_t seq, uint32_t ticks, uint8_t pad, uint8_t vel, uint32_t lenTicks) override;
    bool removeSceneNote(uint8_t seq, uint16_t i) override;
    bool setSceneNote(uint8_t seq, uint16_t i, uint32_t ticks, uint8_t vel, uint32_t lenTicks) override;

    /// The same in samples, for tests.
    uint32_t eventLength(uint8_t seq, uint16_t i) const {
        std::lock_guard<std::recursive_mutex> lock(editMutex_);
        return seq < kNumSequences && i < counts_[seq] ? events_[seq][i].len : 0;
    }

    /// One recorded event, for storage, tests and any UI that draws the pattern.
    bool eventAt(uint8_t seq, uint16_t i, uint32_t& pos, uint8_t& pad, uint8_t& vel) const {
        std::lock_guard<std::recursive_mutex> lock(editMutex_);
        if (seq >= kNumSequences || i >= counts_[seq]) return false;
        pos = events_[seq][i].pos;
        pad = events_[seq][i].pad;
        vel = events_[seq][i].vel;
        return true;
    }

    // ── Storage ───────────────────────────────────────────────────────────
    // Positions cross this boundary as ticks, never samples: see kPpq.

    /// Back to what a kit nobody has recorded into looks like: no events,
    /// default lengths, scene one active. Clearing only the events would leave
    /// the previous kit's bar counts behind, which is not "empty".
    void resetScenes();

    /// Add an event straight into a scene, position and length in ticks. For
    /// loading. Not RT-safe against a running poll(); load while stopped.
    bool addEventTicks(uint8_t seq, uint32_t ticks, uint8_t pad, uint8_t vel, uint32_t lenTicks = 0,
                       PadPerformance performance = {});
    /// How event @p i sounded when it was recorded; plain for a hit made with
    /// no performance mode.
    PadPerformance eventPerformance(uint8_t seq, uint16_t i) const;
    /// One event with its position in ticks, for saving.
    bool eventAtTicks(uint8_t seq, uint16_t i, uint32_t& ticks, uint8_t& pad, uint8_t& vel) const;
    /// How long event @p i is held, in ticks; 0 for a hit.
    uint32_t eventLengthTicks(uint8_t seq, uint16_t i) const;
    /// True when something changed that the card does not have yet. The store
    /// clears it once the write lands. Atomic because the flag is set on the
    /// poll thread and read on whichever thread owns the card.
    bool dirty() const { return dirty_.load(std::memory_order_relaxed); }
    void clearDirty() { dirty_.store(false, std::memory_order_relaxed); }
    void markDirty()  {
        dirty_.store(true, std::memory_order_relaxed);
        editGen_.fetch_add(1, std::memory_order_release);
    }
    /// Moves on every change the card would need -- what the store's dirty
    /// flag says, for a reader that must not clear it: the seq view handing
    /// its scene back to an Arrange block (ISongEngine::syncSeqEdit()).
    uint32_t editGeneration() const { return editGen_.load(std::memory_order_acquire); }
    bool isRecording() const {
        return (mode_ == SequencerMode::Record || mode_ == SequencerMode::Overdub)
               && state_ == SequencerState::Running;
    }

private:
    /// `fresh` marks an event recorded during the pass now playing. Without it
    /// a hit quantised a few samples backwards lands inside the window about to
    /// fire and sounds twice -- once from the pad, once from its own recording.
    /// Cleared at the wrap, where the loop legitimately comes round to it.
    /// `len`: samples the pad was held when it was recorded, and is held for
    /// when it plays; 0 is a hit -- released on the next poll, as everything
    /// recorded before lengths were.
    /// `perf`: what the hit sounded as (PadPerformance::pack()), 0 for plain.
    /// `pad` stays the pad struck, so a 16 levels part keeps a lane per level.
    struct Event { uint32_t pos; uint8_t pad; uint8_t vel; uint8_t fresh; uint8_t perf; uint32_t len; };
    /// `early`: count-in samples still to play when the hit was made, 0 once
    /// the loop runs. The clock holds position 0 through a count-in, so this
    /// is the only record of how far before beat one a hit was. `vel` 0 is a
    /// release (noteOut()). `elapsed`: the clock's unwrapped count
    /// (MetronomeNode::elapsedSamples) when it was made -- what a length is
    /// measured on, so a hold over the loop end, or over several, is not read
    /// back as a short one. `before`: made before the clock ran -- a take
    /// onto the song asked for, the song still getting ready to start.
    struct Hit   { uint32_t pos; uint32_t early; uint8_t pad; uint8_t vel; uint8_t perf; uint32_t elapsed; bool before; };
    /// A recorded press still held: where the finger went down on the clock,
    /// and where its event was stored, to find it again at the release.
    /// `at`: where the note starts on the unwrapped count (beat one for a
    /// press made in the count-in).
    struct Open  { uint32_t start; uint32_t pos; uint8_t seq; bool on; uint32_t at; };

    /// Rounds to the nearest grid line, wrapping a hit that rounds up past the
    /// loop end back to zero -- a hit a hair early on beat one belongs at the
    /// start of the loop, not the end of it.
    uint32_t quantise(uint32_t pos, uint32_t loop) const;
    /// Samples of the subdivision scene @p seq swings, 0 when it is straight.
    uint32_t swingSamples(uint8_t seq) const;
    /// Ticks to samples and back, at the tempo now; false without a clock.
    uint32_t ticksToSamples(uint32_t ticks) const;
    uint32_t samplesToTicks(uint32_t samples) const;
    /// Scene @p seq's loop in samples, whether it sounds or not.
    uint32_t sceneLoopSamples(uint8_t seq) const;
    /// How far the off-beat of a @p unit-long subdivision is pushed, in samples.
    uint32_t swingLate(uint32_t unit, uint8_t seq) const;
    /// Where @p pos of scene @p seq sounds with its swing: every second
    /// subdivision later by the swing's share of one, wrapping at the loop end.
    /// A pad the scene's swing leaves out (sceneSwingPads()) plays straight.
    uint32_t swung(uint32_t pos, uint8_t seq, uint8_t pad) const {
        return swung(pos, clock_ ? clock_->loopSamples() : 0, seq, pad);
    }
    /// The same, wrapping at @p loop: a song block's notes go round their own.
    uint32_t swung(uint32_t pos, uint32_t loop, uint8_t seq, uint8_t pad) const;
    /// The inverse, for a hit recorded while scene @p seq swings: the player
    /// aimed at what they heard, so the heard position comes back to the
    /// straight grid before it is quantised. Without this, recording a swung
    /// eighth lands it on the next sixteenth.
    uint32_t unswung(uint32_t pos, uint8_t seq, uint8_t pad) const;
    /// Whether scene @p seq's swing moves @p pad.
    bool swingsPad(uint8_t seq, uint8_t pad) const {
        return pad >= 16 || (sceneSwingPads(seq) >> pad) & 1u;
    }
    /// Grid lines to the beat: 1, 2, 3, 4, 6 or 8, and 0 with quantisation
    /// off. The triplets are what make it a count rather than a divisor.
    uint8_t  gridPerBeat() const;
    /// The grid a take snaps to in samples, 0 with quantisation off. Rounded
    /// down, so it answers "about how wide is a step" -- where a line actually
    /// falls is quantise()'s business.
    uint32_t gridSamples() const;
    /// How far before beat one a count-in hit may be and still land on it:
    /// half a grid step, which is where it would have rounded anyway.
    uint32_t downbeatGrace() const;
    void     drainInput(uint32_t loop, uint32_t head);
    /// Push a hit or a release into the input ring; wait-free.
    void     stamp(uint8_t pad, uint8_t velocity, uint8_t perf = 0);
    /// A release: the open note on @p h's pad gets its length.
    void     closeNote(const Hit& h, uint32_t loop);
    /// Every note still held when the take stops ends where the clock is.
    void     closeOpenNotes();
    /// Count the held notes down by @p samples and let go of the ones done.
    void     releaseHeld(uint32_t samples);
    void     fireWindow(uint32_t from, uint32_t to, uint8_t route);
    /// The song map's turn: @p samples more of the song, fired through it.
    void     fireSong(uint32_t samples, uint32_t loop);
    void     fireSongRun(uint32_t samples, uint32_t loop, uint32_t rest);
    /// Strike @p pad as a note recorded at @p len samples is struck: let go
    /// first if a note still holds it, then held for what is left of @p len
    /// after the @p gone samples of this poll it sounds in, or a hit.
    void     strike(uint8_t route, uint8_t pad, uint8_t vel, uint8_t perf, uint32_t len, uint32_t gone);
    /// Note repeat: the held pads on every line of [from, to) on the clock.
    void     fireRepeats(uint32_t from, uint32_t to, uint32_t loop, bool taking);
    /// Note repeat with the clock stopped: on the tempo, from each press.
    void     fireRepeatsStopped();
    /// A recorded note's length, set now: a press under note repeat is one line.
    void     setLastLength(uint8_t seq, uint8_t pad, uint32_t pos, uint32_t len);
    /// A block's own notes due in [@p from, @p to) of their @p loop.
    void     fireNotes(const std::vector<SongNote>& notes, uint32_t loop, uint32_t from, uint32_t to,
                       uint8_t route, uint8_t swingScene);
    /// Where the song was when @p h was struck, and the lap it was in.
    uint32_t songPosOf(const Hit& h, uint32_t loop, uint16_t& lap) const;
    /// A hit of a take onto the song: kept open until its release.
    void     takeSongHit(const Hit& h, uint32_t loop);
    /// A release during a take onto the song: its note is complete.
    void     takeSongRelease(const Hit& h, uint32_t loop);
    /// Every held note of a take onto the song ends at song sample @p at;
    /// at a @p wrap one struck onto the next lap's beat one stays held.
    void     closeSongHeld(uint32_t at, bool wrap);
    /// A Record take replaces as it goes: what was there before, under the
    /// part of the loop the head is passing, is taken out before it sounds.
    void     eraseWindow(uint32_t from, uint32_t to);
    /// Scene @p seq has a note of @p pad stored at @p pos (@p freshOnly: one
    /// recorded during the pass now playing).
    bool     padOnLine(uint8_t seq, uint8_t pad, uint32_t pos, bool freshOnly) const;
    /// poll() under editMutex_; its presses are collected, not played.
    void     pollLocked();
    /// A press or release for the sink: played at once, or -- inside poll()
    /// -- collected and played once the lock is let go. The sink runs pad
    /// logic that can wait on the sample player; holding the lock through it
    /// held every UI read of the pattern for as long.
    void     emit(uint8_t route, uint8_t pad, uint8_t vel, bool on, uint8_t perf = 0, uint32_t ago = 0);
    /// Play one collected press through whichever sink is set.
    void     sinkPress(uint8_t route, uint8_t pad, uint8_t vel, bool on, uint8_t perf);
    bool     hasSink() const { return sink_ || performedSink_ || routedSink_; }
    void     addEvent(uint8_t seq, uint32_t pos, uint8_t pad, uint8_t vel, uint8_t perf, bool fresh = true);
    /// Drop every event of @p pad from @p seq.
    void     erasePad(uint8_t seq, uint8_t pad);
    /// setSceneBars() without taking the lock, for callers that hold it.
    void     applySceneBars(uint8_t seq, uint8_t bars);
    /// At a loop end in song mode: count the pass, move to the next block
    /// when this one is done, and hand its scene the loop. False when the
    /// song ran out and stopped the transport.
    bool     songAdvance();
    static uint16_t packBlock(uint8_t scene, uint8_t repeats) {
        return (uint16_t)((scene << 8) | repeats);
    }
    /// Make a queued scene the one that sounds, and hand its length to the
    /// click. Only ever called at a loop end, or while stopped. @p remember
    /// false for a change the song made: the file records the scene a player
    /// left, not every block a song passed through.
    void     applyScene(uint8_t seq, bool remember = true);
    /// One place that moves the transport, so the controller can never
    /// disagree with the engine about what is running.
    void     setTransport(SequencerMode m, SequencerState st);
    /// Start the clock for a take: through a count-in when one is set and the
    /// clock was stopped, straight in otherwise.
    void     startTake(SequencerMode m);

    MetronomeNode* clock_   = nullptr;
    NoteSink       sink_    = nullptr;
    PerformedSink  performedSink_ = nullptr;
    RoutedSink     routedSink_ = nullptr;
    void*          sinkCtx_ = nullptr;
    std::atomic<uint8_t> sceneRoute_{0};
    PerformanceSource perfSource_ = nullptr;
    void*          perfCtx_ = nullptr;

    Event    events_[kNumSequences][kMaxEvents] = {};
    uint16_t counts_[kNumSequences] = {};
    uint8_t  bars_[kNumSequences] = { kDefaultBars, kDefaultBars, kDefaultBars, kDefaultBars };
    bool     sceneEnabled_[kNumSequences] = { true, true, true, true };

    Hit                   ring_[kInputRing] = {};
    std::atomic<uint32_t> ringHead_{0};   // producer
    std::atomic<uint32_t> ringTail_{0};   // consumer

    std::atomic<SequencerMode>  mode_{SequencerMode::None};     ///< set under editMutex_
    std::atomic<SequencerState> state_{SequencerState::Idle};   ///< set under editMutex_
    Quantization   quant_ = SequencerLimits::DEFAULT_QUANTIZATION;
    /// A kit starts with one scene and gets more when somebody asks for them.
    uint8_t  sceneCount_ = 1;
    uint8_t  activeSeq_  = 0;
    uint8_t  pendingSeq_ = 0;
    std::atomic<bool> countIn_{false};
    std::atomic<uint8_t> countInBars_{1};
    std::atomic<uint8_t> swing_[kNumSequences] = {};            ///< a scene's percent, 0 = straight
    std::atomic<uint8_t> swingPerBeat_[kNumSequences] = { 2, 2, 2, 2, 2, 2, 2, 2 };  ///< a scene's swung subdivision
    std::atomic<uint16_t> swingPads_[kNumSequences] = { 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF,
                                                        0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF };   ///< the pads it moves
    std::atomic<uint8_t>  strength_{100};   ///< quantize strength, %
    std::atomic<uint16_t> muted_{0};        ///< a bit a pad
    std::atomic<uint8_t>  solo_{SequencerLimits::NO_SOLO};
    bool     loop_       = true;
    std::atomic<bool> dirty_{false};
    std::atomic<uint32_t> editGen_{0};
    std::atomic<bool> erasing_{false};
    /* Note repeat. The pad thread (noteIn/noteOut) keeps which pads are held,
     * how hard, where on the clock and when; the poll keeps what it has done
     * with each press. */
    std::atomic<uint8_t>  repeat_{0};
    std::atomic<uint16_t> repHeld_{0};
    std::atomic<uint8_t>  repVel_[16] = {};
    std::atomic<uint8_t>  repPerf_[16] = {};  ///< what the press sounded as (PadPerformance::pack())
    std::atomic<uint32_t> repPressPos_[16] = {};
    std::atomic<int64_t>  repPressUs_[16] = {};
    std::atomic<uint32_t> repPresses_[16] = {};
    uint32_t repSeen_[16] = {};   ///< the press each pad's repeats are counted from
    bool     repFirst_[16] = {};  ///< its first line not judged yet: too close to the press is the press
    int64_t  repNextUs_[16] = {}; ///< stopped: when it plays again
    bool     repErase_[16] = {};  ///< its press came with ERASE held: an erase, not a roll
    mutable std::recursive_mutex editMutex_;
    struct Press { uint8_t pad; uint8_t vel; bool on; uint8_t perf; uint8_t route; uint16_t ago; };
    /// A poll fires at most a whole scene, releases each of those notes, and
    /// every pad held from before it.
    static constexpr uint16_t kMaxPresses = 2 * kMaxEvents + 32;
    /// poll()'s collection, here rather than on the poll task's stack: it is
    /// over a kilobyte, and only the one thread that polls ever fills it.
    Press    pressBuf_[kMaxPresses] = {};
    Press*   presses_    = nullptr;   // set only while poll() collects
    uint16_t pressCount_ = 0;

    std::atomic<uint16_t> song_[kSongMax] = {};
    std::atomic<uint8_t>  songLen_{0};
    std::atomic<bool>     songMode_{false};
    std::atomic<bool>     songLoop_{true};
    std::atomic<uint8_t>  songPos_{0};
    std::atomic<uint8_t>  songPass_{0};
    /// A block asked for while running, taken at the next loop end; -1 none.
    std::atomic<int16_t>  songJump_{-1};

    /* setSongMap(): the spans, where the song is, and where it wraps. */
    std::vector<SongSpan> map_;
    std::vector<SongSpan> mapLater_;   ///< setSongMapThen()'s, while laterLeft_
    uint32_t laterLeft_ = 0;
    bool     mapOn_ = false;
    std::atomic<uint32_t> mapPos_{0};
    uint32_t mapFrom_ = 0;               ///< where the song was started
    uint32_t mapWrapFrom_ = 0;
    uint32_t mapWrapTo_ = 0;
    std::atomic<uint8_t> mapMuted_{0};   ///< a bit a route
    uint32_t mapSetAt_ = 0;              ///< mapPos_ when setSongMap() last ran
    /* strikePassed(): struck at the next poll. */
    struct Passed { uint32_t len; uint8_t route, pad, vel, perf; };
    static constexpr uint8_t kPassedMax = 16;
    Passed   passed_[kPassedMax] = {};
    uint8_t  passedCount_ = 0;

    /* beginSongTake(): the notes taken, the ones still held, and the laps. */
    struct TakeOpen { uint32_t pos; uint32_t start; uint8_t vel; uint8_t perf; uint16_t lap; bool on; };
    std::vector<SongTakeNote> take_;
    size_t   takeCap_ = 0;
    uint8_t  takeScene_ = 0;
    TakeOpen takeOpen_[16] = {};
    std::atomic<bool>     songTaking_{false};
    std::atomic<uint16_t> takeLap_{0};

    SequencerController* controller_ = nullptr;
    uint32_t lastPos_ = 0;      ///< the clock's own (leadPosition()), as all the poll goes by
    uint32_t headAt_ = 0;       ///< frame of the render lastPos_ is heard at (NoteTime)
    uint32_t after_ = 0;        ///< samples of the poll's window after the stretch being struck
    uint32_t preBeatPos_ = 0;   // where the loop starts once a count-in hands over
    /// Pads fired on the previous poll, released at the start of the next one.
    /// One poll of gate -- shorter than any human tap, long enough that the
    /// press and the release are not the same instant. A hit's, not a note's.
    /// A bit per pad of each route: route * 16 + pad.
    uint64_t pendingRelease_ = 0;   ///< a bit per route and pad: kRoutes * 16
    /// Pads a note with a length holds down, and the samples each has left.
    uint64_t held_ = 0;             ///< a bit per route and pad: kRoutes * 16
    uint32_t relLeft_[kRoutes * 16] = {};
    /// Presses recorded and not yet released, one per pad.
    Open     open_[16] = {};
};

} // namespace crosspad
