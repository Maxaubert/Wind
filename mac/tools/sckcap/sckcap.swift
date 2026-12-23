// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
// sckcap <secs>: is the REAL cursor drawn on screen? Two ScreenCaptureKit streams of the main display, one with
// showsCursor and one without. Frames are paired by presentation time (the same composite), so the only
// difference left in a box at the pointer is the real cursor. Prints one line per second and a summary.
// Env: SCKCAP_DUMP=<prefix> saves the first boxes with a difference; SCKCAP_FORCE=1 also saves 2 plain pairs.
import AppKit
import CoreMedia
import ScreenCaptureKit
setvbuf(stdout, nil, _IONBF, 0)

let B = 56
struct Box { var px: [UInt8]; var p: CGPoint; var pts: CMTime }
final class Cap: NSObject, SCStreamOutput, @unchecked Sendable {
    let lock = NSLock()
    var ring: [[Box]] = [[], []]
    var pairs = 0, leaks = 0, secPairs = 0, secLeaks = 0, secMax = 0, dumped = 0, forced = 0
    var frames = [0, 0]
    let t0 = Date(); var lastSec = Date()
    let dump = ProcessInfo.processInfo.environment["SCKCAP_DUMP"]
    let forceN = ProcessInfo.processInfo.environment["SCKCAP_FORCE"] != nil ? 2 : 0
    var streams: [SCStream] = []
    var which: [ObjectIdentifier: Int] = [:]

    func stream(_ s: SCStream, didOutputSampleBuffer sb: CMSampleBuffer, of type: SCStreamOutputType) {
        guard type == .screen, let k = which[ObjectIdentifier(s)],
              let att = (CMSampleBufferGetSampleAttachmentsArray(sb, createIfNecessary: false) as? [[SCStreamFrameInfo: Any]])?.first,
              let raw = att[.status] as? Int, raw == SCFrameStatus.complete.rawValue,
              let pb = CMSampleBufferGetImageBuffer(sb) else { return }
        let p = CGEvent(source: nil)?.location ?? .zero
        CVPixelBufferLockBaseAddress(pb, .readOnly)
        let base = CVPixelBufferGetBaseAddress(pb)!.assumingMemoryBound(to: UInt8.self)
        let r = CVPixelBufferGetBytesPerRow(pb), w = CVPixelBufferGetWidth(pb), h = CVPixelBufferGetHeight(pb)
        var px = [UInt8](repeating: 0, count: B * B * 4)
        for y in 0..<B { for x in 0..<B {
            let sx = Int(p.x) - 8 + x, sy = Int(p.y) - 8 + y
            if sx < 0 || sy < 0 || sx >= w || sy >= h { continue }
            for c in 0..<4 { px[(y * B + x) * 4 + c] = base[sy * r + sx * 4 + c] }
        } }
        CVPixelBufferUnlockBaseAddress(pb, .readOnly)
        let pts = CMSampleBufferGetPresentationTimeStamp(sb)
        lock.lock(); defer { lock.unlock() }
        frames[k] += 1
        let me = Box(px: px, p: p, pts: pts)
        if let i = ring[1 - k].firstIndex(where: { $0.pts == pts && $0.p == p }) {
            let o = ring[1 - k].remove(at: i)
            let with = k == 0 ? me : o, without = k == 0 ? o : me
            var diff = 0
            for j in 0..<(B * B) {
                let a = with.px[j * 4..<j * 4 + 3], b = without.px[j * 4..<j * 4 + 3]
                if zip(a, b).reduce(0, { $0 + abs(Int($1.0) - Int($1.1)) }) > 90 { diff += 1 }
            }
            pairs += 1; secPairs += 1; secMax = max(secMax, diff)
            if diff > 30 { leaks += 1; secLeaks += 1 }
            if let d = dump, (diff > 30 && dumped < 4) || forced < forceN {
                if diff > 30 { dumped += 1 } else { forced += 1 }
                let n = dumped + forced * 100
                save(d, "with", n, with); save(d, "without", n, without)
            }
        } else {
            ring[k].append(me); if ring[k].count > 12 { ring[k].removeFirst() }
        }
        if Date().timeIntervalSince(lastSec) >= 1 {
            print(String(format: "t %.1f pairs %d leaks %d maxpx %d", Date().timeIntervalSince(t0), secPairs, secLeaks, secMax))
            secPairs = 0; secLeaks = 0; secMax = 0; lastSec = Date()
        }
    }
    func save(_ d: String, _ tag: String, _ n: Int, _ bx: Box) {
        var px = bx.px
        let cs = CGColorSpaceCreateDeviceRGB()
        guard let cx = CGContext(data: &px, width: B, height: B, bitsPerComponent: 8, bytesPerRow: B * 4, space: cs,
                                 bitmapInfo: CGImageAlphaInfo.premultipliedFirst.rawValue | CGBitmapInfo.byteOrder32Little.rawValue),
              let im = cx.makeImage() else { return }
        let rep = NSBitmapImageRep(cgImage: im)
        try? rep.representation(using: .png, properties: [:])?.write(to: URL(fileURLWithPath: "\(d)-\(n)-\(tag).png"))
    }
}

let secs = Double(CommandLine.arguments.dropFirst().first ?? "3") ?? 3
let cap = Cap()
let q = DispatchQueue(label: "cap")
Task {
    do {
        let content = try await SCShareableContent.excludingDesktopWindows(false, onScreenWindowsOnly: true)
        guard let disp = content.displays.first(where: { $0.displayID == CGMainDisplayID() }) else { print("no display"); exit(7) }
        for k in 0..<2 {
            let cfg = SCStreamConfiguration()
            cfg.width = disp.width; cfg.height = disp.height          // points: the pointer maps 1:1
            cfg.showsCursor = (k == 0)
            cfg.minimumFrameInterval = CMTime(value: 1, timescale: 60)
            cfg.pixelFormat = kCVPixelFormatType_32BGRA
            cfg.queueDepth = 6
            let s = SCStream(filter: SCContentFilter(display: disp, excludingWindows: []), configuration: cfg, delegate: nil)
            cap.which[ObjectIdentifier(s)] = k
            try s.addStreamOutput(cap, type: .screen, sampleHandlerQueue: q)
            cap.streams.append(s)
        }
        for s in cap.streams { try await s.startCapture() }
        print("ready \(disp.width)x\(disp.height)")
        try await Task.sleep(nanoseconds: UInt64(secs * 1e9))
        cap.lock.lock()
        print("total pairs \(cap.pairs) leaks \(cap.leaks) frames \(cap.frames[0])/\(cap.frames[1])")
        cap.lock.unlock()
        exit(0)
    } catch { print("error \(error)"); exit(8) }
}
RunLoop.main.run()
