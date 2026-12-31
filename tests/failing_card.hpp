// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "crosspad/platform/PosixFileSystem.hpp"

#include <mutex>
#include <set>
#include <string>

#include <csignal>
#include <sys/resource.h>

namespace test {

/// The host's files, but a stat() of the paths named answers Failed: a card
/// error, or no memory for a long name. The files themselves are fine. Of a
/// path given to failRead() the header reads, and the sound after it does not.
class FailingCard final : public crosspad::PosixFileSystem {
public:
    void failStat(const std::string& path) { std::lock_guard<std::mutex> l(m_); failing_.insert(path); }
    void failRead(const std::string& path) { std::lock_guard<std::mutex> l(m_); unread_.insert(path); }
    void heal() { std::lock_guard<std::mutex> l(m_); failing_.clear(); unread_.clear(); }
    crosspad::FsStat stat(const char* path, crosspad::FileStat* out) override {
        {
            std::lock_guard<std::mutex> l(m_);
            if (failing_.count(path)) return crosspad::FsStat::Failed;
        }
        return PosixFileSystem::stat(path, out);
    }
    int openRead(const char* path) override {
        const int fd = PosixFileSystem::openRead(path);
        std::lock_guard<std::mutex> l(m_);
        if (fd >= 0 && unread_.count(path)) unreadFds_.insert(fd); else unreadFds_.erase(fd);
        return fd;
    }
    long read(int fd, void* dst, size_t n) override {
        {
            std::lock_guard<std::mutex> l(m_);
            if (n > 64 && unreadFds_.count(fd)) return -1;
        }
        return PosixFileSystem::read(fd, dst, n);
    }

private:
    std::mutex m_;
    std::set<std::string> failing_, unread_;
    std::set<int> unreadFds_;
};

/// No file grows past @p bytes while this lives: a card that fills up.
class FullCard {
public:
    explicit FullCard(rlim_t bytes) {
        ::getrlimit(RLIMIT_FSIZE, &was_);
        handler_ = std::signal(SIGXFSZ, SIG_IGN);
        rlimit now = was_;
        now.rlim_cur = bytes;
        ::setrlimit(RLIMIT_FSIZE, &now);
    }
    ~FullCard() {
        ::setrlimit(RLIMIT_FSIZE, &was_);
        std::signal(SIGXFSZ, handler_);
    }
    FullCard(const FullCard&) = delete;
    FullCard& operator=(const FullCard&) = delete;

private:
    rlimit was_{};
    void (*handler_)(int) = SIG_DFL;
};

} // namespace test
