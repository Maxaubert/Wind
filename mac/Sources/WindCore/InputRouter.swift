// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
import Foundation

// Turns key and mouse button events into held actions and taps, and decides which events are
// swallowed. Pure: the event tap feeds it and acts on the result.
//
// Rules carried over from Wind:
//  - A bind fires on the trigger going down with exactly its modifiers held.
//  - A held action ends when its trigger goes up, whatever the modifiers do meanwhile.
//  - Swallowing is balanced: a trigger whose down was swallowed has its up (and auto-repeats)
//    swallowed too, and nothing else.

public struct InputRouter {
    public private(set) var binds: [Action: [Bind]] = [:]
    /// Triggers currently held down that we swallowed, and the action each one started.
    public private(set) var swallowed: [Trigger: Action] = [:]
    /// Triggers whose action was stopped while still physically down (the tap timed out): their
    /// repeats and their up are still swallowed so the app never sees half a press.
    public private(set) var orphaned = Set<Trigger>()

    public init() {}

    public mutating func setBinds(_ b: [Action: [Bind]]) {
        binds = b
    }

    public func isHeld(_ a: Action) -> Bool { swallowed.values.contains(a) }

    public enum Edge: Equatable { case down(Action), up(Action) }

    /// Returns (swallow, edge). Repeats of a swallowed key are swallowed with no edge.
    public mutating func triggerDown(_ t: Trigger, mods: Mods, isRepeat: Bool = false) -> (Bool, Edge?) {
        if swallowed[t] != nil || orphaned.contains(t) { return (true, nil) }
        if isRepeat { return (false, nil) }
        for a in Action.allCases {
            for b in binds[a] ?? [] where b.trigger == t && modsMatch(mods, b.mods) {
                swallowed[t] = a
                return (true, .down(a))
            }
        }
        return (false, nil)
    }

    public mutating func triggerUp(_ t: Trigger) -> (Bool, Edge?) {
        if let a = swallowed.removeValue(forKey: t) { return (true, .up(a)) }
        if orphaned.remove(t) != nil { return (true, nil) }
        return (false, nil)
    }

    /// Forget everything held (pause, teardown).
    public mutating func releaseAll() -> [Action] {
        let held = Array(swallowed.values)
        swallowed.removeAll()
        orphaned.removeAll()
        return held
    }

    /// Are any keyboard keys held or still swallowed? (Mouse buttons are not keys.)
    public var holdsKeys: Bool {
        swallowed.keys.contains { if case .key = $0 { return true } else { return false } }
            || orphaned.contains { if case .key = $0 { return true } else { return false } }
    }

    /// Forget every keyboard key (held or orphaned) and return the actions they held. Secure Input
    /// (a focused password field) hides keys from every non-root process, the tap included, so their
    /// ups never come: a held zoom key would run until the field lost focus. Mouse buttons still
    /// arrive and stay held. Not orphaned: no up will come to clear it, and the next press must work.
    public mutating func releaseKeys() -> [Action] {
        var held: [Action] = []
        for (t, a) in swallowed { if case .key = t { held.append(a); swallowed[t] = nil } }
        orphaned = orphaned.filter { if case .key = $0 { return false } else { return true } }
        return held
    }

    /// Stop every held action but keep swallowing the triggers' repeats and ups (tap timeout:
    /// keys still down must not leak their auto-repeat or release into the app).
    public mutating func stopAll() -> [Action] {
        let held = Array(swallowed.values)
        orphaned.formUnion(swallowed.keys)
        swallowed.removeAll()
        return held
    }
}
