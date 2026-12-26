// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#if WIND_TEST_CHANNEL
import AppKit

/// Test builds only (`evcount on|off|reset`, `evprop ...`): counts the mouse-moved and drag NSEvents AppKit
/// hands Wind, per type and per target window, to find what makes the event thread busy while zoomed
/// (Wind pans from its event tap, not from NSEvents). In state.json as `moveEvents`. 2026-12-24.
/// Main thread only.
enum MoveEventProbe {
    nonisolated(unsafe) private static var monitor: Any?
    nonisolated(unsafe) private static var byType: [String: Int] = [:]
    nonisolated(unsafe) private static var byWindow: [String: Int] = [:]
    nonisolated(unsafe) private static var total = 0

    static func run(_ w: [String]) {
        switch w.first {
        case "on":
            guard monitor == nil else { return }
            monitor = NSEvent.addLocalMonitorForEvents(matching: [.mouseMoved, .leftMouseDragged, .rightMouseDragged,
                                                                  .otherMouseDragged, .mouseEntered, .mouseExited]) { e in
                MoveEventProbe.count(e); return e
            }
        case "off": if let m = monitor { NSEvent.removeMonitor(m); monitor = nil }
        default: byType = [:]; byWindow = [:]; total = 0
        }
    }

    private static func count(_ e: NSEvent) {
        total += 1
        byType["\(e.type.rawValue)", default: 0] += 1
        let win = e.window.map { "\($0.windowNumber):\(type(of: $0))" } ?? "none"
        byWindow[win, default: 0] += 1
    }

    static var state: [String: Any] { ["on": monitor != nil, "total": total, "byType": byType, "byWindow": byWindow] }
}
#endif
