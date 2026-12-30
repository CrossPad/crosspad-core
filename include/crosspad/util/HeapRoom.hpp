// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/**
 * @file HeapRoom.hpp
 * @brief Ask before a std::vector or std::string grows, where running out must
 *        end in a shorter list and not in a restart.
 *
 * The boards are built without C++ exceptions (their tables were 264 kB of
 * PSRAM), so an allocation inside a container that finds no memory restarts the
 * board and cannot be caught. Code that takes as much as a card holds asks
 * here first and stops in time.
 */

#include <cstddef>
#include <cstdlib>

namespace crosspad {

/// Kept free beside what is asked for: the small strings on the way, and what
/// another task takes between the question and the allocation.
constexpr std::size_t kHeapRoomSpare = 8 * 1024;

/// A test's answer in place of the heap's; nullptr = ask the heap.
inline bool (*&heapRoomForTest())(std::size_t)
{
    static bool (*answer)(std::size_t) = nullptr;
    return answer;
}

/// True when one block of @p bytes can be had now, with kHeapRoomSpare beside it.
inline bool heapHasRoom(std::size_t bytes)
{
    if (heapRoomForTest()) return heapRoomForTest()(bytes);
    // volatile: a compiler may drop a malloc() whose block is only freed, and call it a success.
    void* volatile block = std::malloc(bytes ? bytes : 1);
    void* volatile spare = block ? std::malloc(kHeapRoomSpare) : nullptr;
    const bool room = spare != nullptr;
    std::free(spare);
    std::free(block);
    return room;
}

} // namespace crosspad
