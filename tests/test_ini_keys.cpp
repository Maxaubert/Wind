// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
// tests/test_ini_keys.cpp - special ini keys and the start-up text changes (src/config/ini_keys.h).
#include "doctest.h"
#include "ini_keys.h"
#include "ini_edit.h"
#include "config.h"
#include <string>
using namespace wind;

TEST_CASE("ParseIniTmpName recognises WriteTextFileAtomic's leftover temp names") {
    unsigned long pid = 0;
    CHECK(ParseIniTmpName(L"magnifier.ini.1234.tmp", pid)); CHECK(pid == 1234);
    CHECK(ParseIniTmpName(L"Game night.ini.77.tmp", pid));  CHECK(pid == 77);
    CHECK(ParseIniTmpName(L"MAGNIFIER.INI.5.TMP", pid));    CHECK(pid == 5);
    CHECK_FALSE(ParseIniTmpName(L"magnifier.ini.tmp", pid));        // no pid
    CHECK_FALSE(ParseIniTmpName(L"magnifier.ini.12a.tmp", pid));    // not all digits
    CHECK_FALSE(ParseIniTmpName(L"magnifier.ini.1234", pid));       // not a temp
    CHECK_FALSE(ParseIniTmpName(L"notes.txt.1234.tmp", pid));       // not an ini temp: never touch other files
    CHECK_FALSE(ParseIniTmpName(L".ini.1234.tmp", pid));            // empty stem
    CHECK_FALSE(ParseIniTmpName(L"x.ini.99999999999.tmp", pid));    // pid out of range
}
TEST_CASE("ResetSessionKeys puts Warmth, Brightness and Saturation back to their defaults") {
    const auto d = ReadIniValues(DefaultIniText());
    for (const char* k : kSessionKeys) REQUIRE(d.count(k) == 1);
    const std::string out = ResetSessionKeys("colorWarmPct=60\nmaxLevel=8\ncolorSatPct=40\n");
    const auto v = ReadIniValues(out);
    CHECK(v.at("colorWarmPct") == d.at("colorWarmPct"));
    CHECK(v.at("colorSatPct") == d.at("colorSatPct"));
    CHECK(v.at("maxLevel") == "8");
    CHECK(v.count("colorDimPct") == 0);   // absent stays absent (it reads as the default)
    CHECK(out.find("maxLevel=8") < out.find("colorSatPct="));   // edited in place, order kept
    const std::string neutral = "colorWarmPct=" + d.at("colorWarmPct") + "\nzoomInSpeed=2\n";
    CHECK(ResetSessionKeys(neutral) == neutral);
}


TEST_CASE("StripUiOnlyKeys strips every UI-only key (tray edits must not reload the core)") {
    std::string text;
    for (const char* k : kUiOnlyKeys) text += std::string(k) + "=1\n";
    CHECK(StripUiOnlyKeys(text + "maxLevel=9\n") == "maxLevel=9\n");
}

TEST_CASE("DropProfileKeys keeps the settings in use and every other line") {
    CHECK(DropProfileKeys("; hi\nprofile=Work\nmodel=render\ntrayInProfiles=1\n") == "; hi\nmodel=render\n");
    CHECK(DropProfileKeys("; profile=x\nmodel=render") == "; profile=x\nmodel=render");   // nothing to drop: untouched
}
