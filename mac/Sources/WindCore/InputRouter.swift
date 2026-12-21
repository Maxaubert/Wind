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
//  - An up whose down reached macOS always passes (Windows #631), or the input stays held down in
//    the app. macOS saw the down when the system holds the button now (`systemHeld`: the tap reads
//    `CGEventSource.buttonState(.hidSystemState)`, the pre-event state, which a swallowed down never
//    sets; measured 2026-12-21), when the down came while binds were suspended (`passDown`), or when
//    the tap was off (timeout). Keys have no readable state, so they use the rules below.

public struct InputRouter {
    public private(set) var binds: [Action: [Bind]] = [:]
    /// Triggers currently held down that hold an action, and the action each one started. Their down
    /// was swallowed, unless they are in `passUp`.
    public private(set) var swallowed: [Trigger: Action] = [:]
    /// Triggers whose action was stopped while still physically down (the tap timed out): their
    /// repeats are still swallowed so the app never sees half a press. A button's up is swallowed
    /// unless macOS holds the button (it saw a press while the tap was off); a key's up always passes,
    /// since the tap cannot tell whether a press reached the app while it was off, and a lone key up
    /// does nothing in an app while a key stuck down types on.
    public private(set) var orphaned = Set<Trigger>()
    /// Triggers holding an action whose down reached macOS anyway (the system already held the
    /// button): their up passes too.
    public private(set) var passUp = Set<Trigger>()

    public init() {}

    public mutating func setBinds(_ b: [Action: [Bind]]) {
        binds = b
    }

    public func isHeld(_ a: Action) -> Bool { swallowed.values.contains(a) }

    public enum Edge: Equatable { case down(Action), up(Action) }

    /// Returns (swallow, edge). Repeats of a swallowed key are swallowed with no edge. `systemHeld`:
    /// macOS already holds this trigger down (it missed an up), so the down passes (Windows #494).
    public mutating func triggerDown(_ t: Trigger, mods: Mods, isRepeat: Bool = false,
                                     systemHeld: Bool = false) -> (Bool, Edge?) {
        if swallowed[t] != nil { return (true, nil) }
        if orphaned.contains(t) {
            if isRepeat { return (true, nil) }
            // A fresh press (a key that is no auto-repeat, or any button): the orphan's up was lost
            // while the tap was off. Drop it, or this press and its up would be eaten with no action.
            orphaned.remove(t)
            passUp.remove(t)
        }
        if isRepeat { return (false, nil) }
        for a in Action.allCases {
            for b in binds[a] ?? [] where b.trigger == t && modsMatch(mods, b.mods) {
                swallowed[t] = a
                if systemHeld { passUp.insert(t); return (false, .down(a)) }
                return (true, .down(a))
            }
        }
        return (false, nil)
    }

    /// A down that reaches macOS without being routed (binds suspended while Settings records a
    /// keybind). A repeat of a swallowed trigger is still swallowed; a fresh down means its earlier up
    /// went missing, so any record of the trigger is dropped (its up must now pass) and an action it
    /// still held ends.
    public mutating func passDown(_ t: Trigger, isRepeat: Bool = false) -> (Bool, Edge?) {
        if isRepeat && (swallowed[t] != nil || orphaned.contains(t)) { return (true, nil) }
        if isRepeat { return (false, nil) }
        orphaned.remove(t)
        passUp.remove(t)
        if let a = swallowed.removeValue(forKey: t) { return (false, .up(a)) }
        return (false, nil)
    }

    /// `systemHeld`: macOS holds the trigger down right now, so it saw the down and must see the up.
    public mutating func triggerUp(_ t: Trigger, systemHeld: Bool = false) -> (Bool, Edge?) {
        let sawDown = passUp.remove(t) != nil || systemHeld
        if let a = swallowed.removeValue(forKey: t) { return (!sawDown, .up(a)) }
        if orphaned.remove(t) != nil {
            if case .key = t { return (false, nil) }
            return (!sawDown, nil)
        }
        return (false, nil)
    }

    /// Forget everything held (pause, teardown).
    public mutating func releaseAll() -> [Action] {
        let held = Array(swallowed.values)
        swallowed.removeAll()
        orphaned.removeAll()
        passUp.removeAll()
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
        passUp = passUp.filter { if case .key = $0 { return false } else { return true } }
        return held
    }

    /// Stop every held action but keep swallowing the triggers' repeats (tap timeout: keys still down
    /// must not leak their auto-repeat into the app). Their ups follow the `orphaned` rules.
    public mutating func stopAll() -> [Action] {
        let held = Array(swallowed.values)
        orphaned.formUnion(swallowed.keys)
        swallowed.removeAll()
        return held
    }
}
