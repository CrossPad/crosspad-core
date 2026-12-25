// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/**
 * @file LiveState.hpp
 * @brief What a CrossPad says about itself to the computer that shows it.
 *
 * A computer following a CrossPad replays its inputs; what no input decides --
 * where the song is, what the pads' LEDs show, how far a freeze has got --
 * comes as **sections**. A section is a whole value, never a difference, so the
 * newest one is always enough. Both sides compile this file: the layouts below
 * are the wire format (platform-idf docs/subsystems/twin-protocol.md).
 *
 *   F0 7D 1F 0C <section> <seq: 2 x 7 bit> <tick: 4 x 7 bit> <packed> F7
 *
 * `seq` counts the frames of a session (modulo 2^14): one missing, and the
 * computer asks for every section again. `packed` is 8-bit bytes in 7-bit
 * groups, a byte of high bits and then up to seven low ones; the first is the
 * section's own version. Numbers are little endian. A reader takes the fields
 * it knows and ignores what a newer writer put after them.
 */

#include <cstddef>
#include <cstdint>
#include <string>

namespace crosspad::live {

enum class Section : uint8_t { Transport = 1, Song, Kit, Work, Leds, Meters, Device, Place, Sockets, Apps };
constexpr uint8_t kSections = 10;

constexpr uint8_t kStateSub = 0x0C;          ///< F0 7D 1F <sub>
constexpr size_t  kHead = 11;                ///< F0 .. the tick
constexpr size_t  kMaxPayload = 240;         ///< of a section, unpacked
constexpr size_t  kMaxFrame = kHead + kMaxPayload + (kMaxPayload + 6) / 7 + 1;
constexpr size_t  kMaxText = 96;             ///< a name or a path; longer ones are cut
constexpr unsigned kSeqSpan = 1u << 14;

/// The pattern sequencer and the song engine, as they stand.
struct Transport {
    /* the pattern */
    uint8_t  seqMode = 0;          ///< SequencerMode
    uint8_t  seqState = 0;         ///< SequencerState
    uint8_t  scene = 0;
    uint8_t  pendingScene = 0;
    uint8_t  sceneBars = 1;        ///< of @c scene
    uint8_t  countInLeft = 0;
    bool     songMode = false;     ///< the pattern's own row of blocks
    uint8_t  songPos = 0;
    uint8_t  songPass = 0;
    bool     click = false;
    float    bpm = 0.0f;           ///< of the clock everything runs on
    float    progress = 0.0f;      ///< 0..1 through the scene
    /* the song */
    bool     playing = false;
    uint8_t  songCountIn = 0;
    uint8_t  take = 0;             ///< SyncTake
    bool     punchable = false;
    float    songBpm = 0.0f;
    double   bars = 0.0;
    uint32_t loopFrom = 0;         ///< bars; loopTo <= loopFrom: it runs to its end
    uint32_t loopTo = 0;
    /* its sequences (ISongEngine::SeqState) */
    uint8_t  seqsMode = 0;
    int8_t   slot = -1;
    int8_t   queued = -1;
    int16_t  entry = -1;
    uint8_t  pass = 0;
    float    frac = 0.0f;
    float    seqBars = 0.0f;
    float    songBars = 0.0f;

    bool patternRuns() const { return seqState >= 3; }   // PreBeat, Running
    bool running() const { return playing || patternRuns(); }
};

struct Song {
    std::string name;              ///< the project, or an element's ref; "" for none
    uint8_t     openState = 0;     ///< SongOpState
    uint32_t    revision = 0;      ///< moves with every song opened
};

struct Kit {
    std::string path;              ///< "/crosspad/kits/<name>/kit.json"; "" for none
    std::string name;
    bool        loading = false;
    uint8_t     progress = 0;      ///< percent
    bool        edited = false;    ///< changed since it was saved
};

/// What runs in the background and what it came to.
struct Work {
    uint8_t  bounce = 0;           ///< BounceState: a bounce or a freeze
    uint8_t  bouncePct = 0;
    uint16_t pieces = 0, piecesDone = 0;
    uint8_t  freeze[8] = {};       ///< FreezeState a track
    uint8_t  edit = 0;             ///< SongOpState: rename, merge, export ...
    uint8_t  editPct = 0;
    uint8_t  tool = 0;             ///< ToolJob of the sample tools
    uint8_t  toolPct = 0;
    /* the recorder */
    bool     recording = false;
    bool     recWaiting = false;
    bool     recWithSong = false;
    uint32_t recFrames = 0;
    uint32_t recRate = 0;
    uint32_t recFromBar = 0;
    bool     previewing = false;
    uint32_t previewFrame = 0;
    std::string subject;           ///< the clip being made or the take's file, from the card's root
    std::string result;            ///< of the last finished tool job, or why something failed
};

struct Leds {
    uint8_t rgb[16][3] = {};       ///< as driven: the brightness is in them
};

/// As the bars on the CrossPad show them.
struct Meters {
    uint8_t  voices = 0, streaming = 0, limit = 0;
    bool     full = false;
    bool     unlimited = false;    ///< no ceiling: a simulator
    uint8_t  renderPct = 0;        ///< the transport bar's CPU
    uint32_t overruns = 0;
    int16_t  levelL = 0, levelR = 0;
    /* the status bar's columns, 0 while they are off */
    uint8_t  fps = 0, cpu0 = 0, cpu1 = 0, dspPct = 0;
    uint32_t sramFreeKb = 0, sramMinKb = 0, psramFreeKb = 0, psramBlockKb = 0;
};

struct Device {
    std::string kit;               ///< firmware kit id ("full", "reps")
    std::string version;
    std::string app;               ///< a kit that is one app; "" with a launcher
    std::string core, gui;         ///< the libraries' versions
    bool        topBar = true;
    uint8_t     usb = 0;           ///< UsbProfile
    bool        card = false;
    uint32_t    cardId = 0;        ///< the volume's serial number; 0 unknown
};

/// What its home screens and its MODE map offer: the registered names, by commas.
struct Apps {
    static constexpr size_t kMost = 230;
    std::string names;

    /// False when there is no room left; the names before it stay whole.
    bool add(const char* name);
    bool has(const char* name) const;
};

/// Which screen is in front and where in it: what a computer that did not see
/// how it was reached cannot tell. The bytes are the app's own.
struct Place {
    static constexpr size_t kMaxBytes = 170;
    std::string app;               ///< its name; "" on the home screen
    std::string under;             ///< the app a screen that is not in the launcher was opened for
    uint8_t     bar = 0;           ///< the page of the top bar
    uint8_t     size = 0;          ///< 0: the app says nothing
    uint8_t     bytes[kMaxBytes] = {};

    bool operator==(const Place& o) const;
    bool operator!=(const Place& o) const { return !(*this == o); }
};
/// The board's own jacks, speakers and microphones, as IOutputLevels, IInputGain and IInputPairs have
/// them: the simulator's are others.
struct Sockets {
    static constexpr size_t kOutputs = 4, kInputs = 4, kSources = 2, kPairs = 4, kCodecs = 2, kName = 11;
    struct Output {
        std::string name, bus;         ///< "Phones", and the mixer output it hears
        uint8_t level = 0;             ///< 0..100
        bool    muted = false;
    };
    struct Input {
        std::string channel;           ///< the mixer channel it feeds
        int8_t  gain = 0, min = 0, max = 0;    ///< in steps
        bool    connected = true;
        uint8_t source = 0, sources = 0;
        std::string sourceName[kSources]; ///< their names
    };
    uint8_t outputs = 0, inputs = 0, pairs = 0, pair = 0;
    float   stepDb = 1.0f, maxDb = 0.0f;
    Output  out[kOutputs];
    Input   in[kInputs];
    std::string pairName[kPairs];
    std::string onCodec[kCodecs];      ///< the input each converter hears
};
enum class UsbProfile : uint8_t { Unknown = 0, MidiSerial, MidiAudio };

/* Payloads: a section's version byte, then its fields. encode() returns the
 * length, never more than kMaxPayload; decode() is false, and leaves @p out
 * alone, for bytes that are not one -- cut off, or a number out of its range. */
size_t encode(const Transport& s, uint8_t* out);
size_t encode(const Song& s, uint8_t* out);
size_t encode(const Kit& s, uint8_t* out);
size_t encode(const Work& s, uint8_t* out);
size_t encode(const Leds& s, uint8_t* out);
size_t encode(const Meters& s, uint8_t* out);
size_t encode(const Device& s, uint8_t* out);
size_t encode(const Place& s, uint8_t* out);
size_t encode(const Sockets& s, uint8_t* out);
size_t encode(const Apps& s, uint8_t* out);
bool decode(const uint8_t* d, size_t n, Transport& out);
bool decode(const uint8_t* d, size_t n, Song& out);
bool decode(const uint8_t* d, size_t n, Kit& out);
bool decode(const uint8_t* d, size_t n, Work& out);
bool decode(const uint8_t* d, size_t n, Leds& out);
bool decode(const uint8_t* d, size_t n, Meters& out);
bool decode(const uint8_t* d, size_t n, Device& out);
bool decode(const uint8_t* d, size_t n, Place& out);
bool decode(const uint8_t* d, size_t n, Sockets& out);
bool decode(const uint8_t* d, size_t n, Apps& out);

/// The frame of a payload; its length, at most kMaxFrame.
size_t frame(uint8_t* out, Section section, unsigned seq, uint32_t tick, const uint8_t* payload, size_t n);

struct Parsed {
    Section  section;              ///< may be one this side does not know
    unsigned seq;
    uint32_t tick;                 ///< 28 bits of the board's lv_tick
    uint8_t  payload[kMaxPayload];
    size_t   size;
};
/// False for anything that is not a whole state frame.
bool parse(const uint8_t* d, size_t n, Parsed& out);

/// @p text cut to @p max bytes, never inside a UTF-8 character.
std::string clipped(const std::string& text, size_t max = kMaxText);

} // namespace crosspad::live
