// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#include "doctest.h"
#include "actions.h"
#include "config.h"
#include "ini_edit.h"
using namespace wind;

TEST_CASE("actions: round trip, and malformed parts are skipped") {
    const std::string s = "Skydive.exe:running:on:model=render|my, game.exe:front:off:maxLevel=12,zoomInVk=70";
    const auto r = ParseActions(s);
    REQUIRE(r.size() == 2);
    CHECK(r[1].exe == "my, game.exe");
    CHECK(r[1].front);
    CHECK_FALSE(r[1].on);
    CHECK(WriteActions(r) == s);
    CHECK(ParseActions("").empty());
    CHECK(ParseActions("a.exe|b.exe:sometimes:on:|:front:on:x=1").empty());
    CHECK(ParseActions("a.exe:front:on:").size() == 1);   // a program with no own settings yet
    CHECK(ParseActions("a.exe:front:on:actions=1,uiPalette=ocean,colorDimPct=5,profile=x,maxLevel=3")[0].set.size() == 1);
}

TEST_CASE("actions: an own setting keeps its value, the rest follow the global ones") {
    const auto rules = ParseActions("game.exe:front:on:maxLevel=12");
    auto eff = [&](const char* global) { return ParseConfig(std::string(global) + ActiveOverrides(rules, "GAME.EXE", {})); };
    CHECK(eff("maxLevel=12\npanSpeed=1\n").maxLevel == 12.0);   // equal to the global one, still its own
    CHECK(eff("maxLevel=20\npanSpeed=2\n").maxLevel == 12.0);
    CHECK(eff("maxLevel=20\npanSpeed=2\n").panSpeed == 2.0);
    CHECK(ActiveOverrides(rules, "other.exe", { "game.exe" }).empty());
}

TEST_CASE("actions: in front beats running, then the higher rule wins, per setting") {
    const auto rules = ParseActions("a.exe:running:on:model=render,maxLevel=5|b.exe:running:on:maxLevel=6,panSpeed=2|"
                                    "c.exe:front:on:maxLevel=7|d.exe:running:off:maxLevel=9");
    const std::vector<std::string> run = { "a.exe", "b.exe", "d.exe" };
    Config c = ParseConfig(ActiveOverrides(rules, "", run));
    CHECK(c.maxLevel == 5.0);
    CHECK(c.panSpeed == 2.0);
    CHECK(c.model == "render");
    c = ParseConfig(ActiveOverrides(rules, "c.exe", run));
    CHECK(c.maxLevel == 7.0);
    CHECK(c.model == "render");
    const auto run1 = ParseActions("a.exe:running:on:appMouseLocked=1,maxLevel=5");
    CHECK(ActiveOverrides(run1, "a.exe", { "a.exe" }) == "maxLevel=5\n");   // the in-front switches are ignored
}

TEST_CASE("actions: the app lists move into in-front rules once") {
    bool changed = false;
    const std::string out = MigrateAppLists("; note\nlockApps=DOOM.exe, b.exe\nnoSwallowApps=doom.exe\nmaxLevel=9\n", &changed);
    CHECK(changed);
    const auto vals = ReadIniValues(out);
    CHECK(vals.count("lockApps") == 0);
    CHECK(vals.count("noSwallowApps") == 0);
    CHECK(vals.at("maxLevel") == "9");
    CHECK(vals.at("actions") == "DOOM.exe:front:on:appMouseLocked=1,appShareKeys=1|b.exe:front:on:appMouseLocked=1");
    CHECK(out.find("; note") == 0);
    CHECK(MigrateAppLists(out, &changed) == out);
    CHECK_FALSE(changed);
    CHECK(ReadIniValues(MigrateAppLists("lockApps=\nnoSwallowApps=\n")).empty());
}
