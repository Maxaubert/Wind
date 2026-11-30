// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#include "doctest.h"
#include "profiles.h"
#include "ini_edit.h"
#include "config.h"
#include "tray_items.h"
#include <fstream>
#include <set>
#include <vector>
using namespace wind;

// tests/fixtures/global_keys.txt is the cross-language copy of the global keys: this test pins it to
// IsGlobalProfileKey, and ui/tests/global-keys.nodetest.mjs pins the UI's GLOBAL_KEYS to it.
TEST_CASE("global keys: profile + UI-only - tray menu + session colour match the shared fixture") {
    std::string here = __FILE__;
    const size_t cut = here.find_last_of("/\\");
    std::vector<std::string> tries;
    if (cut != std::string::npos) tries.push_back(here.substr(0, cut) + "/fixtures/global_keys.txt");
    for (const char* up : { "", "../", "../../", "../../../" })
        tries.push_back(std::string(up) + "tests/fixtures/global_keys.txt");
    std::ifstream f;
    for (const std::string& p : tries) { f.open(p); if (f.good()) break; f.clear(); }
    REQUIRE(f.good());
    std::set<std::string> fixture;
    std::string line;
    while (std::getline(f, line)) {
        line = TrimWs(line);
        if (line.empty() || line[0] == 0x23) continue;
        CHECK(IsGlobalProfileKey(line));
        fixture.insert(line);
    }
    std::set<std::string> code = { "profile" };
    for (const char* k : kUiOnlyKeys) code.insert(k);
    for (const char* k : kProfileUiKeys) code.erase(k);
    for (const char* k : kSessionKeys) code.insert(k);
    CHECK(fixture == code);
    for (const char* k : kProfileUiKeys) CHECK_FALSE(IsGlobalProfileKey(k));
}

TEST_CASE("global keys are exactly profile/onboarded/uiTheme/uiPalette/showAdvanced") {
    CHECK(IsGlobalProfileKey("profile"));
    CHECK(IsGlobalProfileKey("onboarded"));
    CHECK(IsGlobalProfileKey("uiTheme"));
    CHECK(IsGlobalProfileKey("showAdvanced"));
    CHECK(IsGlobalProfileKey("uiPalette"));   // #318: the built-in theme never travels with a profile
    CHECK_FALSE(IsGlobalProfileKey("panKeysOn"));   // the extra-key switches are per profile
    CHECK_FALSE(IsGlobalProfileKey("hideCursorOn"));
    CHECK_FALSE(IsGlobalProfileKey("cursorLockOn"));
    CHECK_FALSE(IsGlobalProfileKey("fixedViewOn"));
    CHECK_FALSE(IsGlobalProfileKey("fixedViewVk"));
    CHECK_FALSE(IsGlobalProfileKey("fixedViewMods"));
    CHECK_FALSE(IsGlobalProfileKey("model"));
    CHECK_FALSE(IsGlobalProfileKey("zoomInVk"));
    CHECK_FALSE(IsGlobalProfileKey("maxLevel"));
}

TEST_CASE("profile name validation") {
    CHECK(ProfileNameError("Gaming") == "");
    CHECK(ProfileNameError("Desktop 4K") == "");
    CHECK(ProfileNameError("") != "");
    CHECK(ProfileNameError("a/b") != "");
    CHECK(ProfileNameError("a:b") != "");
    CHECK(ProfileNameError("a?b") != "");
    CHECK(ProfileNameError(" lead") != "");
    CHECK(ProfileNameError("trail ") != "");
    CHECK(ProfileNameError("dot.") != "");
    CHECK(ProfileNameError("CON") != "");
    CHECK(ProfileNameError("com3") != "");
    CHECK(ProfileNameError(std::string(41, 'x')) != "");
    CHECK(ProfileNameError(std::string(40, 'x')) == "");
    CHECK(ProfileNameError(std::string("a\tb")) != "");   // control char
}

TEST_CASE("name-taken is case-insensitive") {
    std::vector<std::string> names{"Default", "Gaming"};
    CHECK(ProfileNameTaken("gaming", names));
    CHECK(ProfileNameTaken("DEFAULT", names));
    CHECK_FALSE(ProfileNameTaken("Reading", names));
}

TEST_CASE("MakeProfileText strips global keys, keeps everything else verbatim") {
    const std::string live =
        "; a comment\n"
        "maxLevel=8.0\n"
        "profile=Default\n"
        "onboarded=1\n"
        "uiTheme=dark\n"
        "showAdvanced=1\n"
        "zoomInVk=33\n";
    const std::string p = MakeProfileText(live);
    auto v = ReadIniValues(p);
    CHECK(v.count("maxLevel") == 1);
    CHECK(v.count("zoomInVk") == 1);
    CHECK(v.count("profile") == 0);
    CHECK(v.count("onboarded") == 0);
    CHECK(v.count("uiTheme") == 0);
    CHECK(v.count("showAdvanced") == 0);
    CHECK(p.find("; a comment") != std::string::npos);   // comments survive
}

TEST_CASE("MakeLiveText: profile keys win, globals carry over, pointer set") {
    const std::string oldLive =
        "maxLevel=8.0\nmodel=render\nprofile=Default\nonboarded=1\nuiTheme=dark\nshowAdvanced=1\n";
    const std::string prof = "maxLevel=4.0\nmodel=transform\nzoomInVk=33\n";
    auto v = ReadIniValues(MakeLiveText(prof, oldLive, "Gaming"));
    CHECK(v["maxLevel"] == "4.0");
    CHECK(v["model"] == "transform");
    CHECK(v["zoomInVk"] == "33");
    CHECK(v["profile"] == "Gaming");
    CHECK(v["onboarded"] == "1");
    CHECK(v["uiTheme"] == "dark");
    CHECK(v["showAdvanced"] == "1");
}

TEST_CASE("MakeLiveText: empty profile means factory defaults (profile keys dropped)") {
    const std::string oldLive = "maxLevel=8.0\nzoomInVk=33\nonboarded=1\nprofile=Old\n";
    const std::string live = MakeLiveText("", oldLive, "Fresh");
    auto v = ReadIniValues(live);
    CHECK(v.count("maxLevel") == 0);          // gone -> ParseConfig default
    CHECK(v.count("zoomInVk") == 0);
    CHECK(v["onboarded"] == "1");             // global survives
    CHECK(v["profile"] == "Fresh");
    Config c = ParseConfig(live);
    CHECK(c.maxLevel == doctest::Approx(30.0));   // built-in default
    CHECK(c.zoomInVk == 0);
}

TEST_CASE("MakeLiveText strips global keys smuggled into a profile file") {
    // A hand-edited profile containing onboarded=0 must NOT reset onboarding on switch.
    const std::string prof = "onboarded=0\nmaxLevel=4.0\n";
    const std::string oldLive = "onboarded=1\nprofile=A\n";
    auto v = ReadIniValues(MakeLiveText(prof, oldLive, "B"));
    CHECK(v["onboarded"] == "1");
    CHECK(v["maxLevel"] == "4.0");
}

TEST_CASE("round trip: switch A -> B -> A preserves A's settings including keybinds") {
    const std::string liveA =
        "maxLevel=8.0\nzoomInVk=33\nzoomInButton=2\nprofile=A\nonboarded=1\n";
    const std::string profA = MakeProfileText(liveA);
    const std::string profB = "maxLevel=2.0\n";
    const std::string liveB = MakeLiveText(profB, liveA, "B");
    auto vB = ReadIniValues(liveB);
    CHECK(vB["maxLevel"] == "2.0");
    CHECK(vB.count("zoomInVk") == 0);         // B never set it -> default (per-profile keybinds)
    const std::string liveA2 = MakeLiveText(profA, liveB, "A");
    auto vA = ReadIniValues(liveA2);
    CHECK(vA["maxLevel"] == "8.0");
    CHECK(vA["zoomInVk"] == "33");
    CHECK(vA["zoomInButton"] == "2");
    CHECK(vA["onboarded"] == "1");
    CHECK(vA["profile"] == "A");
}

TEST_CASE("leading dots are rejected like trailing ones") {
    CHECK(ProfileNameError(".hidden") != "");
    CHECK(ProfileNameError("a.b") == "");   // interior dots stay fine
}

TEST_CASE("SameProfileName is ASCII case-insensitive equality") {
    CHECK(SameProfileName("Gaming", "gAMING"));
    CHECK_FALSE(SameProfileName("Gaming", "Gaming 2"));
}

TEST_CASE("ProfileTextError accepts real and factory-default profiles, rejects garbage") {
    CHECK(ProfileTextError("") == "");                            // factory defaults
    CHECK(ProfileTextError("; comment only\n") == "");            // factory defaults
    CHECK(ProfileTextError("maxLevel=8.0\n") == "");              // normal profile
    CHECK(ProfileTextError(std::string("bin\0ary", 7)) != "");    // NUL byte
    CHECK(ProfileTextError("this is not an ini\nat all\n") != ""); // lines but zero keys
    CHECK(ProfileTextError(std::string(300 * 1024, 'a')) != "");  // absurd size
}

// Issue #456: a profile saved before renderScaling (bilinear=0) matches a live ini that already
// says renderScaling=0, and the retired bilinear key alone is never a difference.
TEST_CASE("SessionDiffers: bilinear migrates to renderScaling") {
    CHECK_FALSE(SessionDiffers("renderScaling=0\n", "bilinear=0\n"));
    CHECK(SessionDiffers("renderScaling=1\n", "bilinear=0\n"));
    CHECK_FALSE(SessionDiffers("bilinear=1\nrenderScaling=2\n", "renderScaling=2\n"));
}
TEST_CASE("SessionDiffers: identical texts do not differ") {
    CHECK_FALSE(SessionDiffers("model=a\nzoom=2\n", "model=a\nzoom=2\n"));
}
TEST_CASE("SessionDiffers: one changed key differs") {
    CHECK(SessionDiffers("model=a\nzoom=3\n", "model=a\nzoom=2\n"));
}
TEST_CASE("SessionDiffers: global keys are ignored") {
    CHECK_FALSE(SessionDiffers("model=a\nuiTheme=dark\nprofile=x\n", "model=a\nuiTheme=light\n"));
}
TEST_CASE("SessionDiffers: a key present on one side only differs") {
    CHECK(SessionDiffers("model=a\nzoom=2\n", "model=a\n"));
    CHECK(SessionDiffers("model=a\n", "model=a\nzoom=2\n"));
}
TEST_CASE("SessionDiffers: CRLF and trailing spaces do not differ") {
    CHECK_FALSE(SessionDiffers("model=a  \r\nzoom=2\r\n", "model=a\nzoom=2\n"));
}
TEST_CASE("UpdateProfileKey updates profile keys and refuses global keys") {
    CHECK(UpdateProfileKey("zoom=2\n", "zoom", "3") == UpdateIniText("zoom=2\n", "zoom", "3"));
    CHECK(UpdateProfileKey("zoom=2\n", "uiTheme", "dark") == "zoom=2\n");
}
TEST_CASE("uiPalette survives a profile switch and never lands in a profile file (#318)") {
    const std::string live = "maxLevel=8\nuiPalette=ember\nprofile=A\n";
    CHECK(MakeProfileText(live) == "maxLevel=8\n");
    const std::string sw = MakeLiveText("maxLevel=3\nuiPalette=hicon\n", live, "B");
    auto v = ReadIniValues(sw);
    CHECK(v["uiPalette"] == "ember");     // the live global wins; a smuggled one in the profile is dropped
    CHECK(v["maxLevel"] == "3");
    CHECK_FALSE(SessionDiffers("a=1\nuiPalette=ember\n", "a=1\nuiPalette=hicon\n"));
}
TEST_CASE("SessionDiffers: an explicit default equals a missing key (tray drag back to default)") {
    // panKeysOn is in the first-run template with its default; the tray writes the key, the profile never had it.
    const auto d = ReadIniValues(DefaultIniText());
    REQUIRE(d.count("panKeysOn") == 1);
    const std::string dv = d.at("panKeysOn");
    CHECK_FALSE(SessionDiffers("maxLevel=8\npanKeysOn=" + dv + "\n", "maxLevel=8\n"));
    CHECK_FALSE(SessionDiffers("maxLevel=8\n", "maxLevel=8\npanKeysOn=" + dv + "\n"));
    // A non-default value is still a change, in either direction.
    const std::string other = dv == "0" ? "1" : "0";
    CHECK(SessionDiffers("maxLevel=8\npanKeysOn=" + other + "\n", "maxLevel=8\n"));
    CHECK(SessionDiffers("maxLevel=8\n", "maxLevel=8\npanKeysOn=" + other + "\n"));
}
TEST_CASE("SessionDiffers: numeric spelling does not count as a change") {
    CHECK_FALSE(SessionDiffers("zoomInSpeed=1.0\n", "zoomInSpeed=1\n"));
    CHECK_FALSE(SessionDiffers("zoomInSpeed=1.50\n", "zoomInSpeed=1.5\n"));
    CHECK(SessionDiffers("zoomInSpeed=1.5\n", "zoomInSpeed=1.6\n"));
    CHECK(SessionDiffers("model=render\n", "model=hybrid\n"));        // text values still compare as text
}
TEST_CASE("SessionDiffers: keys outside the template stay missing-vs-present") {
    CHECK(SessionDiffers("someFutureKey=0\n", ""));
    CHECK(SessionDiffers("", "someFutureKey=0\n"));
}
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
TEST_CASE("uiHighResNoticeOff is global: stripped from profiles, carried into the live text (#441)") {
    CHECK(IsGlobalProfileKey("uiHighResNoticeOff"));
    CHECK(MakeProfileText("a=1\nuiHighResNoticeOff=1\n") == "a=1\n");
    const std::string live = MakeLiveText("a=2\n", "a=1\nuiHighResNoticeOff=1\n", "P");
    CHECK(live.find("uiHighResNoticeOff=1") != std::string::npos);
    CHECK(live.find("a=2") != std::string::npos);
}
TEST_CASE("StripUiOnlyKeys strips every UI-only key, never profile (tray edits must not reload the core)") {
    for (const char* k : kUiOnlyKeys) {
        const std::string line = std::string(k) + "=1\n";
        CHECK(StripUiOnlyKeys("maxLevel=8\n" + line) == "maxLevel=8\n");
        CHECK(StripUiOnlyKeys("maxLevel=8\n" + std::string(k) + "=2\n") == StripUiOnlyKeys("maxLevel=8\n" + line));
        if (!IsGlobalProfileKey(k)) continue;   // the tray-menu keys are profile keys (below)
        // The carry-over in MakeLiveText keeps the live value across a profile switch; profiles never store it.
        CHECK(ReadIniValues(MakeLiveText("", std::string(k) + "=0\n", "X"))[k] == "0");
        CHECK(MakeProfileText("maxLevel=8\n" + line).find(std::string(k) + "=") == std::string::npos);
    }
    // The session colour keys are global but the core reads them: a change must reload it.
    for (const char* k : kSessionKeys) CHECK(StripUiOnlyKeys(std::string(k) + "=5\n") == std::string(k) + "=5\n");
    // profile stays IN the fingerprint: a profile switch must still reload the core.
    CHECK(StripUiOnlyKeys("profile=A\n") != StripUiOnlyKeys("profile=B\n"));
    // Prefix siblings are different keys.
    CHECK(StripUiOnlyKeys("traySlidersX=1\n") == "traySlidersX=1\n");
}

TEST_CASE("tray menu keys travel with a profile and count as unsaved (2026-11-21)") {
    CHECK(MakeProfileText("maxLevel=8\ntraySliders=panSpeed\n") == "maxLevel=8\ntraySliders=panSpeed\n");
    // A switch brings the profile's tray menu, not the old live one.
    const auto v = ReadIniValues(MakeLiveText("traySliders=panSpeed\n", "traySliders=maxLevel\n", "P"));
    CHECK(v.at("traySliders") == "panSpeed");
    CHECK(SessionDiffers("traySliders=panSpeed\n", "traySliders=maxLevel\n"));
    CHECK(SessionDiffers("traySliders=panSpeed\n", ""));
    // Ticking a slider and unticking it again writes the default back explicitly: not unsaved.
    for (const auto& kv : TrayLayoutDefaults()) {
        CHECK_FALSE(SessionDiffers(kv.first + "=" + kv.second + "\n", ""));
        CHECK_FALSE(SessionDiffers("", kv.first + "=" + kv.second + "\n"));
    }
}
TEST_CASE("TrayLayoutDefaults is what ParseTrayLayout reads from an ini without the tray keys") {
    IniValues w;
    WriteTrayLayout(ParseTrayLayout({}), w);
    CHECK(w.size() == TrayLayoutDefaults().size());
    for (const auto& kv : w) CHECK_MESSAGE(TrayLayoutDefaults().at(kv.first) == kv.second, kv.first);
}
TEST_CASE("AddMissingTrayKeys gives an older profile the live tray menu, once") {
    const std::string live = "maxLevel=8\ntraySliders=panSpeed\ntraySliderOrder=panSpeed,maxLevel\n";
    bool changed = false;
    const std::string p = AddMissingTrayKeys("maxLevel=4\n", live, &changed);
    CHECK(changed);
    const auto v = ReadIniValues(p);
    CHECK(v.at("maxLevel") == "4");
    CHECK(v.at("traySliders") == "panSpeed");
    CHECK(v.at("traySliderOrder") == "panSpeed,maxLevel");
    CHECK(v.count("trayPerf") == 0);   // only what the live ini sets
    // A profile that already has a tray key keeps its own layout.
    CHECK(AddMissingTrayKeys("trayPerf=0\n", live, &changed) == "trayPerf=0\n");
    CHECK_FALSE(changed);
    // A live ini without tray keys (the default layout) changes nothing.
    CHECK(AddMissingTrayKeys("maxLevel=4\n", "maxLevel=8\n", &changed) == "maxLevel=4\n");
    CHECK_FALSE(changed);
}
TEST_CASE("screen colour is session-only: never saved, never unsaved, kept on a switch (2026-11-21)") {
    for (const char* k : kSessionKeys) {
        const std::string line = std::string(k) + "=40\n";
        CHECK(IsGlobalProfileKey(k));
        CHECK(MakeProfileText("maxLevel=8\n" + line) == "maxLevel=8\n");
        CHECK_FALSE(SessionDiffers("maxLevel=8\n" + line, "maxLevel=8\n"));
        // A switch keeps the live colour and ignores an old profile's saved one.
        const auto v = ReadIniValues(MakeLiveText(std::string(k) + "=70\n", line, "P"));
        CHECK(v.at(k) == "40");
    }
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

TEST_CASE("profile names: a device name is reserved with any extension, and the cap counts characters (review 2026-10-09 #73, #90)") {
    CHECK(ProfileNameError("con.x") != "");
    CHECK(ProfileNameError("NUL.txt") != "");
    CHECK(ProfileNameError("com1 .ini") != "");
    CHECK(ProfileNameError("Lpt9.a.b") != "");
    CHECK(ProfileNameError("console") == "");        // only the exact device stem is reserved
    CHECK(ProfileNameError("con x") == "");
    // 40 two-byte characters (80 bytes) fit; 41 do not.
    std::string accents; for (int i = 0; i < 40; ++i) accents += "\xC3\xA6";
    CHECK(ProfileNameError(accents) == "");
    CHECK(ProfileNameError(accents + "\xC3\xA6") != "");
}

TEST_CASE("SessionDiffers: UI keys outside the first-run template read as their built-in default (review #70, #76)") {
    CHECK_FALSE(SessionDiffers("zoomEaseOutMs=115\n", "maxLevel=30\n"));
    CHECK(SessionDiffers("zoomEaseOutMs=100\n", "maxLevel=30\n"));
    CHECK_FALSE(SessionDiffers("txSamplingMode=0\n", ""));
    CHECK(SessionDiffers("txSamplingMode=1\n", ""));
    CHECK_FALSE(SessionDiffers("lockApps=\n", ""));
    CHECK(SessionDiffers("lockApps=game.exe\n", ""));
    // The core's missing-key engine is transform, the template's too; the retired hybrid reads as it.
    CHECK_FALSE(SessionDiffers("model=transform\n", ""));
    CHECK_FALSE(SessionDiffers("model=hybrid\n", ""));
    CHECK_FALSE(SessionDiffers("model=hybrid\n", "model=transform\n"));
    CHECK(SessionDiffers("model=render\n", ""));
}
