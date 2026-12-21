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
        "{\"name\":\"Wind-Setup-x64.exe\",\"size\":111},"   // the stable name: only used when the versioned one is missing
        "{\"name\":\"Wind-Setup-x64-0.35.0.exe\",\"label\":null,\"size\":14680064,\"download_count\":3}],"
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

namespace {
const char* kDigest = "sha256:4FC66DCD9C4391FB6B6693B76D834AACF019247E6D12020C13B47AECD3DF1D0F";
std::string ReleaseJson(const std::string& tag, const std::string& assetName, const std::string& url, const std::string& digest) {
    return "{\"tag_name\":\"" + tag + "\",\"assets\":[{\"name\":\"provenance.txt\",\"size\":9,\"digest\":\"sha256:00\"},"
           "{\"url\":\"https://api.github.com/x\",\"name\":\"" + assetName + "\",\"uploader\":{\"url\":\"https://evil.example/\"},"
           "\"size\":14577695,\"digest\":\"" + digest + "\",\"browser_download_url\":\"" + url + "\"}]}";
}
}

TEST_CASE("update: the release's own installer gives link, size and SHA-256") {
    const std::string url = "https://github.com/Maxaubert/Wind/releases/download/v0.35.0/Wind-Setup-x64-0.35.0.exe";
    const ReleaseInfo r = ParseLatestRelease(ReleaseJson("v0.35.0", "Wind-Setup-x64-0.35.0.exe", url, kDigest));
    CHECK(r.tag == "v0.35.0");
    CHECK(r.installerUrl == url);
    CHECK(r.installerBytes == 14577695);
    CHECK(r.installerSha256 == "4fc66dcd9c4391fb6b6693b76d834aacf019247e6d12020c13b47aecd3df1d0f");
    CHECK(CanInstall(r, false));
    CHECK(UpdateInfoJson("available", "0.34.0", &r, true).find("\"canInstall\":true") != std::string::npos);
    CHECK(UpdateInfoJson("available", "0.34.0", &r, false).find("canInstall") == std::string::npos);
}

TEST_CASE("update: an installer that is not exactly ours is never installed") {
    const std::string tag = "v0.35.0", name = "Wind-Setup-x64-0.35.0.exe";
    const std::string ok = "https://github.com/Maxaubert/Wind/releases/download/v0.35.0/Wind-Setup-x64-0.35.0.exe";
    CHECK(InstallerUrlOk(ok, tag, false));
    CHECK_FALSE(InstallerUrlOk("http://github.com/Maxaubert/Wind/releases/download/v0.35.0/Wind-Setup-x64-0.35.0.exe", tag, false));
    CHECK_FALSE(InstallerUrlOk("https://github.com/Someone/Wind/releases/download/v0.35.0/Wind-Setup-x64-0.35.0.exe", tag, false));
    CHECK_FALSE(InstallerUrlOk("https://github.com.evil.example/Maxaubert/Wind/releases/download/v0.35.0/Wind-Setup-x64-0.35.0.exe", tag, false));
    CHECK_FALSE(InstallerUrlOk(ok + "?x", tag, false));
    CHECK_FALSE(InstallerUrlOk("https://github.com/Maxaubert/Wind/releases/download/v0.36.0/Wind-Setup-x64-0.36.0.exe", tag, false));
    CHECK_FALSE(InstallerUrlOk(ok, "v0.35.0/../x", false));
    // No digest, a short one, or another algorithm: Download opens the release page instead.
    CHECK_FALSE(CanInstall(ParseLatestRelease(ReleaseJson(tag, name, ok, "")), false));
    CHECK_FALSE(CanInstall(ParseLatestRelease(ReleaseJson(tag, name, ok, "sha256:abc")), false));
    CHECK_FALSE(CanInstall(ParseLatestRelease(ReleaseJson(tag, name, ok, "sha512:4fc66dcd9c4391fb6b6693b76d834aacf019247e6d12020c13b47aecd3df1d0f")), false));
    CHECK(ParseSha256Digest("sha256:4fc66dcd9c4391fb6b6693b76d834aacf019247e6d12020c13b47aecd3df1dzz").empty());
    // The stable name alone gives the size, but no install.
    const ReleaseInfo stable = ParseLatestRelease(ReleaseJson(tag, "Wind-Setup-x64.exe",
        "https://github.com/Maxaubert/Wind/releases/download/v0.35.0/Wind-Setup-x64.exe", kDigest));
    CHECK(stable.installerBytes == 14577695);
    CHECK_FALSE(CanInstall(stable, false));
}

TEST_CASE("update: alpha releases install only where a dev build allows them") {
    const std::string tag = "v0.35.0-alpha.1a2b3c4";
    const std::string url = "https://github.com/Maxaubert/Wind/releases/download/v0.35.0-alpha.1a2b3c4/Wind-Setup-x64-0.35.0-alpha.1a2b3c4.exe";
    const ReleaseInfo r = ParseLatestRelease(ReleaseJson(tag, "Wind-Setup-x64-0.35.0-alpha.1a2b3c4.exe", url, kDigest));
    CHECK(r.version == "0.35.0");
    CHECK_FALSE(CanInstall(r, false));
    CHECK(CanInstall(r, true));
    CHECK_FALSE(InstallerUrlOk(url, "v0.35.0-beta.1a2b3c4", true));
    CHECK_FALSE(InstallerUrlOk(url, "v0.35.0-alpha.XYZ", true));
}

TEST_CASE("update: after a restart to update, the running version tells how it went") {
    CHECK(PendingOutcome("0.35.0", "0.35.0") == "updated");
    CHECK(PendingOutcome("0.35.0-alpha.1a2b3c4", "0.35.0") == "updated");
    CHECK(PendingOutcome("0.35.0", "0.34.0") == "failed");
    CHECK(PendingOutcome("", "0.34.0") == "");
    CHECK(PendingOutcome("junk", "0.34.0") == "");
}
