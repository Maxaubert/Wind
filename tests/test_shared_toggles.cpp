// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#include "doctest.h"
#include "shared_toggles.h"
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
using namespace wind;

static const char* KeyPairName(KeyPair p) {
    switch (p) { case KeyPair::Apart: return "apart"; case KeyPair::Share: return "share"; case KeyPair::Clash: return "clash"; }
    return "?";
}

TEST_CASE("key pairs match the shared case list (#632, #628)") {
    std::string here = __FILE__;
    const size_t cut = here.find_last_of("/\\");
    std::vector<std::string> tries;
    if (cut != std::string::npos) tries.push_back(here.substr(0, cut) + "/fixtures/key_share_cases.txt");
    for (const char* up : { "", "../", "../../", "../../../" })
        tries.push_back(std::string(up) + "tests/fixtures/key_share_cases.txt");
    std::ifstream f;
    for (const std::string& p : tries) { f.open(p); if (f.good()) break; f.clear(); }
    REQUIRE(f.good());
    std::string line;
    int cases = 0;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == 0x0D) line.pop_back();
        if (line.empty() || line[0] == 0x23) continue;
        std::istringstream in(line);
        std::string sa, va, sb, vb, want; int ma = 0, mb = 0;
        in >> sa >> va >> ma >> sb >> vb >> mb >> want;
        const KeySlot a = KeySlotFromName(sa.c_str()), b = KeySlotFromName(sb.c_str());
        REQUIRE_MESSAGE(a != KeySlot::None, line);
        REQUIRE_MESSAGE(b != KeySlot::None, line);
        const KeyPair got = KeyPairVerdict(a, (int)std::stoul(va, nullptr, 16), ma, b, (int)std::stoul(vb, nullptr, 16), mb);
        CHECK_MESSAGE(std::string(KeyPairName(got)) == want, line);
        ++cases;
    }
    CHECK(cases >= 20);
}

TEST_CASE("toggle carriers: Hide and Inspect on F9 ride Inspect's key (#632)") {
    const ToggleCarriers c = PickToggleCarriers(0x78, 0, 0x78, 0, 0, 0);
    CHECK(c.inspect == ToggleCarrier::Own);
    CHECK(c.hide == ToggleCarrier::RideInspect);
    CHECK(c.anchor == ToggleCarrier::None);
}

TEST_CASE("toggle carriers: all three on one key ride Inspect") {
    const ToggleCarriers c = PickToggleCarriers(0x78, 1, 0x78, 1, 0x78, 1);
    CHECK(c.hide == ToggleCarrier::RideInspect);
    CHECK(c.anchor == ToggleCarrier::RideInspect);
}

TEST_CASE("toggle carriers: Hide and Anchor share Hide's registration") {
    const ToggleCarriers c = PickToggleCarriers(0x78, 1, 0x77, 0, 0x78, 1);
    CHECK(c.hide == ToggleCarrier::Own);
    CHECK(c.anchor == ToggleCarrier::RideHide);
    CHECK(c.inspect == ToggleCarrier::Own);
}

TEST_CASE("toggle carriers: separate keys keep their own triggers; unbound is None") {
    ToggleCarriers c = PickToggleCarriers(0x78, 0, 0x77, 0, 0x76, 0);
    CHECK(c.hide == ToggleCarrier::Own);
    CHECK(c.inspect == ToggleCarrier::Own);
    CHECK(c.anchor == ToggleCarrier::Own);
    c = PickToggleCarriers(0, 0, 0, 0, 0, 0);
    CHECK(c.hide == ToggleCarrier::None);
    CHECK(c.inspect == ToggleCarrier::None);
    CHECK(c.anchor == ToggleCarrier::None);
    // Different modifiers are not a share (that pair is a clash the UI refuses).
    c = PickToggleCarriers(0x78, 1, 0x78, 0, 0, 0);
    CHECK(c.hide == ToggleCarrier::Own);
}
