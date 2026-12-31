// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "crosspad/platform/PosixFileSystem.hpp"
#include "fake_file_system.hpp"

#include <functional>
#include <mutex>
#include <set>
#include <string>

namespace test {

/// A card that fails at the step it is told, and renames as FatFs does: never
/// over a file. A step is one fopen, fclose of a file written, rename, remove or
/// stat under @p root. Linux only: the stdio calls are wrapped by the linker
/// (tests/CMakeLists.txt, test_SaveSteps.cpp).
class StepCard final : public crosspad::PosixFileSystem {
public:
    enum class Op : uint8_t { OpenRead, OpenWrite, Close, Rename, Remove, Stat };
    enum class Fails : uint8_t {
        Once,        ///< that step does nothing, the next ones work
        OnceDone,    ///< that step is done, and says it is not
        Out,         ///< the card is gone from that step on
        OutDone,     ///< that step is done and says it is not, and the card is gone
    };
    struct Verdict { bool done = true, ok = true; };

    explicit StepCard(std::string root);
    ~StepCard() override;
    StepCard(const StepCard&) = delete;
    StepCard& operator=(const StepCard&) = delete;

    /// From now on, the step @p at from here on fails so; @p goneIsMissing: what
    /// is asked of a card that is gone is not there (an unmounted path), else not
    /// known.
    void failAt(int at, Fails how, bool goneIsMissing);
    /// From now on every step @p when is true for fails, @p done or not.
    void failWhen(std::function<bool(Op, const std::string&)> when, bool done = false);
    void heal();
    int steps() const { return step_; }

    crosspad::FsStat stat(const char* path, crosspad::FileStat* out) override;

    /// The wrapped calls' side.
    static StepCard* active();
    bool mine(const char* path) const;
    Verdict step(Op op, const std::string& path);
    std::mutex m;
    std::set<FILE*> written;
    std::string pathOf(FILE* f);

private:
    std::string root_;
    int step_ = 0, at_ = -1;
    Fails how_ = Fails::Once;
    bool out_ = false, goneIsMissing_ = false, whenDone_ = false;
    std::function<bool(Op, const std::string&)> when_;
    UseFileSystem use_{*this};
};

} // namespace test
