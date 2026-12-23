// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
import Foundation

// Settings, stored as JSON in ~/Library/Application Support/Wind/config.json. Every key is
// optional in the file: missing keys take the defaults below, unknown keys are ignored, and the
// file is reloaded live when it changes. Defaults mirror Wind's config.h where a key exists there.

public struct Config: Codable, Equatable {
    // Binds (see Binds.swift for the syntax). Zoom in and out take up to three binds, every other
    // action one. The only presets are Ctrl+scroll, Ctrl+Opt+arrows and Cmd+Esc (owner, 2026-11-01);
    // the zoom keys are picked in the first-run setup.
    public var zoomIn: [String] = []
    public var zoomOut: [String] = []
    public var wheelZoomMods = "ctrl"            // modifier(s) + scroll wheel/trackpad zooms; "" = off
    public var wheelZoomMods2 = ""                // a second, independent set that also zooms (owner 2026-11-22); "" = none
    public var wheelZoomSpeed = 0.4               // zoom per wheel notch, relative to the hold speed (0.05-0.5, owner 2026-11-22)
    public var quickZoom: [String] = []
    public var panLeft = ["ctrl+opt+left"]
    public var panRight = ["ctrl+opt+right"]
    public var panUp = ["ctrl+opt+up"]
    public var panDown = ["ctrl+opt+down"]
    public var inspect: [String] = []
    public var hideCursor: [String] = []          // toggles hiding the pointer (Wind's hideCursor hotkey)
    public var anchor: [String] = []              // toggles Anchor to centre (Windows' fixedViewVk, #512)
    public var quit = ["cmd+escape"]               // like Win+Esc closing Windows Wind
    // Extra-key switches (Windows' panKeysOn, hideCursorOn, cursorLockOn, fixedViewOn; default on).
    // Off = binds() leaves the action's binds out (not routed, not swallowed, no clash), but the bind
    // stays in the file and the settings page shows it dimmed.
    public var panKeysOn = true                   // the four pan binds
    public var hideCursorOn = true
    public var inspectOn = true
    public var anchorOn = true

    // Zoom feel.
    public var maxLevel = 30.0
    public var zoomInSpeed = 1.75
    public var zoomOutSpeed = 1.75
    public var smoothZoom = true
    public var smoothZoomAccel = 3.0
    public var smoothZoomRamp = 0.6
    public var zoomEaseOutMs = 115.0
    public var quickZoomDefault = 4.0
    public var smoothImages = false               // Transform: false = nearest (sharp pixels), true = bilinear (macOS's zoom has only these)
    public var renderScaling = 0                  // Render: 0 Nearest, 1 xBR (Windows' values; anything else loads as Nearest) (RenderScaling)
    public var engine = "zoom"                    // "backdrop" = no capture (docs/architecture.md); "zoom" = macOS's zoom (Transform, the default since 2026-11-02, owner); "draw" = Wind captures and draws (Render)

    // Mouse tracking.
    public var mouseAlign = 0                     // 0 = centred on the pointer, 1 = within the edges
    public var mouseMarginPct = 0.0
    public var lockTracking = false               // pan from raw deltas when a game locks the pointer (off and hidden until games are tested on the Mac)
    public var panSpeed = 1.0
    public var panSmoothMs = 0.0                  // pointer glide (off: the zoom moves in whole points anyway)
    public var slowPrecision = false              // very slow motion keeps macOS's fine zoomed steps (speed changes on turns)
    public var precisionBelow = 100.0             // hand speed (pt/s at 1x) below which it applies; full 1x speed at twice that
    public var panMaxLagPt = 24.0                 // most the view may trail the pointer, screen points
    public var cursor = "wind"                   // "system" = the real cursor; "wind" = Wind draws it (steady on whole-point zoom)
    public var handover = true                    // Render and Backdrop hand over to macOS's zoom (off: never)
    public var ownScreenshot = true               // while zoomed, Wind runs the screenshot-area shortcuts itself (smooth crosshair and box)
    public var slowPanGlide = false               // experimental: WindowServer glides each whole-point step of slow pans (issue #13)

    // Caret and focus tracking.
    public var trackCaret = true
    public var trackFocus = false
    public var trackAlign = 0                     // 0 = centred, 1 = within the edges
    public var trackGlideMs = 200.0
    public var hidePointerWhileTracking = true    // hide the pointer while the caret owns the view
    public var trackMarginPct = 15.0

    // Colour: session-only (#601), reset in config.json at every plain start (SessionColour.swift).
    public var warmthPct = 0.0                    // 0 = off, 50 = 1200 K (Night light at full), 100 = pure red (ColorMath.swift)
    public var dimPct = 100.0                     // 100 = no dimming
    public var satPct = 100.0                     // saturation 20..150, 100 = unchanged (#599; never 0: greyscale merges text colours)

    /// macOS slows the pointer by the zoom level (it moves in screen space). true = Wind's
    /// behaviour: the pointer covers the same desktop distance per hand movement at any zoom.
    public var keepPointerSpeed = false           // Transform runs at macOS's own pointer speed (owner 2026-11-01)
    /// Transform: raise linear-mode mice's HID gain by the level, so the pointer is never slowed
    /// (HIDGain). Off falls back to keepPointerSpeed, or macOS's slowdown.
    public var fullPointerSpeed = true

    public var logLevel = 1                       // 0 = quiet, 1 = sessions, 2 = verbose, 3 = + every zoom write
    /// The menu bar icon. Hidden, opening Wind again (Spotlight, Finder) shows Settings, where it comes back.
    public var showMenuBarIcon = true
    // The menu bar panel (Settings > Menu bar; Windows' tray* keys): the Performance header and the
    // Sliders and Toggles lists, read through MenuLayout (enabled keys and saved order, item names kept
    // as written; MenuLayout drops unknown ones). An empty order is the default order.
    public var menuPerf = true
    public var menuSliders = MenuLayout.defaultSliders
    public var menuSliderOrder: [String] = []
    public var menuToggles = MenuLayout.defaultToggles
    public var menuToggleOrder: [String] = []

    // Settings window (ui/). Read by the page only, except onboarded (AppDelegate.needsSetup).
    public var uiPalette = "grey"                 // the built-in theme: grey, ember, ocean or hicon
    public var showAdvanced = false               // show the advanced rows on every page
    public var onboarded = false                  // the first-run setup was finished, skipped or closed

    public init() {}

    /// The defaults as a JSON object, built once (load used to encode and parse them on every call).
    nonisolated(unsafe) static let defaultsJSON: [String: Any] =
        (try? JSONSerialization.jsonObject(with: JSONEncoder().encode(Config()))) as? [String: Any] ?? [:]

    /// Decode a possibly partial JSON object on top of the defaults.
    public static func load(from data: Data) throws -> Config {
        var dropped: [String] = []
        return try load(from: data, dropped: &dropped)
    }

    /// As load(from:), and keys whose value has the wrong type are dropped back to their default
    /// (named in `dropped`) instead of rejecting the whole file.
    public static func load(from data: Data, dropped: inout [String]) throws -> Config {
        let defaults = Config.defaultsJSON
        guard let user = try JSONSerialization.jsonObject(with: data) as? [String: Any] else {
            throw NSError(domain: "Wind", code: 1, userInfo: [NSLocalizedDescriptionKey: "config.json is not a JSON object"])
        }
        // Fast path: every key on top of the defaults, decoded once. Each key decodes on its own, so when this
        // works it is what the per-key check below gives. That check ran a whole decode per key (about 3 ms a
        // load, several per settings slider step on the main thread, MP66); it now runs only for a bad file.
        var all = defaults
        for (k, v) in user where defaults[k] != nil {
            if defaults[k] is [Any], let s = v as? String { all[k] = [s] } else { all[k] = v }
        }
        if var c = try? JSONDecoder().decode(Config.self, from: JSONSerialization.data(withJSONObject: all)) {
            c.clamp()
            return c
        }
        var merged = defaults
        for (k, v) in user.sorted(by: { $0.key < $1.key }) where defaults[k] != nil {
            // A single string where a list is expected is accepted as a one-item list.
            var trial = merged
            if defaults[k] is [Any], let s = v as? String { trial[k] = [s] } else { trial[k] = v }
            if (try? JSONDecoder().decode(Config.self, from: JSONSerialization.data(withJSONObject: trial))) != nil {
                merged = trial
            } else {
                dropped.append(k)
            }
        }
        var c = try JSONDecoder().decode(Config.self, from: JSONSerialization.data(withJSONObject: merged))
        c.clamp()
        return c
    }

    public func encoded() -> Data {
        let e = JSONEncoder()
        e.outputFormatting = [.prettyPrinted, .sortedKeys]
        return (try? e.encode(self)) ?? Data("{}".utf8)
    }

    public mutating func clamp() {
        zoomIn = Array(zoomIn.prefix(3)); zoomOut = Array(zoomOut.prefix(3))
        for kp in [\Config.quickZoom, \.panLeft, \.panRight, \.panUp, \.panDown, \.inspect, \.hideCursor, \.anchor, \.quit] {
            self[keyPath: kp] = Array(self[keyPath: kp].prefix(1))
        }
        maxLevel = min(64, max(1.5, maxLevel))
        zoomInSpeed = min(4, max(0.25, zoomInSpeed))
        zoomOutSpeed = min(4, max(0.25, zoomOutSpeed))
        wheelZoomSpeed = min(0.5, max(0.05, wheelZoomSpeed))
        smoothZoomAccel = min(10, max(1, smoothZoomAccel))
        smoothZoomRamp = min(3, max(0, smoothZoomRamp))
        zoomEaseOutMs = min(1000, max(0, zoomEaseOutMs))
        quickZoomDefault = min(maxLevel, max(1.1, quickZoomDefault))
        mouseAlign = mouseAlign == 1 ? 1 : 0
        mouseMarginPct = min(40, max(0, mouseMarginPct))
        panSpeed = min(4, max(0.25, panSpeed))
        panSmoothMs = min(500, max(0, panSmoothMs))
        precisionBelow = min(1000, max(10, precisionBelow))   // Magnifier divides by it
        panMaxLagPt = min(40, max(0, panMaxLagPt))
        trackAlign = trackAlign == 1 ? 1 : 0
        trackGlideMs = min(2000, max(0, trackGlideMs))
        trackMarginPct = min(40, max(0, trackMarginPct))
        warmthPct = min(100, max(0, warmthPct))
        dimPct = min(100, max(10, dimPct))
        satPct = min(150, max(20, satPct))            // maxSat01, minSat01 (ColorMath.swift)
        logLevel = min(3, max(0, logLevel))
        if RenderScaling(rawValue: renderScaling) == nil { renderScaling = 0 }   // like Windows: unknown is Nearest
        if engine != "draw" && engine != "backdrop" { engine = "zoom" }
        if cursor != "wind" { cursor = "system" }
        if !Config.palettes.contains(uiPalette) { uiPalette = "grey" }
    }

    /// The settings window's built-in themes (ui/src/design/themes.js).
    public static let palettes = ["grey", "ember", "ocean", "hicon"]

    /// Parsed binds per action, with any problems found (invalid text or a refused bind).
    public func binds() -> (binds: [Action: [Bind]], problems: [String]) {
        var out: [Action: [Bind]] = [:]
        var problems: [String] = []
        let table: [(Action, [String])] = [
            (.zoomIn, zoomIn), (.zoomOut, zoomOut), (.quickZoom, quickZoom),
            (.panLeft, panLeft), (.panRight, panRight), (.panUp, panUp), (.panDown, panDown),
            (.inspect, inspect), (.hideCursor, hideCursor), (.anchor, anchor), (.quit, quit),
        ]
        for (action, texts) in table where isOn(action) {
            for t in texts where !t.isEmpty {
                guard let b = parseBind(t), b.trigger != .none else { problems.append("\(action): cannot read \"\(t)\""); continue }
                if let why = bindProblem(b), action != .quit { problems.append("\(action): \"\(t)\" refused, \(why)"); continue }
                // Another action already on this combo wins in the tap (Action order); the settings
                // page refuses such a press, so only a hand-edited file gets here. The three toggles may
                // share a combo (one press toggles all of them, `toggleRiders`).
                if let other = Action.allCases.first(where: { o in (out[o] ?? []).contains { bindPairVerdict(o, $0, action, b) == .clash } }) {
                    problems.append("\(action): \"\(t)\" is also \(other)'s bind, so only \(other) gets it")
                }
                out[action, default: []].append(b)
            }
        }
        return (out, problems)
    }

    /// The action's on/off switch (Windows' extra-key switches); actions without one are always on.
    public func isOn(_ a: Action) -> Bool {
        switch a {
        case .panLeft, .panRight, .panUp, .panDown: return panKeysOn
        case .hideCursor: return hideCursorOn
        case .inspect: return inspectOn
        case .anchor: return anchorOn
        default: return true
        }
    }

    public var wheelMods: Mods? { Config.wheelModsOf(wheelZoomMods) }

    /// Every modifier set that zooms with the scroll wheel or trackpad: the main one and the second one.
    /// The second is an "or" to the first: with scroll zoom off (the first empty) it is off too, as the
    /// settings page hides it then.
    public var wheelModsAll: [Mods] {
        guard let first = wheelMods else { return [] }
        return [first] + [Config.wheelModsOf(wheelZoomMods2)].compactMap { $0 }
    }

    static func wheelModsOf(_ text: String) -> Mods? {
        if text.isEmpty { return nil }
        guard let b = parseBind(text), b.trigger == .none else { return nil }
        return b.mods
    }
}

/// The Render engine's scaling filter (Config.renderScaling). The values mean what they mean on Windows
/// (config.h renderScaling); the Mac offers Nearest and xBR (owner 2026-11-03), and Windows' 2 (NVIDIA
/// Image Scaling) or any other value loads as Nearest.
public enum RenderScaling: Int, CaseIterable, Sendable {
    case nearest = 0, xbr = 1
    /// Wind runs a Metal pass of its own for it (Nearest is the overlay layer's filter).
    public var usesShader: Bool { self == .xbr }
    public var label: String {
        switch self {
        case .nearest: return "Nearest"
        case .xbr: return "xBR"
        }
    }
}

public enum Action: String, CaseIterable {
    // The toggles' order matters: on a shared combo the first one fires and leads (`toggleRiders`).
    case zoomIn, zoomOut, quickZoom, panLeft, panRight, panUp, panDown, inspect, hideCursor, anchor, quit
}
