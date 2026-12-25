// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/**
 * @file LiveSequencer.hpp
 * @brief The pattern sequencer of a computer that shows a CrossPad.
 *
 * The scenes, their notes and the settings are the PatternSequencer's
 * underneath, which the replayed inputs edit; its transport never runs. Whether
 * and where the pattern plays is the CrossPad's. Until the state channel is
 * there it is the sequencer underneath.
 */

#include "crosspad/live/BoardModel.hpp"
#include "crosspad/sequencer/PatternSequencer.hpp"
#include "crosspad/sequencer/SequencerController.hpp"

namespace crosspad::live {

class LiveSequencer final : public ISequencerEngine {
public:
    LiveSequencer(PatternSequencer& inner, const BoardModel& board) : in_(inner), b_(board) {}

    /// The platform's loop, @p nowMs a steady clock: the mode and state into
    /// @p shown, and the scene, tempo and click that stayed apart put right.
    void follow(SequencerController& shown, uint32_t nowMs);
    /// A pad as it was played. While the CrossPad records its note is put in
    /// the scene here too, on the grid.
    void played(uint8_t pad, uint8_t velocity);

    /// Who hears the pattern's hits as the CrossPad's position passes them: the
    /// pads on the screen light up as they do there. follow()'s thread.
    using Sink = void (*)(uint8_t pad, uint8_t velocity, bool on);
    void setSink(Sink s) { sink_ = s; }

    // ── The transport is the CrossPad's ──
    void playback() override { if (!on()) in_.playback(); }
    void record() override   { if (!on()) in_.record(); }
    void overdub() override  { if (!on()) in_.overdub(); }
    void stop() override     { if (!on()) in_.stop(); }
    void reset() override    { if (!on()) in_.reset(); }
    void resetClick() override { if (!on()) in_.resetClick(); }
    float    progress() const override     { return on() ? b_.transport().progress : in_.progress(); }
    uint8_t  countInLeft() const override  { return on() ? b_.transport().countInLeft : in_.countInLeft(); }
    uint8_t  activeScene() const override  { return runs() ? b_.transport().scene : in_.activeScene(); }
    uint8_t  pendingScene() const override { return runs() ? b_.transport().pendingScene : in_.pendingScene(); }
    bool     songMode() const override     { return on() ? b_.transport().songMode : in_.songMode(); }
    uint8_t  songPosition() const override { return runs() ? b_.transport().songPos : in_.songPosition(); }
    uint8_t  songPass() const override     { return on() ? b_.transport().songPass : in_.songPass(); }
    int      getClickPos() const override;
    void     setSongMode(bool v) override  { if (!on()) in_.setSongMode(v); }

    // ── The rest is underneath ──
    void setLength(uint8_t v) override { in_.setLength(v); }
    void setQuantization(Quantization q) override { in_.setQuantization(q); }
    void setLoop(bool v) override { in_.setLoop(v); }
    void setPreLen(uint8_t v) override { in_.setPreLen(v); }
    void setCountIn(bool v) override { in_.setCountIn(v); }
    bool countIn() const override { return in_.countIn(); }
    uint8_t countInBeats() const override { return in_.countInBeats(); }
    void setCountInBars(uint8_t v) override { in_.setCountInBars(v); }
    uint8_t countInBars() const override { return in_.countInBars(); }
    void setSwing(uint8_t v) override { in_.setSwing(v); }
    uint8_t swing() const override { return in_.swing(); }
    void setSwingPerBeat(uint8_t v) override { in_.setSwingPerBeat(v); }
    uint8_t swingPerBeat() const override { return in_.swingPerBeat(); }
    void setSwingPads(uint16_t v) override { in_.setSwingPads(v); }
    uint16_t swingPads() const override { return in_.swingPads(); }
    void setQuantizeStrength(uint8_t v) override { in_.setQuantizeStrength(v); }
    uint8_t quantizeStrength() const override { return in_.quantizeStrength(); }
    void setPadMuted(uint8_t p, bool v) override { in_.setPadMuted(p, v); }
    bool padMuted(uint8_t p) const override { return in_.padMuted(p); }
    void setSoloPad(uint8_t p) override { in_.setSoloPad(p); }
    uint8_t soloPad() const override { return in_.soloPad(); }
    void selectSeqRecord(uint8_t s) override { in_.selectSeqRecord(s); }
    void selectDirect(uint8_t s, bool v) override { in_.selectDirect(s, v); }
    void select(uint8_t s) override { in_.select(s); }
    void selectScene(uint8_t s) override { in_.selectScene(s); }
    void clearAll(uint8_t a, uint8_t b) override { in_.clearAll(a, b); }
    void clearSeq(uint8_t s, uint8_t e) override { in_.clearSeq(s, e); }
    void setSceneBars(uint8_t s, uint8_t v) override { in_.setSceneBars(s, v); }
    uint8_t sceneBars(uint8_t s) const override { return in_.sceneBars(s); }
    uint8_t sceneCount() const override { return in_.sceneCount(); }
    bool addScene() override { return in_.addScene(); }
    bool removeScene(uint8_t s) override { return in_.removeScene(s); }
    uint16_t sceneEventCount(uint8_t s) const override { return in_.sceneEventCount(s); }
    bool sceneEvent(uint8_t s, uint16_t i, float& at, uint8_t& p, uint8_t& v) const override { return in_.sceneEvent(s, i, at, p, v); }
    float sceneEventLength(uint8_t s, uint16_t i) const override { return in_.sceneEventLength(s, i); }
    bool sceneNote(uint8_t s, uint16_t i, uint32_t& t, uint32_t& l, uint8_t& p, uint8_t& v) const override
    { return in_.sceneNote(s, i, t, l, p, v); }
    int addSceneNote(uint8_t s, uint32_t t, uint8_t p, uint8_t v, uint32_t l) override { return in_.addSceneNote(s, t, p, v, l); }
    bool removeSceneNote(uint8_t s, uint16_t i) override { return in_.removeSceneNote(s, i); }
    bool setSceneNote(uint8_t s, uint16_t i, uint32_t t, uint8_t v, uint32_t l) override { return in_.setSceneNote(s, i, t, v, l); }
    bool doubleScene(uint8_t s) override { return in_.doubleScene(s); }
    bool halveScene(uint8_t s) override { return in_.halveScene(s); }
    void setErasing(bool v) override { in_.setErasing(v); }
    bool erasing() const override { return in_.erasing(); }
    void setNoteRepeat(NoteRepeat r) override { in_.setNoteRepeat(r); }
    NoteRepeat noteRepeat() const override { return in_.noteRepeat(); }
    uint8_t songLength() const override { return in_.songLength(); }
    bool songBlock(uint8_t i, uint8_t& s, uint8_t& r) const override { return in_.songBlock(i, s, r); }
    bool songInsert(uint8_t i, uint8_t s, uint8_t r) override { return in_.songInsert(i, s, r); }
    bool songRemove(uint8_t i) override { return in_.songRemove(i); }
    bool songSet(uint8_t i, uint8_t s, uint8_t r) override { return in_.songSet(i, s, r); }
    void setSongLoop(bool v) override { in_.setSongLoop(v); }
    bool songLoop() const override { return in_.songLoop(); }
    void songLocate(uint8_t i) override { in_.songLocate(i); }
    void setClickAudible(bool v) override { in_.setClickAudible(v); }
    void setClickBpm(float v) override { in_.setClickBpm(v); }
    float getClickBpm() const override { return in_.getClickBpm(); }
    void setClickLevel(float v) override { in_.setClickLevel(v); }
    float clickLevel() const override { return in_.clickLevel(); }
    void setClickDivision(uint8_t v) override { in_.setClickDivision(v); }
    uint8_t clickDivision() const override { return in_.clickDivision(); }
    void setClickSound(ClickSound v) override { in_.setClickSound(v); }
    ClickSound clickSound() const override { return in_.clickSound(); }

private:
    bool on() const { return b_.live(); }
    bool runs() const { return on() && b_.transport().patternRuns(); }

    PatternSequencer& in_;
    const BoardModel& b_;
    void playHits(const Transport& t);
    void release(uint32_t ticks, bool all);

    Sink     sink_ = nullptr;
    int      hitScene_ = -1;       ///< whose hits were played last; -1: standing
    uint32_t hitTick_ = 0;
    uint16_t held_ = 0;
    uint32_t left_[16] = {};       ///< ticks a held pad has to go

    uint32_t apartSince_ = 0;
    bool     apart_ = false;
};

} // namespace crosspad::live
