// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "crosspad/song/AudioSong.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace crosspad {

/// How long the song is stopped with no pad played before Arrange calls
/// ISongEngine::idleBaking(true).
inline constexpr uint32_t kIdleBakeMs = 5000;

/// Where a bounce is.
enum class BounceState : uint8_t {
    Idle,       ///< nothing running; the last result stays readable
    Running,    ///< the scene is playing and being written
    Done,       ///< written and placed on its track
    Failed,     ///< see BounceStatus::error
};

/// Why the last requestOpen() did not open its song.
enum class SongOpenError : uint8_t {
    None,
    NotRead,        ///< the card or that song could not be read
    OpenNotSaved,   ///< the open song's last edits are not on the card; the same request again, with nothing
                    ///< edited since, goes on without them
};

/// Whether the open song's changes, its scenes' too, are on the card.
enum class SongSaveState : uint8_t {
    Saved,
    Waiting,        ///< written when its turn comes: a moment after the last change, or when the song stops
    Failing,        ///< the card did not take them: no card, a full one, an error. They are tried again
    OtherSong,      ///< the card holds another song under this name -- another card, or a computer wrote it --
                    ///< and it is left as it is. Written once this song is back; opening the name shows the card's
    ScenesNotRead,  ///< its scenes cannot be read yet: none are up, and what is played may not be kept
    ScenesWait,     ///< its own are on the card. Another song's are in memory only: this is not their card
    LastScenesUp,   ///< the last song's scenes are still up, and played into: the card does not take them, and
                    ///< no more songs' fit in memory
};

/// Where opening a project is.
enum class SongOpState : uint8_t {
    Idle,       ///< nothing asked for yet
    Busy,       ///< the platform is reading the card
    Ready,      ///< song() is the project asked for (new or loaded)
    Failed,     ///< the song on the card could not be read; it is never saved over
};

/// What the sequencer does when a song playing in sync starts it: play its
/// scene, or open a take -- so REC pressed with the song stopped starts both,
/// and the take lands on the song's bars.
enum class SyncTake : uint8_t { None, Record, Overdub };

/// A clip file in the open project, with its length on the song's grid.
struct ClipInfo {
    std::string file;
    uint16_t    bars = 1;
};

/// An element in the library (ISongEngine::elements()).
struct ElementInfo {
    std::string ref;                 ///< ".elements/E%08X", as SongClip::element holds it
    std::string title;               ///< AudioSong::title; empty until it is named
    uint16_t    bars = 0;            ///< its length, AudioSong::playEnd()
    std::vector<std::string> uses;   ///< the elements its own blocks play, each once
};

/// One user of an element (ISongEngine::usesOf()).
struct ElementUse {
    std::string user;                ///< a project's name, or the ref of an element whose own blocks play it
    bool song = false;               ///< @c user is a project, not an element
};

/// Who plays each element, by ref (ISongEngine::usesIndex()).
using ElementUses = std::map<std::string, std::vector<ElementUse>>;

/// An element to copy (ISongEngine::requestCopyElements()).
struct ElementFork {
    std::string ref;                 ///< the element copied
    std::string title;               ///< the copy's
    /// Once copied, the element goes back to its snapshot: the edit made in it
    /// is the copy's, and every other user keeps what it had.
    bool restore = false;
};

/// A bake of the open song (ISongEngine::requestBakeElement()).
struct ElementBake {
    std::string file;                ///< name inside the songs root's .bake/
    uint32_t    frames = 0;          ///< one pass, at the song's tempo
    uint16_t    bars = 0;
    bool        cached = false;      ///< found on the card, not written by this request
};

/// A clip's waveform, for drawing it: the loudest sample of each run of
/// @c hop frames, either channel, 0..255 of full scale. Empty when the file
/// is not a WAV the engine plays.
struct ClipPeaks {
    uint32_t hop = 0;
    std::shared_ptr<const std::vector<uint8_t>> values;
    /// The clip's file is not in the project's clips folder. A song keeps the
    /// name of what it plays, and a folder that has been through another
    /// computer comes back without some of it -- so this is ordinary, not an
    /// error, and a screen must be able to say which block has nothing behind
    /// it instead of drawing it as silence.
    bool missing = false;
};

/// An element block against its element as it is now, at the song's tempo
/// (ISongEngine::elementClipState()): it plays that element's bake, an older
/// one (the element cannot be baked from the card yet), an older one while the
/// new one is being made, or nothing -- its bake is not on the card.
enum class ElementClipState : uint8_t { Fresh, Stale, Baking, Missing };

/// The song around the element being edited (ISongEngine::requestContext()):
/// none asked for (or nothing of the element is heard in the song), being
/// baked, playing, or playing what could be baked -- or nothing, when the bake
/// failed or the song plays at another tempo than the stem was made at (a
/// tempo turned inside the element) -- with contextWhy() saying what is missing.
enum class ContextState : uint8_t { None, Baking, Ready, Incomplete };

/// One pass of the open element in the song (ISongEngine::requestContext()).
struct ContextRequest {
    /// The song's project name, then each element ref down to the open one.
    std::vector<std::string> chain;
    /// The pass in frames of the song: where it starts and how long it is,
    /// both within the song.
    uint32_t songFrame = 0, frames = 0;
    /// The element's frame songFrame sounds on: more than 0 when the pass
    /// begins before the song does.
    uint32_t focusFrame = 0;
};

/// A seq track's freeze (ISongEngine::freezeTrack()): none made, one that
/// plays in its place, one its notes, sound or tempo have moved past (the
/// track plays live until it is frozen again), or one being made now. An
/// armed track plays live whatever this says.
enum class FreezeState : uint8_t { None, Frozen, Stale, Freezing };

struct BounceStatus {
    BounceState state = BounceState::Idle;
    uint32_t    framesDone  = 0;
    uint32_t    framesTotal = 0;
    /// A freeze: the renders its plan needs, and those through so far --
    /// rendered, or found on the card from an earlier freeze (framesDone and
    /// framesTotal are then the render under way's).
    uint16_t    pieces     = 0;
    uint16_t    piecesDone = 0;
    std::string file;          ///< clip name inside the project's clips/
    std::string error;         ///< why it failed; with Done, a warning (tempo off the grid)
    /// How the card keeps up, after every piece and kept once the take ends or
    /// fails: pieces written (ISongEnginePlatform::writeIo), the average and
    /// longest time one took, and kB/s from the start of the first piece --
    /// the pads bus makes 176 kB/s at 44.1 kHz, so a drain under that
    /// overflows the ring. While the card keeps up the drain is the bus's own
    /// rate; what the card could take is 4096000 / chunkAvgUs kB/s.
    uint32_t    chunks     = 0;
    uint32_t    chunkAvgUs = 0;
    uint32_t    chunkMaxUs = 0;
    uint32_t    drainKBps  = 0;
};

/// The audio song side of the platform: projects on the card, bouncing a
/// sequencer scene into one of them, and playing the four tracks back.
///
/// Apps reach it through PlatformServices::songEngine and never see how the
/// platform streams or records -- card and task work only a platform can do.
///
/// Nothing here waits for the card. Every call that needs it is a request
/// that returns at once; the result shows up in openState(), projects(),
/// clips() and listGeneration(), which an app polls from its UI timer. A card
/// busy with a kit load or a bounce would otherwise freeze the UI thread that
/// asked.
///
/// The song model itself (AudioSong) is portable data: edit song() holding
/// songMutex() -- a finished bounce adds its block from the platform's own
/// thread -- then commit() hands the arrangement to playback and queues the
/// save.
class ISongEngine {
public:
    virtual ~ISongEngine() = default;

    // ── Projects ──────────────────────────────────────────────────────────
    /// Refresh projects(). False when the request could not be queued.
    virtual bool requestProjects() = 0;
    /// Project names on the card, sorted, as of the last finished refresh.
    virtual std::vector<std::string> projects() = 0;
    /// Open @p name, creating it when it does not exist. The open project is
    /// remembered across boots.
    virtual bool requestOpen(const std::string& name) = 0;
    /// Ready again with the song that was open when the one asked for did not
    /// open: openError() says so. Failed only with none open.
    virtual SongOpState openState() const = 0;
    virtual SongOpenError openError() const { return SongOpenError::None; }
    /// For a screen to say when what the player did is not on the card.
    virtual SongSaveState saveState() const { return SongSaveState::Saved; }
    /// SongScenes': how writing the scenes goes, for saveState().
    virtual void setScenesSaveState(SongSaveState s) { (void)s; }
    /// The song opened as @p generation (openGeneration()) was deleted.
    virtual bool songDeleted(uint32_t generation) const { (void)generation; return false; }
    /// Open the element at @p ref (".elements/E%08X") as the song, creating its
    /// folder when missing. Not remembered as the project to open at boot: a
    /// restart inside an element opens the song it was reached from.
    virtual bool requestOpenElement(const std::string& ref) { (void)ref; return false; }
    /// Refresh elements(); listGeneration() moves when done.
    virtual bool requestElements() { return false; }
    /// Every element in the library: its title, its length (playEnd) and the
    /// element refs its own blocks use (for the cycle check), sorted by ref.
    virtual std::vector<ElementInfo> elements() { return {}; }
    /// Mix the open song down to its bake in the cache: every track that is
    /// heard, seq tracks from their freeze (armed or not), [0, playEnd). An
    /// edit: editState()/editProgress(); Failed with editReport() naming why
    /// when a seq track is not frozen or a stretched block is not fitted yet.
    /// A bake already in the cache is found, not written (ElementBake::cached).
    /// Keyed as the song above resolves it (ElementResolver): at the song's
    /// effective tempo, an element block by its element's bake as it is now
    /// when that is on the card -- and then mixed from it too.
    virtual bool requestBakeElement() { return false; }
    /// The last bake request's result; empty after one that failed.
    virtual ElementBake bakeResult() { return {}; }
    /// Make a new element of [@p fromBar, @p toBar) of the open song: every
    /// track's blocks there (AudioSong::copyRange, counted from bar 0), the
    /// tracks' settings (kind, source, scene, seqBlocks, stretch, the second
    /// kit, volume, pan, mute, solo), the song's kit and instrument (a
    /// song-relative instrument copied with its pitch/ folder), the
    /// recordings copied into its clips/, seq blocks that played their scene
    /// given its notes first (AudioSong::adoptSceneNotes), its length the
    /// region's, its tempo the song's, no freezes (leaving it freezes again).
    /// The open song is not changed. An edit: editState()/editProgress();
    /// Failed with editReport() naming why, the partial folder removed.
    /// elementMade() names the new element when it is Ready.
    virtual bool requestElementFromRegion(uint32_t fromBar, uint32_t toBar) { (void)fromBar; (void)toBar; return false; }
    /// Copy the project @p name into the library as a new element, its title
    /// the project's name, its clips and all (not its freezes or fitted
    /// copies). An edit, as requestElementFromRegion().
    /// @p openElements are the refs on Arrange's breadcrumb: a song that holds
    /// one of them, or an element that does, is refused before anything is
    /// copied ("an element cannot hold itself").
    virtual bool requestElementFromSong(const std::string& name, const std::vector<std::string>& openElements = {})
    { (void)name; (void)openElements; return false; }
    /// Take the element @p ref made by one of these off the card again (the
    /// job that asked for it failed). An edit; Failed when it is the open song.
    virtual bool requestElementDiscard(const std::string& ref) { (void)ref; return false; }
    /// The ref (".elements/E%08X") the last requestElementFrom...() made;
    /// empty after one that failed.
    virtual std::string elementMade() { return {}; }
    /// Read every project's song.json and every element's, on the worker (a
    /// yield per file), for usesOf(); listGeneration() moves when done. The
    /// open song or element is counted as it is in memory. A card with no
    /// other copy of the library is all there is to count: the counts are this
    /// card's.
    virtual bool requestUses() { return false; }
    /// Who plays the element @p ref in their own blocks, as of the last
    /// requestUses(): projects first, each by name, then elements by ref.
    virtual std::vector<ElementUse> usesOf(const std::string& ref) { (void)ref; return {}; }
    /// Keep the element @p ref's song.json and sequences.json as they are on
    /// the card, as song.orig.json and sequences.orig.json in its folder --
    /// the element before an edit that others share. None is overwritten: one
    /// already there is the original, and stays. An element with no song.json
    /// yet has nothing to keep. An edit.
    virtual bool requestSnapshot(const std::string& ref) { (void)ref; return false; }
    /// Work out element_edit_hash() of the open song or element, with its
    /// project's sequences.json as the card holds it. An edit; editHash() has
    /// it when editState() is Ready.
    virtual bool requestEditHash() { return false; }
    virtual uint64_t editHash() { return 0; }
    /// The snapshot back over the element's song.json and sequences.json, then
    /// removed. Refused while a song plays (the card is the streamer's) and, by
    /// failing, for the element that is open or one with no snapshot. An edit.
    virtual bool requestRestore(const std::string& ref) { (void)ref; return false; }
    /// The snapshot of @p ref taken off the card; none is no failure. An edit.
    virtual bool requestDropSnapshot(const std::string& ref) { (void)ref; return false; }
    /// A snapshot of @p ref is on the card, as of the last requestElements()
    /// and the last snapshot, restore or drop that finished -- not read now. A
    /// list takes off a snapshot that is byte for byte the element it was
    /// kept of (an edit undone, a drop that never ran) and does not report it.
    virtual bool snapshotPending(const std::string& ref) { (void)ref; return false; }
    /// A requestUses() is not answered yet: the last scan began before it was
    /// made, so usesOf() may miss what the card held when it was asked.
    virtual bool usesPending() const { return false; }
    /// usesOf() for every element the last requestUses() found played.
    virtual ElementUses usesIndex() { return {}; }
    /// No scene edit waits to be written, of the open song or of one left while
    /// the card did not take it: their sequences.json are what their scenes are.
    virtual bool scenesSaved() const { return true; }
    /// Copy each of @p forks to a new element of the library, under its title:
    /// its folder less its snapshot and what is made again from it as it is
    /// used (fitted copies, waveforms); its freezes go with it, as valid in the
    /// copy as in the element (their keys name what is played). Then re-point every
    /// element block of each copy and of each of @p rewrites (elements heard
    /// only in the song the copies are for) whose element is in @p copied (an
    /// element and the copy already made of it) or among @p forks, to the copy;
    /// then put each fork marked to restore back to its snapshot. An edit, Failed
    /// with editReport() saying why and nothing changed: copies made are taken
    /// off the card, elements re-pointed are written back. elementsCopied()
    /// names the copies when it is Ready. Refused with more than one fork
    /// marked to restore: a second failing after the first could not be undone.
    virtual bool requestCopyElements(const std::vector<ElementFork>& forks, const std::vector<std::string>& rewrites,
                                     const std::map<std::string, std::string>& copied)
    { (void)forks; (void)rewrites; (void)copied; return false; }
    /// Each element the last requestCopyElements() copied, with its copy's ref.
    virtual std::map<std::string, std::string> elementsCopied() { return {}; }
    /// Take the element @p ref off the card, its folder and all. An edit, with a
    /// fresh reading of who uses it: Failed while anything does, editReport()
    /// saying how many and naming them (a project by its name, an element by its
    /// title), and for the element that is open. Failed once, naming it, when a
    /// song cannot be read and so may use it: the same request again goes on.
    /// Refused while a song plays.
    virtual bool requestDeleteElement(const std::string& ref) { (void)ref; return false; }
    /// What element block @p clip of @p track plays now against its element's
    /// current version at the song's tempo, as of the last relink pass -- the
    /// pass runs after every open and every commit that moves an element block
    /// (or the tempo): a block whose element's bake is on the card is linked to
    /// it, one that can be mixed from files on the card is baked in the
    /// background -- the song playing or not, playback's reads first -- and one
    /// that cannot keeps playing the bake it has. Fresh for anything else, and
    /// before any pass.
    virtual ElementClipState elementClipState(uint8_t track, size_t clip) { (void)track; (void)clip; return ElementClipState::Fresh; }
    /// Why that block is Stale or Missing: the first thing its element lacks
    /// to be baked from the card (a seq track not frozen, ...); empty otherwise.
    virtual std::string elementClipWhy(uint8_t track, size_t clip) { (void)track; (void)clip; return {}; }
    /// The block is not Fresh for a reason of its element's own that a rebake mends
    /// (ResolvedElement::rebakes): the element entered and left bakes it.
    virtual bool elementClipRebakes(uint8_t track, size_t clip) { (void)track; (void)clip; return false; }
    /// How far the background bake under way is, 0..100.
    virtual uint8_t backgroundProgress() const { return 0; }
    /// A relink pass or a background bake is waiting or running.
    virtual bool backgroundBusy() const { return false; }
    /// The player is away -- the song stopped and no pad played for
    /// kIdleBakeMs -- as Arrange says. While it is, and the open song's own
    /// bakes are through, the background goes on to the other songs that play
    /// an element changed since: each one's blocks of it relinked in its
    /// song.json on the card, a bake mixed from the card first where one is
    /// missing. No song is opened for it and no kit loaded; false, or a play,
    /// stops it where it is, to go on the next time.
    virtual void idleBaking(bool allowed) { (void)allowed; }
    /// The song with every occurrence of the open element left silent, over
    /// one pass of it (@p r), baked into one stem and played under the element
    /// at unity -- no meter, no fader --, going round with it. The bake is
    /// mixed from files on the card (each level's recordings, seq freezes and
    /// other elements' bakes) and keyed by what they are with the element
    /// silent, the pass and the tempo, so editing the element never changes it
    /// and one asked for again is found in the cache. An empty chain drops it;
    /// a chain with no frames is an element not heard in the song (None, and
    /// contextWhy() says so). False when @p r's last level is not the open song.
    virtual bool requestContext(const ContextRequest& r) { (void)r; return false; }
    /// On: the stem is not heard, nor read from the card (Arrange's SOLO).
    virtual void contextSolo(bool on) { (void)on; }
    virtual ContextState contextState() const { return ContextState::None; }
    /// What the stem lacks (Incomplete) or why there is none (None); empty otherwise.
    virtual std::string contextWhy() { return {}; }
    /// The open project. Read or edit it holding songMutex().
    virtual AudioSong& song() = 0;
    virtual std::recursive_mutex& songMutex() = 0;
    /// Give playback the edited arrangement at once, and have it saved.
    virtual void commit() = 0;
    /// Refresh clips() from the open project's clips/ folder.
    virtual bool requestClips() = 0;
    /// The clips as of the last finished refresh, sorted by name.
    virtual std::vector<ClipInfo> clips() = 0;
    /// Moves on every finished projects or clips refresh.
    virtual uint32_t listGeneration() const = 0;
    /// Moves each time a song is opened, the same one reopened too: what was
    /// held for the song open until now (a playhead) is not this one's.
    virtual uint32_t openGeneration() const { return 0; }
    /// Files came into the open song from outside: a clip that had none is
    /// looked for again.
    virtual void clipsCame() {}
    /// Rename the open project's folder; editState() says how it went
    /// (Failed: the name is taken or not one a folder can have).
    virtual bool requestRename(const std::string& name) { (void)name; return false; }
    /// Delete the open project from the card -- its song and every clip in
    /// it -- and open another: the first left on the card, or a new "Song 1"
    /// when none is. Playback stops first. editState() says when it is done
    /// (Failed: no project open, no card, or a file the card would not let
    /// go of; whatever went stays gone).
    virtual bool requestDelete() { return false; }
    /// Set the open song's tempo. Blocks stay on their bars and each is
    /// resized to what its file lasts at the new tempo (no time-stretch: a
    /// clip keeps its speed). editState() says when it is done.
    virtual bool requestTempo(float bpm) { (void)bpm; return false; }
    /// One edit (rename, delete, tempo, merge, import, export) at a time: a
    /// request made while this is Busy is refused.
    virtual SongOpState editState() const { return SongOpState::Idle; }
    /// Mix the tracks in @p trackMask (bit t = track t; muted ones are left
    /// out) from @p fromBar up to @p toBar -- or further, to the end of the
    /// last block that starts inside -- into one new clip, at each track's
    /// volume. The clip lands on the lowest of those tracks at @p fromBar;
    /// the blocks it replaces go, and a block reaching into the range from
    /// before it is cut at @p fromBar. Blocks of that track left outside the
    /// range keep its volume and the clip is mixed relative to it; with none
    /// left the track goes to unity. Fails, and changes nothing, when a clip
    /// in it cannot be read. editState() says when it is done,
    /// editProgress() how far it is.
    virtual bool requestMerge(uint32_t trackMask, uint32_t fromBar, uint32_t toBar)
    {
        (void)trackMask; (void)fromBar; (void)toBar;
        return false;
    }
    virtual uint8_t editProgress() const { return 0; }
    /// Blocks of stretched tracks (SongTrack::stretch) whose copy fitted to
    /// the tempo is not made yet. They are made only while nothing plays;
    /// until then such a block plays as it was recorded.
    virtual uint32_t stretchWaiting() const { return 0; }
    /// How far the block being fitted now is, 0..100.
    virtual uint8_t stretchProgress() const { return 0; }
    /// Undo and redo of the arrangement. Every change the song takes is a
    /// step -- an edit committed, a merge, an import, a bounce, a new tempo --
    /// and a burst of them (a fader pulled, a block nudged) is one. Only the
    /// arrangement moves: the audio on the card stays, so a block undone back
    /// finds its file. A new project starts with none. False with nothing to
    /// go back (or forward) to, or while a job that writes the song runs.
    virtual bool undo() { return false; }
    virtual bool redo() { return false; }
    virtual uint32_t undoSteps() const { return 0; }
    virtual uint32_t redoSteps() const { return 0; }
    /// Track @p track's level as it is heard, 0..1 a side, for a stereo
    /// meter: an audio track's peak (fader and mute applied) in the last few
    /// tens of ms the song has played, a seq track's the pads' since the last
    /// ask. 0 while stopped. Polled by a screen; nothing is computed for it.
    virtual void trackLevels(int track, float& left, float& right) { (void)track; left = right = 0.0f; }
    /// The song's own screen (Arrange) is up: a seq track's fader and pan are
    /// on its engine stopped too, so the pads sound as MIX shows the track.
    /// Down, the engines are as the Mixer has them while stopped. Mute and
    /// solo stay the song's: they silence its notes, never the fingers.
    virtual void setSongScreen(bool up) { (void)up; }
    /// What a voice meter counts of the song beside the engines: @p streams
    /// the tracks it plays from files (audio, and seq tracks on their
    /// freeze), @p sounding those heard now. Both 0 while stopped.
    virtual void ringVoices(uint8_t& sounding, uint8_t& streams) { sounding = streams = 0; }
    /// Write the open song as an Ableton Live 12 Set into its own folder --
    /// <name>.als beside song.json, and the "Ableton Project Info" folder
    /// that makes it a Live project, so the Set finds its clips in clips/
    /// where they are (crosspad/song/LiveSet.hpp). An .als already there,
    /// one Live saved over say, moves to Backup/ first. Playback stops.
    /// editState() says when it is done, editReport() what it wrote.
    virtual bool requestExportLiveSet() { return false; }
    /// Mix the open song down to <name>.wav in its own folder, beside the
    /// .als: every track that is heard (mute and solo as they are), at its
    /// fader and pan, from bar one to the song's end -- audio tracks' clips,
    /// elements' bakes and seq tracks' freezes, the armed track's too. Fails,
    /// naming them in editReport(), while a seq track that plays something
    /// has no current freeze, or when a clip cannot be read; a <name>.wav
    /// already there stays then. The song does not change. editState() says
    /// when it is done, editProgress() how far, editReport() what it wrote.
    virtual bool requestExportWav() { return false; }
    /// The last export, one line each: where the Set is and how many clips
    /// went in, then what was left out; with Failed, why.
    virtual std::vector<std::string> editReport() { return {}; }

    // ── Waveforms ─────────────────────────────────────────────────────────
    /// @p file's waveform, a clip of the open project. False until the
    /// platform has it: asking puts it in line, and it is read from the card
    /// while nothing plays (once -- it is kept beside the song after that).
    /// peaksGeneration() moves each time one arrives.
    virtual bool clipPeaks(const std::string& file, ClipPeaks& out) { (void)file; (void)out; return false; }
    virtual uint32_t peaksGeneration() const { return 0; }
    /// Frames a bar lasts at the open song's tempo: where a clip's frames
    /// fall on the bars it is drawn on.
    virtual uint32_t framesPerBar() { return 0; }
    /// Copy [start, end) of @p file -- a 16-bit WAV at the engine's rate, end
    /// 0 = to its end -- into the open project's clips/ and lay it on
    /// @p track at @p bar, after @p lead frames of silence, as many bars long
    /// as that lasts at the song's tempo. Blocks on the track that start
    /// inside it go, and one reaching in from before is cut at @p bar, as a
    /// merge does. editState() says when it is done, editProgress() how far.
    virtual bool requestImport(const std::string& file, uint32_t start, uint32_t end,
                               uint8_t track, uint32_t bar, uint32_t lead)
    {
        (void)file; (void)start; (void)end; (void)track; (void)bar; (void)lead;
        return false;
    }

    // ── Bounce ────────────────────────────────────────────────────────────
    /// Play @p scene of the sequencer once, from its first bar, and write the
    /// pads to a clip in the open project, placed after the last block of
    /// @p track. Poll bounceStatus().
    virtual bool bounceScene(uint8_t scene, uint8_t track) = 0;
    /// Arrange's BOUNCE: the seq track @p track as it plays, into one clip on
    /// that same track -- a track cut into blocks from its first block's bar
    /// to its last one's end, one playing its scene everywhere over the whole
    /// song (playEndBars()). The caller turns the track into audio once it is
    /// Done. False for a track whose engine is not playing it
    /// (AudioSong::liveRoute()), as freezeTrack().
    virtual bool bounceSeqTrack(uint8_t track) { (void)track; return false; }
    /// Freeze the seq track @p track: what it plays, its engine's channel
    /// alone, into one clip the song plays in its place while the track is
    /// not armed and its notes, sound and tempo are what they were
    /// (SongTrack::freeze). The track keeps its notes and stays a seq track.
    /// A bounce, but one that gives way: PLAY, REC, DUB, opening a song, an
    /// edit or a bounce cancel it (the track plays live) and go ahead. Poll
    /// bounceStatus() and freezeState(). False for a kit track that is not
    /// the live one (AudioSong::liveKit): the kits' engine would render
    /// another track's kit.
    virtual bool freezeTrack(uint8_t track) { (void)track; return false; }
    /// Freeze seq track @p track while the song plays: the next pass of the
    /// loop region, recorded from its engine as it is heard -- nothing stops,
    /// nothing goes quiet -- and installed as its freeze (SongTrack::freeze,
    /// one block over the region) once the pass is on the card. The track
    /// stays armed and live; moving ARM or the kits' engine off it afterwards
    /// plays the freeze. Fingers on its engine during the pass are in the
    /// take. Stopping the song, PLAY, a take or an open cancel it. Poll
    /// bounceStatus() and freezeState(). Recorded at unity: the track's fader,
    /// which its engine plays at, is taken back out (the freeze plays under it
    /// again); its pan is not. False unless the song plays a loop region, the
    /// track is heard and its engine plays it (AudioSong::liveRoute()), and
    /// no bounce or freeze runs.
    virtual bool freezeTrackLive(uint8_t track) { (void)track; return false; }
    /// What @p track plays as now (FreezeState).
    virtual FreezeState freezeState(uint8_t track) { (void)track; return FreezeState::None; }
    virtual BounceStatus bounceStatus() = 0;
    virtual void cancelBounce() = 0;

    // ── Live clips (the clip launcher) ────────────────────────────────────
    /// One track of the launcher as it stands. @c file loops now; @c pending
    /// was launched and starts on the next quant line, which is why both are
    /// shown: a lit cell and a blinking one.
    struct LiveTrack {
        std::string file;            ///< clip looping now; empty = silent
        std::string pending;         ///< launched, waiting for the line
        uint16_t    bars = 0;        ///< the loop, on the song's grid
        uint32_t    loopFrames = 0;
        uint32_t    phase = 0;       ///< frames into the loop
        bool        stopping = false;///< a stop is waiting for the line
    };

    /// The launcher's whole state, read from a UI timer.
    struct LiveState {
        bool      on = false;                   ///< the live transport runs
        LiveTrack tracks[AudioSong::kTracks];
        double    bars = 0.0;                   ///< where the grid is
        uint8_t   quantBars = 1;
        uint32_t  framesPerBar = 0;
    };

    /// Start the live transport: a free-running bar grid at the open song's
    /// tempo, with nothing playing until a clip is launched. The arrangement
    /// is not touched -- live and the timeline are two ways of playing one
    /// project, never both at once.
    virtual bool liveStart() { return false; }
    /// Launch @p file (a clip of the open project, @p bars long on the grid)
    /// on @p track, from the next quant line on, looping until something
    /// replaces it. Launches made between two lines all take effect on the
    /// same sample, which is what makes a row land together. Starts the live
    /// transport when it is not running.
    virtual bool liveLaunch(uint8_t track, const std::string& file, uint16_t bars)
    {
        (void)track; (void)file; (void)bars;
        return false;
    }
    /// Stop @p track on the next line; kTracks or more: every track. The
    /// transport keeps running, so the grid stays where it is.
    virtual bool liveStop(uint8_t track) { (void)track; return false; }
    /// Bars a launch waits for: 1, 2 or 4 (0 is taken as 1).
    virtual void liveQuant(uint8_t bars) { (void)bars; }
    /// False on a platform with no live transport.
    virtual bool liveState(LiveState& out) { (void)out; return false; }

    // ── Sequences (AudioSong::seqs): live and song mode ───────────────────
    /// Where the sequences' playback is, read from a UI timer.
    struct SeqState {
        bool     playing = false;
        uint8_t  mode = 0;            ///< 0 the timeline (Arrange), 1 live, 2 song
        int8_t   slot = -1;           ///< the sequence sounding now; -1 none (or a cleared entry)
        int8_t   queued = -1;         ///< launched, waiting for its line
        int16_t  entry = -1;          ///< song mode: the entry playing
        uint8_t  pass = 0;            ///< song mode: the entry's repeat playing, from 0
        float    frac = 0.0f;         ///< 0..1 into the pass
        double   seqBars = 0.0;       ///< bars into the sequence
        double   songBars = 0.0;      ///< bars since the mode began (song mode: into the song)
    };
    /// Live mode: launch sequence @p slot. Stopped, it starts at once from
    /// its bar 1; playing, it takes over on its own launch line
    /// (SongSeq::launch) and plays round, or as its THEN says. Pressed again
    /// while it waits for the line it is called off (seqCancel()).
    virtual bool seqLaunch(uint8_t slot) { (void)slot; return false; }
    /// Call off a launch still waiting for its line.
    virtual void seqCancel() {}
    /// Song mode: the song's order (AudioSong::order) from @p entry, each
    /// sequence its repeats, then stop. With no entries, sequence
    /// @p slotIfEmpty plays once.
    virtual bool seqPlaySong(int entry, int slotIfEmpty) { (void)entry; (void)slotIfEmpty; return false; }
    virtual bool seqState(SeqState& out) { (void)out; return false; }

    // ── Playback ──────────────────────────────────────────────────────────
    /// Requests too: playing() turns true once the platform has the clips open.
    /// Bars the song plays (and loops) over: AudioSong::playEnd(), and at
    /// least one pass of a seq track's scene -- a song that is only a seq
    /// track is that long, not empty.
    virtual uint32_t playEndBars() {
        std::lock_guard<std::recursive_mutex> l(songMutex());
        return song().playEnd();
    }
    virtual bool   play(uint32_t fromBar) = 0;

    /// play(), and with the song's syncSeq on the sequencer starts with it
    /// doing @p take. A platform without it plays the song alone.
    virtual bool   playWithTake(uint32_t fromBar, SyncTake take) { (void)take; return play(fromBar); }
    /// playWithTake() after @p beats of count-in at the song's tempo: the
    /// song -- and the sequencer with it, in sync -- starts on the sample
    /// after the last click. In sync the metronome counts; alone, the song
    /// plays the same clicks itself. A platform without it plays at once.
    virtual bool   playCountedIn(uint32_t fromBar, SyncTake take, uint8_t beats)
    {
        (void)beats;
        return playWithTake(fromBar, take);
    }
    /// Beats of count-in still to come, 0 once the song plays or when there
    /// is none: 4, 3, 2, 1 on screen.
    virtual uint8_t countInBeatsLeft() const { return 0; }
    virtual void   stop() = 0;
    virtual bool   playing() const = 0;
    /// Where playback is, in bars (fractional) from the song's start.
    virtual double positionBars() const = 0;
    /// Frames the playback running now has sounded: 0 while stopped, priming
    /// or waiting for the sequencer's clock. Lock-free, for a platform's
    /// render to ask every block -- the first block it is not 0 in is the
    /// block the song started in, which is what a take lines up with.
    virtual uint32_t framesPlayed() const { return 0; }
    /// Where playback is, in frames from the song's start: the next frame the
    /// render plays, round a loop as it goes. Lock-free, for a render that
    /// lines a take up with a song already playing (its next bar line).
    virtual uint32_t positionFrames() const { return 0; }
    /// While the song streams from the card: the frames its ring holds ahead
    /// of playback; UINT32_MAX while it does not. Lock-free, for a reader of
    /// the card that should give way before the ring runs dry.
    virtual uint32_t streamAheadFrames() const { return UINT32_MAX; }
    /// Blocks of silence played because the card fell behind, since play().
    virtual uint32_t underruns() const = 0;
    /// Clip opens the card refused since play(); each is a track gone quiet.
    virtual uint32_t openFailures() const = 0;

    // ── Takes onto the seq track (Arrange's REC and DUB) ──────────────────
    /// REC (SyncTake::Record) or DUB (Overdub) from @p fromBar, after
    /// @p beats of count-in: the song plays with the sequencer locked to it
    /// and every pad hit is kept where the song is, not in a scene. The take
    /// ends at stop() or seqPunch(None). A REC then puts what it ran over on
    /// the seq track as one block of its own notes -- from @p fromBar, in
    /// whole bars, the seq blocks under it gone; a DUB adds its notes to the
    /// blocks they fell under, and makes blocks where there were none. With
    /// LOOP on over a region the take goes round it from its start: a REC's
    /// first pass replaces the region and every pass after is dubbed in,
    /// heard on the next lap. Past its last block the song runs on for as
    /// long as the take does. The song's seq track takes it; with none one is
    /// made, playing the kit, on the lowest free track. False when there is
    /// no track for it, or the song is playing.
    virtual bool recordSeq(uint32_t fromBar, SyncTake take, uint8_t beats)
    {
        (void)fromBar; (void)take; (void)beats;
        return false;
    }
    /// While the song plays: punch a REC or DUB in from here, switch the
    /// take running to the other, or punch out (None) -- what was taken so
    /// far lands and the song plays on.
    virtual bool seqPunch(SyncTake take) { (void)take; return false; }
    /// The take onto the seq track running now, None without one.
    virtual SyncTake seqTake() const { return SyncTake::None; }
    /// A take can be punched in now: the song plays with the sequencer
    /// locked to it (it has a seq track, or SYNC is on).
    virtual bool seqPunchable() const { return false; }

    // ── The seq view of a block ───────────────────────────────────────────
    /// The seq view edits one block of a seq track at a time, in a scene of
    /// the sequencer -- the track's own: the block sounding on @p bar of
    /// @p track, its notes from their first bar for as long as they are,
    /// into scene @p scene. With no block there the scene is emptied, and the
    /// first notes put in it become a block on @p bar. Blocks of the track
    /// that played its scene are given its notes first, as a take does.
    /// False when the block's notes will not fit a scene (more bars or notes
    /// than one holds).
    virtual bool openSeqEdit(uint8_t track, uint32_t bar, uint8_t scene)
    {
        (void)track; (void)bar; (void)scene;
        return false;
    }
    /// What the seq view changed in the scene since, as the block's own
    /// notes: a new pattern on it (its copies keep theirs), its length
    /// following the scene's where it was as long. Cheap when nothing
    /// changed, so the seq view asks every refresh; a take still running in
    /// the scene is handed over once it closes.
    virtual void syncSeqEdit() {}
    /// The last changes handed over, and the scene is the seq view's again.
    virtual void closeSeqEdit() {}
    /// The bar the block being edited starts on; -1 with none open.
    virtual int32_t seqEditBar() const { return -1; }

    /// One line of the engine's own internals, for a host to read when the
    /// position advances and nothing is heard. Everything the outside can
    /// already see -- the clips on the card, song.json, the mixer channel --
    /// can be right while the worker still fills the ring with silence, and
    /// there is no other way to tell which of its gates closed. Empty by
    /// default; the string lives in the engine.
    virtual const char* debugLine() const { return ""; }
};

} // namespace crosspad
