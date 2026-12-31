// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

namespace crosspad {

/// What a file on the card may hold and still be its writer's own: a number for
/// each contents (fileMark()) the writer read there or may have put there.
/// Anything else came from somebody else -- another card with a song of the same
/// name, a computer -- and is not written over.
///
/// A save that failed does not say how far it came: the card can go after the
/// rename and before its answer. So a contents is known from before it is put
/// in place (mayHold()), and forgotten only when the file was read and held
/// another one (holds()).
class OwnFile {
public:
    /// Nothing of the writer's is there yet.
    void clear() { marks_.clear(); wasThere_ = foreign_ = false; }
    /// Read there, or written whole: it is that and no other.
    void holds(uint64_t mark) { marks_.assign(1, mark); wasThere_ = true; foreign_ = false; }
    /// About to be put there.
    void mayHold(uint64_t mark) { if (!knows(mark)) marks_.push_back(mark); }
    bool knows(uint64_t mark) const { return std::find(marks_.begin(), marks_.end(), mark) != marks_.end(); }
    /// The writer has seen its file there since clear(), not only tried to put one.
    bool wasThere() const { return wasThere_; }

    /// The last save found somebody else's file, and left it.
    bool foreign() const { return foreign_; }
    void setForeign(bool v) { foreign_ = v; }

private:
    std::vector<uint64_t> marks_;
    bool wasThere_ = false;
    bool foreign_ = false;
};

} // namespace crosspad
