// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/**
 * @file ReadOnly.hpp
 * @brief This process shows a card it does not own.
 *
 * The computer that shows a CrossPad has a copy of its card. What a person
 * does on the CrossPad is replayed here and changes the same things in memory;
 * the CrossPad alone writes them down. With the card read-only the song engine
 * saves nothing and makes nothing in the background, the scenes and the kits
 * are not written, and a song that is not there is not made. Set once, before
 * the engines start.
 */
namespace crosspad::live {

void setCardReadOnly(bool on);
bool cardReadOnly();

} // namespace crosspad::live
