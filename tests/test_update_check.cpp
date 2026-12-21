// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#include "doctest.h"
#include "update_check.h"

using namespace wind;

TEST_CASE("update: versions compare by number, not by text") {
    CHECK(IsNewerVersion("v0.35.0", "0.34.0"));
    CHECK(IsNewerVersion("0.34.10", "0.34.9"));
    CHECK(IsNewerVersion("1.0.0", "0.99.99"));
    CHECK_FALSE(IsNewerVersion("v0.34.0", "0.34.0"));
    CHECK_FALSE(IsNewerVersion("0.33.1", "0.34.0"));
    CHECK_FALSE(IsNewerVersion("garbage", "0.34.0"));
    CHECK_FALSE(IsNewerVersion("v0.35", "0.34.0"));
    CHECK(IsNewerVersion("v0.35.0-alpha.1", "0.34.0"));
    int v[3];
    CHECK_FALSE(ParseVersion("0.35.0x", v));
}

TEST_CASE("update: the latest release answer gives version, what's new and installer size") {
    const std::string json =
        "{\"url\":\"x\",\"tag_name\":\"v0.35.0\",\"name\":\"Wind 0.35.0\",\"assets\":["
        "{\"name\":\"Wind-Setup-x64-0.35.0.exe\",\"size\":111},"
        "{\"name\":\"Wind-Setup-x64.exe\",\"label\":null,\"size\":14680064,\"download_count\":3}],"
        "\"body\":\"Fullscreen magnifier.\\r\\n\\r\\n## What's new\\r\\n\\r\\n- New: Actions \\u2013 settings per program.\\n"
        "- Faster: settings opens quicker.\\n  - a sub point\\n- Fixed: the cursor stays on top.\\n- Plain line\\n\\n## Install\\n- not a note\"}";
    const ReleaseInfo r = ParseLatestRelease(json);
    CHECK(r.version == "0.35.0");
    CHECK(r.installerBytes == 14680064);
    const auto n = ParseNotes(r.whatsNew);
    REQUIRE(n.size() == 4);
    CHECK(n[0].kind == "new");
    CHECK(n[0].text == "Actions \xE2\x80\x93 settings per program.");
    CHECK(n[1].kind == "faster");
    CHECK(n[1].text == "Settings opens quicker.");
    CHECK(n[2].kind == "fixed");
    CHECK(n[3].kind == "new");
    CHECK(n[3].text == "Plain line");
    const std::string msg = UpdateInfoJson("available", "0.34.0", &r);
    CHECK(msg.find("\"version\":\"0.35.0\"") != std::string::npos);
    CHECK(msg.find("\"sizeMb\":14.0") != std::string::npos);
    CHECK(msg.find("{\"kind\":\"faster\",\"text\":\"Settings opens quicker.\"}") != std::string::npos);
}

TEST_CASE("update: no tag, no section, no installer: nothing is made up") {
    const ReleaseInfo r = ParseLatestRelease("{\"message\":\"Not Found\"}");
    CHECK(r.version.empty());
    CHECK(r.whatsNew.empty());
    CHECK(r.installerBytes == 0);
    CHECK(WhatsNewSection("## Install\n- x").empty());
    CHECK(UpdateInfoJson("none", "0.34.0") == "{\"type\":\"updateInfo\",\"status\":\"none\",\"current\":\"0.34.0\"}");
}

TEST_CASE("update: the installer size comes from its own asset, whatever comes between") {
    // Real assets carry a nested uploader object whose URLs hold braces, and the order is not fixed.
    const std::string json =
        "{\"tag_name\":\"v0.35.0\",\"assets\":["
        "{\"url\":\"u\",\"name\":\"Wind-Setup-x64.exe\",\"uploader\":{\"login\":\"x\",\"size\":5,"
        "\"following_url\":\"https://api.github.com/users/x/following{/other_user}\"},\"content_type\":\"a\",\"size\":15000000},"
        "{\"name\":\"other.ots\",\"size\":0}],\"body\":\"\"}";
    CHECK(ParseLatestRelease(json).installerBytes == 15000000);
    const std::string later =
        "{\"tag_name\":\"v0.35.0\",\"assets\":[{\"name\":\"a.ots\",\"size\":7,\"uploader\":{\"html_url\":\"h{}\"}},"
        "{\"name\":\"b\",\"label\":\"x}\",\"size\":9},{\"size\":123,\"name\":\"Wind-Setup-x64.exe\"}]}";
    CHECK(ParseLatestRelease(later).installerBytes == 123);
    CHECK(ParseLatestRelease("{\"assets\":[{\"name\":\"x.exe\",\"size\":5}]}").installerBytes == 0);
    CHECK(ParseLatestRelease("{\"assets\":[{\"name\":\"Wind-Setup-x64.exe\",\"size\":").installerBytes == 0);   // cut off
}

TEST_CASE("update: a wrapped bullet is joined, a sub-point is not") {
    const auto n = ParseNotes("- Fixed: a long line that goes on\n  in a second line.\n  - a sub point\n    still the sub point\n- New: next.");
    REQUIRE(n.size() == 2);
    CHECK(n[0].text == "A long line that goes on in a second line.");
    CHECK(n[1].text == "Next.");
}

TEST_CASE("update: the release page link is built only from a version number") {
    CHECK(ReleasePageUrl("0.35.0") == "https://github.com/Maxaubert/Wind/releases/tag/v0.35.0");
    CHECK(ReleasePageUrl("v1.2.3") == "https://github.com/Maxaubert/Wind/releases/tag/v1.2.3");
    CHECK(ReleasePageUrl("https://evil.example/").empty());
    CHECK(ReleasePageUrl("0.35.0/../../x").empty());
}
