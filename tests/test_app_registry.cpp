// SPDX-License-Identifier: GPL-3.0-or-later
#include <catch2/catch_test_macros.hpp>
#include "crosspad/app/AppRegistry.hpp"
#include <string>

using namespace crosspad;

static const AppEntry testEntry1 = { "CoreTestApp1", "", 10 };
static const AppEntry testEntry2 = { "CoreTestApp2", "", 20 };

void registerTestApps() {
    static bool registered = false;
    if (registered) return;
    auto& registry = AppRegistry::getInstance();
    registry.registerApp(testEntry1);
    registry.registerApp(testEntry2);
    registered = true;
}

TEST_CASE("AppRegistry: registered apps are found", "[app]") {
    registerTestApps();
    auto& registry = AppRegistry::getInstance();

    REQUIRE(registry.getAppCount() >= 2);

    auto* app1 = registry.findApp("CoreTestApp1");
    REQUIRE(app1 != nullptr);
    REQUIRE(std::string(app1->name) == "CoreTestApp1");
    REQUIRE(app1->priority == 10);

    auto* app2 = registry.findApp("CoreTestApp2");
    REQUIRE(app2 != nullptr);
    REQUIRE(app2->priority == 20);
}

TEST_CASE("AppRegistry: nonexistent app returns nullptr", "[app]") {
    auto& registry = AppRegistry::getInstance();
    REQUIRE(registry.findApp("NoSuchApp") == nullptr);
}

TEST_CASE("AppRegistry: getSelectedApp returns highest priority", "[app]") {
    registerTestApps();
    auto& registry = AppRegistry::getInstance();
    auto* selected = registry.getSelectedApp();
    // Should pick CoreTestApp2 (priority 20) over CoreTestApp1 (priority 10)
    REQUIRE(selected != nullptr);
    REQUIRE(selected->priority >= 20);
}

TEST_CASE("AppRegistry: an unregistered app is gone and the others keep their order", "[app]") {
    registerTestApps();
    auto& registry = AppRegistry::getInstance();
    const size_t before = registry.getAppCount();
    registry.registerApp({ "Passing1", "", 1 });
    registry.registerApp({ "Passing2", "", 1 });

    REQUIRE(registry.unregisterApp("Passing1"));
    REQUIRE(registry.getAppCount() == before + 1);
    REQUIRE(registry.findApp("Passing1") == nullptr);
    REQUIRE(std::string(registry.getApps()[before].name) == "Passing2");
    REQUIRE_FALSE(registry.unregisterApp("Passing1"));

    REQUIRE(registry.unregisterApp("Passing2"));
    REQUIRE(registry.getAppCount() == before);
    REQUIRE(registry.findApp("CoreTestApp1") != nullptr);
}
