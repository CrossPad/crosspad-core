// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>

namespace crosspad {

/// A sample as a kit.json names it, unable to climb above where it starts (the
/// kit's folder, or the card's root for a leading '/'): the file may come from
/// anywhere. One with a ".." segment is rebuilt from what is left once each
/// ".." has taken the segment before it, if any, and joined with '/'. Both
/// '/' and '\\' separate here: which of them the system opening the path goes
/// by is not known, so the text as written is not safe to pass on. One without
/// ".." comes back byte for byte.
std::string sampleRefInKit(const std::string& ref);

} // namespace crosspad
