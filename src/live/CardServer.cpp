// SPDX-License-Identifier: GPL-3.0-or-later
#include "crosspad/live/CardServer.hpp"
#include "crosspad/platform/IFileSystem.hpp"
#include "crosspad/util/Crc32.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <new>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

namespace crosspad::live {
namespace {

void* memory(size_t n)
{
#ifdef ESP_PLATFORM
    return heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
#else
    return std::malloc(n);
#endif
}

constexpr size_t kPiece = kCardPayload - 4;      // of a file in a frame, behind its offset

} // namespace

bool CardServer::start()
{
    std::lock_guard<std::mutex> l(mutex_);
    if (!m_) {
        void* p = memory(sizeof(Memory));
        if (!p) return false;
        m_ = new (p) Memory;
        askAt_ = asks_ = noteAt_ = notes_ = at_ = 0;
        fill_ = send_ = 0;
        filling_ = lost_ = false;
        full_[0] = full_[1] = false;
    }
    if (!on()) {                         // of a computer before this one, and not let go of yet
        asks_ = notes_ = 0;
        ++came_;
    }
    on_.store(true);
    return true;
}

void CardServer::release()
{
    std::lock_guard<std::mutex> l(mutex_);
    if (on()) return;                    // start() came first
    std::free(m_);
    m_ = nullptr;
    asks_ = notes_ = 0;
}

void CardServer::note(CardChange change, const char* path, uint32_t size)
{
    if (!on() || std::strncmp(path, root_.c_str(), root_.size()) != 0) return;
    path += root_.size();
    if (!cardMirrored(path)) return;
    std::lock_guard<std::mutex> l(mutex_);
    if (!m_) return;
    // The same file again before it was told of: once is enough, but behind a folder's going.
    for (size_t i = notes_; i-- > 0 && change == CardChange::Written;) {
        Note& n = m_->note[(noteAt_ + i) % kNotes];
        if (n.change != CardChange::Written) break;
        if (std::strcmp(n.path, path) == 0) { n.size = size; return; }
    }
    if (notes_ == kNotes) { lost_ = true; notes_ = 0; return; }
    Note& n = m_->note[(noteAt_ + notes_++) % kNotes];
    n.change = change;
    n.size = size;
    std::strncpy(n.path, path, kCardPath);
    n.path[kCardPath] = 0;
}

void CardServer::onFrame(const uint8_t* d, size_t n)
{
    CardFrame f;
    if (!on() || !parseCard(d, n, f)) return;
    Ask a{f.message, f.id, 0, 0, {}};
    std::string path;
    // A path that is not one stays empty, and is answered all the same: refused. For List it is the whole card.
    if (f.message == CardMessage::Get) decodeGet(f.payload, f.size, a.offset, a.length, path);
    else decodePath(f.payload, f.size, path);
    std::strncpy(a.path, path.c_str(), kCardPath);
    std::lock_guard<std::mutex> l(mutex_);
    if (!m_ || (uint8_t)f.message > (uint8_t)CardMessage::Check) return;
    if (asks_ < kAsks) m_->ask[(askAt_ + asks_++) % kAsks] = a;   // more than that: the computer asks again
}

// ── The worker ──────────────────────────────────────────────────────────────

CardServer::Block* CardServer::fresh()
{
    for (;;) {
        if (!wanted()) return nullptr;
        if (!full_[fill_].load(std::memory_order_acquire)) break;
        wait_();                                 // it may stop(): nobody takes what is full
    }
    Block* b = &m_->block[fill_];
    if (!filling_) { b->data = false; b->size = 0; filling_ = true; }
    return b;
}

void CardServer::hand()
{
    if (!filling_) return;
    filling_ = false;
    full_[fill_].store(true, std::memory_order_release);
    fill_ ^= 1;
}

bool CardServer::put(CardMessage m, unsigned id, const uint8_t* payload, size_t n)
{
    Block* b = fresh();
    if (b && b->size + 4 + n > kBlock) { hand(); b = fresh(); }
    if (!b) return false;
    uint8_t* p = b->bytes + b->size;
    p[0] = (uint8_t)m; p[1] = (uint8_t)id; p[2] = (uint8_t)(id >> 8); p[3] = (uint8_t)n;
    std::memcpy(p + 4, payload, n);
    b->size += 4 + n;
    return true;
}

void CardServer::done(unsigned id, const CardDone& d)
{
    uint8_t p[kCardPayload];
    if (put(CardMessage::Done, id, p, encode(p, d))) hand();
}

void CardServer::list(const Ask& a)
{
    IFileSystem& fs = getFileSystem();
    CardDone all;
    /* Folders still to be listed, the last one first: a stack of names, so that
     * a card of thousands of files costs no more than this. */
    size_t top = 0;
    auto push = [&](const std::string& p) {
        if (top + p.size() + 1 > kFolders) { all.status = CardStatus::Failed; return; }
        std::memcpy(m_->folders + top, p.c_str(), p.size() + 1);
        top += p.size() + 1;
    };
    if (a.path[0]) push(a.path);
    else { push("/SONGS"); push("/crosspad"); }
    uint8_t page[kCardPayload];
    size_t used = 0;
    auto flush = [&] {
        if (used) put(CardMessage::Entries, a.id, page, used);
        used = 0;
    };
    FileStat help;
    if (!a.path[0] && !help_.empty() && fs.stat(help_.c_str(), &help) == FsStat::Found) {
        const char* name = std::strrchr(kCardHelp, '/') + 1;
        encodeEntry(page, used, sizeof page, {true, std::string(kCardHelp, name - 1), 0, 0});
        encodeEntry(page, used, sizeof page, {false, name, (uint32_t)help.size, (uint32_t)help.modified});
        flush();
        ++all.size;
    }
    while (top && wanted()) {
        size_t from = --top;
        while (from && m_->folders[from - 1]) --from;
        const std::string folder(m_->folders + from);
        top = from;
        FileStat dir;
        const FsStat is = fs.stat((root_ + folder).c_str(), &dir);
        if (is == FsStat::Failed) all.status = CardStatus::Failed;   // a card pulled out is not an empty one
        if (is != FsStat::Found || !dir.isDir) continue;
        const CardEntry head{true, folder, 0, 0};
        if (!encodeEntry(page, used, sizeof page, head)) { flush(); encodeEntry(page, used, sizeof page, head); }
        const bool whole = fs.forEach(root_ + folder, [&](const char* name, bool isDir) {
            const std::string path = folder + "/" + name;
            if (!cardMirrored(path)) return wanted();
            if (isDir) { push(path); return wanted(); }
            FileStat st;
            const FsStat f = fs.stat((root_ + path).c_str(), &st);
            if (f == FsStat::Failed) all.status = CardStatus::Failed;
            if (f != FsStat::Found || st.isDir) return wanted();
            const CardEntry e{false, name, (uint32_t)st.size, (uint32_t)st.modified};
            if (!encodeEntry(page, used, sizeof page, e)) {
                flush();                         // the folder's name once more, in a new frame
                if (!encodeEntry(page, used, sizeof page, head) || !encodeEntry(page, used, sizeof page, e)) {
                    flush();
                    return wanted();             // both do not fit in one frame: such a path is left out
                }
            }
            ++all.size;
            return wanted();
        });
        if (!whole) all.status = CardStatus::Failed;
        gets();
    }
    flush();
    done(a.id, all);
}

void CardServer::read(const Ask& a, bool send)
{
    IFileSystem& fs = getFileSystem();
    const std::string path = help_.empty() || std::strcmp(a.path, kCardHelp) != 0 ? root_ + a.path : help_;
    CardDone r;
    FileStat st;
    if (!a.path[0]) { r.status = CardStatus::Refused; done(a.id, r); return; }
    const int fd = fs.stat(path.c_str(), &st) == FsStat::Found && !st.isDir ? fs.openRead(path.c_str()) : -1;
    if (fd < 0) { r.status = CardStatus::Missing; done(a.id, r); return; }
    r.size = (uint32_t)st.size;
    r.modified = (uint32_t)st.modified;
    uint32_t left = send ? std::min(a.length, r.size > a.offset ? r.size - a.offset : 0) : r.size, at = send ? a.offset : 0;
    if (at && !fs.seek(fd, at)) r.status = CardStatus::Failed;
    while (left && r.status == CardStatus::Ok && wanted()) {
        hand();                                  // whole payloads before this: out with them
        Block* b = fresh();
        if (!b) break;
        /* Whole frames to a block. */
        const long got = fs.read(fd, b->bytes, std::min<size_t>(left, kBlock / kPiece * kPiece));
        if (got <= 0) { r.status = CardStatus::Failed; filling_ = false; break; }
        r.crc = crc32(r.crc, b->bytes, (size_t)got);
        left -= (uint32_t)got;
        if (send) {
            b->data = true; b->id = a.id; b->offset = at; b->size = (size_t)got;
            hand();
        } else {
            filling_ = false;
            wait_();                             // a long file: others want the card too
            gets();
        }
        at += (uint32_t)got;
    }
    fs.close(fd);
    done(a.id, r);
}

bool CardServer::take(Ask& a, bool getsOnly)
{
    std::lock_guard<std::mutex> l(mutex_);
    if (!m_) return false;
    /* Under one lock with the ask: one taken for a computer renew() has not heard of is not wanted(), and lost. */
    if (!getsOnly) renew();
    else if (heard_ != came_) return false;
    if (!asks_ || (getsOnly && m_->ask[askAt_].message != CardMessage::Get)) return false;
    a = m_->ask[askAt_];
    askAt_ = (askAt_ + 1) % kAsks;
    --asks_;
    return true;
}

/* A computer came after one that left: what was read for that one is not sent to this one. */
void CardServer::renew()
{
    if (heard_ == came_) return;
    heard_ = came_;
    fill_ = send_ = 0;
    at_ = 0;
    filling_ = false;
    full_[0] = full_[1] = false;
}

/* A list or a long file's CRC takes seconds: what the screen needs goes between. */
void CardServer::gets()
{
    Ask a;
    while (wanted() && take(a, true)) read(a, true);
}

bool CardServer::work()
{
    if (!on()) release();
    Ask a;
    if (!take(a, false)) return false;
    if (a.message == CardMessage::List) list(a);
    else read(a, a.message == CardMessage::Get);
    return true;
}

// ── The port ────────────────────────────────────────────────────────────────

size_t CardServer::next(uint8_t* out)
{
    if (!on()) return 0;
    std::lock_guard<std::mutex> l(mutex_);       // release() is the other one who takes it for m_
    if (!m_) return 0;
    uint8_t p[kCardPayload];
    if (lost_) {
        lost_ = false;
        return cardFrame(out, CardMessage::Changed, 0, p, encodeChange(p, CardChange::Lost, 0, ""));
    }
    if (notes_) {
        const Note& n = m_->note[noteAt_];
        const size_t size = encodeChange(p, n.change, n.size, n.path);
        noteAt_ = (noteAt_ + 1) % kNotes;
        --notes_;
        return cardFrame(out, CardMessage::Changed, 0, p, size);
    }
    if (heard_ != came_ || !full_[send_].load(std::memory_order_acquire)) return 0;
    const Block& b = m_->block[send_];
    size_t frame = 0;
    if (b.data) {
        const uint32_t offset = b.offset + (uint32_t)at_;
        const size_t n = std::min(kPiece, b.size - at_);
        for (int i = 0; i < 4; ++i) p[i] = (uint8_t)(offset >> (8 * i));
        std::memcpy(p + 4, b.bytes + at_, n);
        frame = cardFrame(out, CardMessage::Data, b.id, p, 4 + n);
        at_ += n;
    } else {
        const uint8_t* e = b.bytes + at_;
        frame = cardFrame(out, (CardMessage)e[0], e[1] | (unsigned)e[2] << 8, e + 4, e[3]);
        at_ += 4 + (size_t)e[3];
    }
    if (at_ >= b.size) {
        at_ = 0;
        full_[send_].store(false, std::memory_order_release);
        send_ ^= 1;
    }
    return frame;
}

} // namespace crosspad::live
