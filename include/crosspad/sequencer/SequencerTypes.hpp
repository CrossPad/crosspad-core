// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace crosspad {

/**
 * Sequencer operating mode.
 * Values match ML_MidiSeq's mode_e for zero-cost casting at the boundary.
 */
enum class SequencerMode : uint8_t {
    None        = 0,
    Playback    = 1,
    Record      = 2,
    Overdub     = 3,
    OverdubWait = 4
};

/**
 * Sequencer transport state.
 * Values match ML_MidiSeq's state_e for zero-cost casting at the boundary.
 */
enum class SequencerState : uint8_t {
    Idle        = 0,
    WaitForSync = 1,
    WaitNote    = 2,
    PreBeat     = 3,
    Running     = 4
};

/**
 * Note quantization grid.
 * Values match ML_MidiSeq quantization indices.
 */
/// The grid a recorded hit snaps to. The triplets are three and six to the
/// beat against the straight two, four and eight; their numbers are appended
/// rather than put in musical order, so a value read back from anywhere still
/// means what it meant when it was written.
enum class Quantization : uint8_t {
    Quarter          = 0,   // 1/4
    Eighth           = 1,   // 1/8
    Sixteenth        = 2,   // 1/16
    ThirtySecond     = 3,   // 1/32
    EighthTriplet    = 4,   // 1/8T  -- three to the beat
    SixteenthTriplet = 5,   // 1/16T -- six to the beat
    Off              = 127
};

/// Note repeat: a pad held plays again on every line of this grid (Off: a
/// hit is one hit). Lines to a beat: 1, 2, 3, 4, 6, 8, 12.
enum class NoteRepeat : uint8_t {
    Off, Quarter, Eighth, EighthTriplet, Sixteenth, SixteenthTriplet, ThirtySecond, ThirtySecondTriplet,
    Count
};

/// What the metronome sounds like: a sine tick (the one it always had), a
/// wood block, or a closed hat (a burst of noise).
enum class ClickSound : uint8_t { Click, Wood, Hat, Count };

/// Sequencer constants
struct SequencerLimits {
    static constexpr uint8_t MAX_SEQ_LENGTH = 16;
    /// SequencerController's own solo / sequence navigation (four slots).
    /// Not the scene count: that is the engine's (PatternSequencer has
    /// kNumSequences = 8), so never bound a scene index by this.
    static constexpr uint8_t MAX_SEQ_INDEX  = 3;
    static constexpr float   MIN_BPM        = 20.0f;
    static constexpr float   MAX_BPM        = 300.0f;
    static constexpr Quantization DEFAULT_QUANTIZATION = Quantization::Sixteenth;
    /// Ticks to the quarter note wherever a position crosses the engine as
    /// ticks (storage, the note editor). 96 divides a sixteenth (24), a
    /// thirty-second (12) and a triplet (32) exactly.
    static constexpr uint16_t PPQ = 96;
    /// No pad soloed (ISequencerEngine::soloPad()).
    static constexpr uint8_t NO_SOLO = 0xFF;
};

} // namespace crosspad
