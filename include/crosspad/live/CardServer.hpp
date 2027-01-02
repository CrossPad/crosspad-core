// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/**
 * @file CardServer.hpp
 * @brief The CrossPad's side of the card channel (CardWire.hpp): answers a
 *        computer's questions about the card and tells it what was written.
 *
 * Three tasks meet here. The one that hears MIDI calls onFrame(); a worker of
 * low priority calls work(), which alone touches the card; the one that owns
 * the port calls next() for as long as it has room. written() and removed()
 * come from wherever a file is closed.
 *
 * Its memory, about 62 kB (PSRAM where there is one), is there only between
 * start() and stop().
 */

#include "crosspad/live/CardWire.hpp"

#include <atomic>
#include <mutex>

namespace crosspad::live {

class CardServer {
public:
    /// @p root the card's mount point. @p wait gives the other tasks a moment, on the worker's:
    /// it is called for as long as next() has not sent what was read, so it is where the
    /// platform calls stop() once no computer follows. Nothing else ends that wait.
    /// @p help the file given as kCardHelp; "" none.
    CardServer(const char* root, void (*wait)(), const char* help = "") : root_(root), help_(help), wait_(wait) {}
    ~CardServer() { stop(); release(); }
    CardServer(const CardServer&) = delete;
    CardServer& operator=(const CardServer&) = delete;

    /// A computer follows / none does any more. Any task; stop() waits for nothing: the worker
    /// lets go of the memory in its next work().
    bool start();
    void stop() { on_.store(false); }
    bool on() const { return on_.load(); }

    /// A frame of the channel from the computer. Any task but the worker's.
    void onFrame(const uint8_t* d, size_t n);

    /// The worker's step: a folder listed, 16 kB read. False when there is nothing to do.
    bool work();

    /// The port's task: the next frame into @p out (kCardFrame bytes); its length, 0 for none.
    size_t next(uint8_t* out);

    /// @p path with the mount point. Any task, quick, and nothing while no computer follows.
    void written(const char* path, uint32_t size) { note(CardChange::Written, path, size); }
    void removed(const char* path) { note(CardChange::Removed, path, 0); }
    /// A folder came by its name at once, with what is in it.
    void folderCame(const char* path) { note(CardChange::Folder, path, 0); }

    static constexpr size_t kBlock = 16384;

private:
    struct Ask { CardMessage message; unsigned id; uint32_t offset, length; char path[kCardPath + 1]; };
    struct Note { CardChange change; uint32_t size; char path[kCardPath + 1]; };
    /// What the worker hands to next(): a piece of a file, or whole payloads (a message, a length, the bytes).
    struct Block {
        bool     data;
        unsigned id;
        uint32_t offset;
        size_t   size;
        uint8_t  bytes[kBlock];
    };
    static constexpr size_t kAsks = 8, kNotes = 64, kFolders = 16384;
    struct Memory {
        Block block[2];
        Ask   ask[kAsks];
        Note  note[kNotes];
        char  folders[kFolders];       ///< still to be listed, one behind another
    };

    void note(CardChange change, const char* path, uint32_t size);
    void release();                    ///< the memory, unless a computer follows (again)
    void renew();                      ///< the worker's, between two asks, mutex_ held: the blocks, empty for a computer that came
    /// The worker's: the computer it works for still follows.
    bool wanted() const { return on() && heard_ == came_.load(); }
    Block* fresh();                    ///< the next block to fill; waits for next() to have sent it. Null: not wanted()
    void hand();                       ///< ... and it is full
    bool put(CardMessage m, unsigned id, const uint8_t* payload, size_t n);
    void done(unsigned id, const CardDone& d);
    bool take(Ask& a, bool getsOnly);
    void gets();
    void list(const Ask& a);
    void read(const Ask& a, bool send);

    const std::string root_, help_;
    void (*const wait_)();
    std::atomic<bool> on_{false};
    std::atomic<unsigned> came_{0};    ///< computers so far
    unsigned heard_ = 0;               ///< ... and the one the blocks are for; the worker writes it, under mutex_
    std::mutex mutex_;                 ///< the asks, the notes, and m_ coming and going
    Memory* m_ = nullptr;
    size_t askAt_ = 0, asks_ = 0, noteAt_ = 0, notes_ = 0;
    bool   lost_ = false;
    std::atomic<bool> full_[2];
    int    fill_ = 0;                  ///< the worker's
    bool   filling_ = false;
    int    send_ = 0;                  ///< next()'s
    size_t at_ = 0;
};

} // namespace crosspad::live
