// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#pragma once
// Key rows that share a combo (issue #632, #628). Pure; tests/test_shared_toggles.cpp, and the UI mirror
// (ui/src/lib/keybindRules.js keyPairVerdict) is tested against the same tests/fixtures/key_share_cases.txt.
//
// Two kinds of key: HOOK keys (zoom, recenter, Inspect, pan) are read by the WH_KEYBOARD_LL hook, which
// swallows a press whose bind modifiers are all held (extra modifiers do not disqualify), so a hook key
// on F9 also eats Ctrl+F9. HOTKEY keys (Hide pointer, Anchor to centre, quick zoom in hotkey mode, the
// Win+Esc quit) use RegisterHotKey, which matches the modifiers exactly and allows one owner per combo.
//
// The three toggles (Hide pointer, Inspect, Anchor to centre) may share an exact combo: one press
// toggles all of them. Any other overlap is a clash: one of the two rows would never fire.
#include <cstring>
namespace wind {

enum class KeySlot { None, ZoomIn, ZoomIn2, ZoomOut, ZoomOut2, Recenter, Inspect,
                     PanLeft, PanRight, PanUp, PanDown, Hide, Anchor, QuickZoom, Quit };

inline bool KeySlotIsHook(KeySlot s) { return s >= KeySlot::ZoomIn && s <= KeySlot::PanDown; }
inline bool KeySlotIsToggle(KeySlot s) { return s == KeySlot::Hide || s == KeySlot::Inspect || s == KeySlot::Anchor; }

// The ini name of a slot's key (the fixture's spelling); "quit" for Win+Esc.
inline KeySlot KeySlotFromName(const char* n) {
    static const struct { const char* name; KeySlot slot; } kNames[] = {
        { "zoomInVk", KeySlot::ZoomIn }, { "zoomInVk2", KeySlot::ZoomIn2 }, { "zoomOutVk", KeySlot::ZoomOut },
        { "zoomOutVk2", KeySlot::ZoomOut2 }, { "recenterVk", KeySlot::Recenter }, { "cursorLockVk", KeySlot::Inspect },
        { "panLeftVk", KeySlot::PanLeft }, { "panRightVk", KeySlot::PanRight }, { "panUpVk", KeySlot::PanUp },
        { "panDownVk", KeySlot::PanDown }, { "hideCursorVk", KeySlot::Hide }, { "fixedViewVk", KeySlot::Anchor },
        { "quickZoomVk", KeySlot::QuickZoom }, { "quit", KeySlot::Quit } };
    for (const auto& e : kNames) if (std::strcmp(e.name, n) == 0) return e.slot;
    return KeySlot::None;
}

enum class KeyPair { Apart, Share, Clash };

// Can rows a and b both work? Unbound (vk 0) rows never meet.
inline KeyPair KeyPairVerdict(KeySlot a, int vkA, int modsA, KeySlot b, int vkB, int modsB) {
    if (vkA == 0 || vkB == 0 || vkA != vkB || a == b) return KeyPair::Apart;
    modsA &= 15; modsB &= 15;
    if (modsA == modsB) return (KeySlotIsToggle(a) && KeySlotIsToggle(b)) ? KeyPair::Share : KeyPair::Clash;
    // Different modifiers: a hook key whose modifiers are a subset of the other's eats the other's press.
    if (KeySlotIsHook(a) && (modsA & modsB) == modsA) return KeyPair::Clash;
    if (KeySlotIsHook(b) && (modsA & modsB) == modsB) return KeyPair::Clash;
    return KeyPair::Apart;   // RegisterHotKey matches modifiers exactly
}

// What fires each toggle. Inputs are the sanitized config (a switched-off row is already 0).
//   Own:         its own trigger (Inspect: the hook; Hide/Anchor: their RegisterHotKey).
//   RideInspect: no registration; Inspect's key edge copies Inspect's new state to it.
//   RideHide:    Anchor only; no registration; Hide's WM_HOTKEY copies Hide's new state to it.
enum class ToggleCarrier { None, Own, RideInspect, RideHide };
struct ToggleCarriers { ToggleCarrier hide = ToggleCarrier::None, inspect = ToggleCarrier::None,
                        anchor = ToggleCarrier::None; };

inline ToggleCarriers PickToggleCarriers(int hideVk, int hideMods, int inspectVk, int inspectMods,
                                         int anchorVk, int anchorMods) {
    auto same = [](int va, int ma, int vb, int mb) { return va != 0 && va == vb && (ma & 15) == (mb & 15); };
    ToggleCarriers c;
    if (inspectVk) c.inspect = ToggleCarrier::Own;
    if (hideVk) c.hide = same(hideVk, hideMods, inspectVk, inspectMods) ? ToggleCarrier::RideInspect : ToggleCarrier::Own;
    if (anchorVk) {
        if (same(anchorVk, anchorMods, inspectVk, inspectMods)) c.anchor = ToggleCarrier::RideInspect;
        else if (c.hide == ToggleCarrier::Own && same(anchorVk, anchorMods, hideVk, hideMods)) c.anchor = ToggleCarrier::RideHide;
        else c.anchor = ToggleCarrier::Own;
    }
    return c;
}

}  // namespace wind
