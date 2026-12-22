// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/**
 * @file AppRegistry.hpp
 * @brief Portable application registry singleton
 *
 * Stores registered AppEntry descriptors. Pure C++ — no platform dependencies.
 * Platform-generated registration functions call registerApp() during startup.
 */

#include "crosspad/app/AppEntry.hpp"
#include <cstddef>

/// How many apps the registry holds. A platform with more room, or apps
/// installed beside the built-in ones, defines it for its whole build.
#ifndef CROSSPAD_MAX_APPS
#define CROSSPAD_MAX_APPS 24
#endif

namespace crosspad {

/**
 * @brief Singleton registry of all known applications
 *
 * Thread-safety note: every call that changes the registry comes from one thread,
 * the one that enumerates it (the UI thread once there is a launcher).
 */
class AppRegistry {
public:
    static AppRegistry& getInstance() {
        static AppRegistry instance;
        return instance;
    }

    /// Register an application entry
    void registerApp(const AppEntry& entry);

    /// Take the entry with this name out again, for a platform that installs
    /// and removes apps while it runs: false when there is none. The order of
    /// the others stays. Launchers built from the registry keep pointers into
    /// it: build them again afterwards.
    bool unregisterApp(const char* name);

    /// Get the raw array of registered apps
    const AppEntry* getApps() const { return apps; }

    /// Get the number of registered apps
    size_t getAppCount() const { return appCount; }

    /// Registrations that did not fit in the registry; such an app does not
    /// appear on the board. Zero when every app fits.
    size_t getDroppedCount() const { return dropped_; }

    /// Find an app by name (returns nullptr if not found)
    const AppEntry* findApp(const char* name) const;

    /// Get the app with highest priority (for auto-selection)
    const AppEntry* getSelectedApp() const;

    /// Print all registered apps to stdout
    void listAllApps() const;

private:
    AppRegistry() = default;

    /* Twenty-four, because sixteen was reached. The apps that ship are
     * sixteen on their own now, and the launcher registers its own entries
     * (Power OFF) after them -- which registerApp() dropped without a word,
     * so the board simply had no way to be turned off. An AppEntry is a
     * handful of pointers; eight more cost less than that bug did. */
    static constexpr size_t MAX_APPS = CROSSPAD_MAX_APPS;
    AppEntry apps[MAX_APPS];
    size_t appCount = 0;
    size_t dropped_ = 0;
};

} // namespace crosspad
