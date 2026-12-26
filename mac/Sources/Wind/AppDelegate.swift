// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
import AppKit
import ApplicationServices
import ServiceManagement
import WindCore

final class AppDelegate: NSObject, NSApplicationDelegate, NSMenuDelegate {
    let mag = Magnifier()
    private var statusItem: NSStatusItem!
    private var pollTimer: Timer?
    private var configMTime: ConfigStamp?
    private var started = false
    private var signalSources: [DispatchSourceSignal] = []
    /// The command channel lets any process running as this user drive Wind's Accessibility-backed
    /// input, so it is compiled only into test builds (`scripts/build.sh test`, WIND_TEST_CHANNEL).
    #if WIND_TEST_CHANNEL
    private let commandChannel = true
    #else
    private let commandChannel = false
    #endif
    private var configInvalid = false        // config.json failed to parse: back it up before writing
    private var zoomShortcuts: [String] = []     // macOS Zoom shortcuts that are on (issue #1)
    private var polls = 0
    private let settingsWindow = SettingsWindowController()
    /// The panel a left click on the icon opens (MenuBarPanel.swift); a right or Ctrl click shows `contextMenu`.
    private let panel = MenuBarPanelController()
    private let contextMenu = NSMenu()
    /// When Wind last asked for a permission (a Privacy & Security pane opened, or a permission it needs
    /// missing at launch, so macOS asks): a quit soon after is likely macOS's "Quit & Reopen" after the
    /// grant, which keeps the screen colour (SessionColour, #601).
    private var permissionAskedAt: Date?
    static let keepColourMarkerKey = "keepColourQuitAt"

    func applicationDidFinishLaunching(_ n: Notification) {
        Log.info("Wind \(Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "dev") starting, pid \(getpid())")
        installSignalHandlers()
        // Without it the re-hide after macOS shows the cursor never runs (27.2.1 changed the code it checks).
        if !SkyLight.hasScoreboard { Log.error("cursor scoreboard not found on this macOS: the real cursor is not re-hidden when macOS shows it") }
        HIDGain.restoreSaved()
        Watchdog.spawn()
        Updater.cleanUpAfterUpdate()
        DrawZoom.keepMoves = { [unowned self] in panel.isOpen || settingsWindow.isOpen }
        statusItem = NSStatusBar.system.statusItem(withLength: NSStatusItem.variableLength)
        statusItem.button?.image = AppDelegate.statusIcon()
        statusItem.button?.imagePosition = .imageLeading
        statusItem.button?.toolTip = "Wind"
        // No statusItem.menu: the button's action decides between the panel (left click) and the small
        // native menu (right or Ctrl click), on mouse up like any status item.
        statusItem.button?.target = self
        statusItem.button?.action = #selector(statusClicked(_:))
        statusItem.button?.sendAction(on: [.leftMouseUp, .rightMouseUp])
        contextMenu.delegate = self
        setUpPanel()

        guard SkyLight.available else {
            alert("Wind cannot zoom on this macOS version", "The system zoom functions Wind uses were not found.")
            NSApp.terminate(nil)
            return
        }
        resetSessionColour()
        loadConfig(force: true)
        let c = mag.config                          // as loaded: the engine and cursor this run starts on
        Health.event("launch", "version=\(Updater.current) pid=\(getpid()) engine=\(c.engine) cursor=\(c.cursor) handover=\(c.handover ? 1 : 0) scoreboard=\(SkyLight.hasScoreboard ? 1 : 0) macos=\(ProcessInfo.processInfo.operatingSystemVersionString.replacingOccurrences(of: " ", with: "_"))")
        Health.start()
        mag.onQuitRequested = { NSApp.terminate(nil) }
        mag.onSessionStart = { [weak self] in self?.releaseSystemZoomOnZoomIn() }
        pollTimer = Timer.scheduledTimer(withTimeInterval: 0.25, repeats: true) { [weak self] _ in self?.poll() }
        // The first-run setup asks for the permissions itself, so macOS's own Accessibility prompt is
        // shown only when the setup is not.
        let setup = AppDelegate.needsSetup(mag.config, accessibility: AXIsProcessTrusted(),
                                           screenRecording: CGPreflightScreenCaptureAccess())
        if !AXIsProcessTrusted() || (mag.config.engine == "draw" && !CGPreflightScreenCaptureAccess()) {   // as needsSetup
            permissionAskedAt = Date()
        }
        tryStart(prompt: !setup)
        // A restart to update that did not install (the relaunch helper put this version back): Settings
        // says so, with Try again (as Windows' WindTray with --update-failed).
        let failedUpdate = Updater.takeFailedUpdate()
        if setup { showSettings(onboard: true) }
        else if let v = failedUpdate {
            #if WIND_TEST_CHANNEL
            SettingsWindowController.testOffscreen = true   // scripts/e2e_update.py: never on the owner's screen
            #endif
            showSettings(onboard: false, openUpdate: "failed:" + v)
        }
        #if !WIND_TEST_CHANNEL
        // Test builds never ask GitHub at launch: no network and no window of their own during a suite.
        DispatchQueue.main.asyncAfter(deadline: .now() + 8) { [weak self] in self?.startupUpdateCheck() }
        #endif
    }

    /// The update check at startup (as Windows' WindTray, #650): when GitHub has a newer Wind for Mac,
    /// open Settings on the update panel, because most people never open Settings. At most once a day per
    /// version (`Updater.shownKey`), never over the first-run setup, never installs anything.
    private func startupUpdateCheck() {
        Updater.check { [weak self] msg in
            guard let self, msg["status"] as? String == "available", let version = msg["version"] as? String else { return }
            if self.settingsWindow.isOnboarding || !self.mag.config.onboarded { return }
            let d = UserDefaults.standard
            guard let stamp = UpdateCheck.startupStamp(version: version, day: Updater.today(), last: d.string(forKey: Updater.shownKey)) else { return }
            d.set(stamp, forKey: Updater.shownKey)
            Log.info("update check: \(version) available, opening Settings")
            self.showSettings(onboard: false, openUpdate: "check")
        }
    }

    /// Open the first-run setup at launch: it was never finished, or a permission Wind needs is
    /// missing (Accessibility always; Screen Recording on the render engine).
    static func needsSetup(_ c: Config, accessibility: Bool, screenRecording: Bool) -> Bool {
        !c.onboarded || !accessibility || (c.engine == "draw" && !screenRecording)
    }

    /// Opening Wind again while it runs (Spotlight, Finder, the Dock, `open -a Wind`) shows Settings:
    /// a menu-bar agent has no window for macOS to bring forward, so the reopen did nothing before.
    func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows flag: Bool) -> Bool {
        let setup = AppDelegate.needsSetup(mag.config, accessibility: AXIsProcessTrusted(),
                                           screenRecording: CGPreflightScreenCaptureAccess())
        Log.info("reopened: showing \(setup ? "setup" : "Settings")")
        showSettings(onboard: setup)
        return false
    }

    func applicationWillTerminate(_ n: Notification) {
        if SessionColour.quitKeepsColour(permissionAskedAt: permissionAskedAt, now: Date()) {
            UserDefaults.standard.set(Date(), forKey: AppDelegate.keepColourMarkerKey)
            Log.info("session: quitting soon after a permission was asked for; the screen colour is kept at the next start")
        }
        mag.stop()
        HIDGain.shared.restoreNow()
        Health.summary(); Health.event("quit"); Health.flush()
        Log.info("Wind quit")
        Log.flush()                                  // lines wait up to 250 ms in memory
    }

    private func installSignalHandlers() {
        for s in [SIGTERM, SIGINT, SIGHUP] {
            signal(s, SIG_IGN)
            let src = DispatchSource.makeSignalSource(signal: s, queue: .main)
            src.setEventHandler { NSApp.terminate(nil) }
            src.resume()
            signalSources.append(src)
        }
    }

    // MARK: permission and start

    private func tryStart(prompt: Bool) {
        let opts = [kAXTrustedCheckOptionPrompt.takeUnretainedValue() as String: prompt] as CFDictionary
        guard AXIsProcessTrustedWithOptions(opts) else {
            if prompt { Log.info("waiting for Accessibility permission") }
            refreshTitle()
            return
        }
        guard mag.start() else {
            refreshTitle()
            return
        }
        started = true
        refreshTitle()
        applyMenuBarIcon()
        checkSystemZoom()
        Log.info("started; binds: " + Action.allCases.map { a in
            "\(a)=\((mag.config.binds().binds[a] ?? []).map { $0.description }.joined(separator: "|"))" }.joined(separator: " "))
    }

    private func poll() {
        if !started { tryStart(prompt: false) }
        if polls % 8 == 0 { checkSystemZoom() }
        if polls % 4 == 0 && (settingsWindow.isOpen || panel.isOpen) { refreshMacStatus() }
        if polls % 4 == 0 && settingsWindow.isOpen { settingsWindow.pushMacStatusIfChanged() }   // live permission status
        if polls % 4 == 0 { panel.pushMacStatusIfChanged() }
        polls += 1
        loadConfig(force: false)
        #if WIND_TEST_CHANNEL
        if commandChannel { runCommandFile() }
        #endif
    }

    // MARK: macOS Zoom clash (issue #1)

    private func checkSystemZoom() {
        var on = SystemZoom.shortcutsOn()
        if SystemZoom.engaged && mag.level <= 1.0001 { on.append("macOS Zoom is zoomed in") }
        if on != zoomShortcuts {
            zoomShortcuts = on
            if on.isEmpty { Log.info("macOS Zoom shortcuts: all off") }
            else { Log.info("macOS Zoom shortcuts on (they clash with Wind): \(on.joined(separator: ", "))") }
            panel.pushMacStatusIfChanged()
        }
    }

    /// Zooming in while macOS Zoom is zoomed in would magnify Wind's view twice (and on the macOS
    /// zoom engine the two fight over the view): release macOS Zoom first. Only the quick way, its
    /// own toggle shortcut; when that is off the menu's warning and fix remain.
    private func releaseSystemZoomOnZoomIn() {
        guard SystemZoom.engaged else { return }
        if SystemZoom.releaseQuickly() {
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.3) { [weak self] in
                self?.mag.reassert()                             // releasing macOS Zoom resets the shared zoom
                self?.checkSystemZoom()
            }
        } else {
            Log.error("macOS Zoom is zoomed in and its keyboard shortcuts are off: Wind cannot release it here")
        }
    }

    @objc private func turnOffSystemZoom() {
        SystemZoom.turnOffShortcuts { [weak self] ok in
            Log.info("turn off macOS Zoom shortcuts: \(ok ? "done" : "incomplete")")
            self?.mag.reassert()                                 // releasing macOS Zoom resets the shared zoom
            self?.checkSystemZoom()
            if !ok {
                self?.alert("Could not switch off every macOS Zoom shortcut",
                            "Open System Settings > Accessibility > Zoom and switch off the keyboard shortcuts, trackpad gesture and scroll gesture.")
            }
        }
    }

    // MARK: config

    /// Warmth and Brightness go back to their defaults at every plain start (#601, as on Windows);
    /// a relaunch Wind caused itself keeps them (`SessionColour.keepsColour`). Runs before the first
    /// config load, so the old colour is never applied.
    private func resetSessionColour() {
        let d = UserDefaults.standard
        let marker = d.object(forKey: AppDelegate.keepColourMarkerKey) as? Date
        d.removeObject(forKey: AppDelegate.keepColourMarkerKey)
        if SessionColour.keepsColour(arguments: CommandLine.arguments, quitMarker: marker, now: Date()) {
            Log.info("session: relaunch, screen colour kept")
            return
        }
        guard let data = try? Data(contentsOf: Paths.config), let r = SessionColour.reset(data) else { return }
        do {
            try r.data.write(to: Paths.config, options: .atomic)
            Log.info("session: screen colour reset at start (was " + r.was.keys.sorted().map { "\($0)=\(r.was[$0]!)" }.joined(separator: " ") + ")")
        } catch {
            Log.error("session: could not reset the screen colour: \(error.localizedDescription)")
        }
    }

    /// config.json's modification time, size and inode (an atomic replace gets a new one), or nil when it is
    /// missing. One stat(): the poll's fileExists + attributesOfItem, 4 times a second, also looked up the
    /// user's home folder each time (getpwuid_r; 4-7 samples in idle profiles, 2026-12-24).
    private static func configStamp() -> ConfigStamp? {
        var st = stat()
        guard stat(Paths.config.path, &st) == 0 else { return nil }
        return ConfigStamp(sec: st.st_mtimespec.tv_sec, nsec: st.st_mtimespec.tv_nsec, size: st.st_size, inode: st.st_ino)
    }
    struct ConfigStamp: Equatable { var sec: Int, nsec: Int, size: Int64, inode: UInt64 }

    private func loadConfig(force: Bool) {
        var m = AppDelegate.configStamp()
        if m == nil {
            try? Config().encoded().write(to: Paths.config, options: .atomic)
            m = AppDelegate.configStamp()
        }
        if !force && m == configMTime { return }
        configMTime = m
        do {
            var dropped: [String] = []
            let c = try Config.load(from: Data(contentsOf: Paths.config), dropped: &dropped)
            for k in dropped { Log.error("config.json: \"\(k)\" has the wrong type, using the default") }
            configInvalid = false
            mag.apply(c)
            applyMenuBarIcon()
            settingsWindow.update(c)
            panel.update(c)
            Log.info("config loaded")
        } catch {
            Log.error("config.json unreadable, keeping the previous settings: \(error.localizedDescription)")
            configInvalid = true
            if force { mag.apply(Config()) }
        }
    }

    private func saveConfig(_ edit: (inout Config) -> Void) {
        var c = mag.config
        edit(&c)
        c.clamp()
        if configInvalid {
            // Keep the user's broken file instead of silently replacing it.
            let f = DateFormatter(); f.dateFormat = "yyyyMMdd-HHmmss"
            let bad = Paths.support.appendingPathComponent("config.json.bad-\(f.string(from: Date()))")
            try? FileManager.default.copyItem(at: Paths.config, to: bad)
            Log.error("config.json was unreadable; saved it as \(bad.lastPathComponent) before writing")
            configInvalid = false
        }
        try? c.encoded().write(to: Paths.config, options: .atomic)   // a reader never sees half a file
        loadConfig(force: true)
        configMTime = AppDelegate.configStamp()
    }

    // MARK: menu bar icon, panel and menu

    /// The menu bar glyph, in one place so swapping it is one line. A template image: macOS tints it.
    /// Wind's logo strokes (the app icon's `assets/Wind.icon/Assets/wind-strokes.svg`) as an 18 pt template
    /// image, so macOS tints it for light and dark menu bars (owner's pick of three candidates, 2026-11-23).
    static let statusIconSVG = """
        <svg xmlns="http://www.w3.org/2000/svg" width="18" height="18" viewBox="0.3 0.5 16.4 16.4">\
        <g fill="none" stroke="#000" stroke-width="1.6" stroke-linecap="round" stroke-linejoin="round">\
        <path d="M2 5.5h8.5a2 2 0 1 0-2-2"/><path d="M2 9h11a2 2 0 1 1-2 2"/>\
        <path d="M2 12.5h6.5a1.7 1.7 0 1 1-1.7 1.7"/></g></svg>
        """

    static func statusIcon() -> NSImage? {
        let i = NSImage(data: Data(statusIconSVG.utf8))
            ?? NSImage(systemSymbolName: "wind", accessibilityDescription: "Wind")
        i?.size = NSSize(width: 18, height: 18)
        i?.isTemplate = true
        i?.accessibilityDescription = "Wind"
        return i
    }

    /// The icon only (owner 2026-11-23: no zoom level, no warning sign); the panel shows both. While
    /// Accessibility is missing the title says so, as before.
    private func refreshTitle() {
        statusItem.button?.title = started ? "" : " needs access"
    }

    private func setUpPanel() {
        panel.currentConfig = { [weak self] in self?.mag.config ?? Config() }
        mag.panelEscape = { [weak self] in self?.panel.escapeFromTap() ?? false }
        panel.save = { [weak self] c in self?.saveConfig { $0 = c } }
        panel.macStatus = { [weak self] in self?.macStatusDict() ?? [:] }
        panel.perf = { [weak self] in (self?.mag.level ?? 1, self?.mag.tickRing.samples ?? []) }
        panel.anchor = { [weak self] in
            guard let b = self?.statusItem.button, let w = b.window, self?.statusItem.isVisible == true else { return nil }
            return w.convertToScreen(b.convert(b.bounds, to: nil))
        }
        panel.action = { [weak self] a in
            switch a {
            case "openSettings": self?.showSettings(onboard: false)
            case "quit": NSApp.terminate(nil)
            case "openPrivacy": self?.openPrivacy()
            case "fixZoomShortcuts": self?.turnOffSystemZoom()
            default: break
            }
        }
    }

    /// Left click: the panel. Right click or Ctrl click: the native menu with the rest.
    @objc private func statusClicked(_ sender: Any?) {
        let e = NSApp.currentEvent
        if e?.type == .rightMouseUp || e?.modifierFlags.contains(.control) == true { showContextMenu() }
        else { panel.toggle() }
    }

    private func showContextMenu() {
        panel.close("menu")
        statusItem.menu = contextMenu
        statusItem.button?.performClick(nil)                 // tracks the menu under the icon, highlighted
        statusItem.menu = nil
    }

    func menuDidClose(_ menu: NSMenu) { statusItem.menu = nil }

    /// The native menu (right or Ctrl click): what the panel does not show. Rebuilt on every open.
    func menuNeedsUpdate(_ menu: NSMenu) {
        menu.removeAllItems()
        func item(_ title: String, _ action: Selector?, on: Bool = false) -> NSMenuItem {
            let i = NSMenuItem(title: title, action: action, keyEquivalent: "")
            i.target = self; i.state = on ? .on : .off
            return i
        }
        menu.addItem(item("Open at login", #selector(toggleLogin), on: SMAppService.mainApp.status == .enabled))
        menu.addItem(item("Edit settings file…", #selector(openConfig)))
        menu.addItem(item("Show log", #selector(openLog)))
        menu.addItem(item("Hide menu bar icon…", #selector(hideMenuBarIcon)))
        menu.addItem(.separator())
        menu.addItem(item("Quit Wind", #selector(quit)))
    }

    /// Permissions, macOS Zoom shortcuts, login item and log level, for Settings and the panel.
    private func macStatusDict() -> [String: Any] {
        ["accessibility": AXIsProcessTrusted(), "screenRecording": statusCache.screenRecording,
         "zoomShortcuts": zoomShortcuts, "loginItem": statusCache.loginItem, "logLevel": mag.config.logLevel]
    }

    // The screen recording and login item reads took 3-5 ms on the main thread (a TCC and a launchd round trip), once a
    // second while Settings or the menu bar panel is open: one late frame a second while zoomed (2026-12-23 swarm,
    // h-misc-1). They are read off the main thread and the pages get the cached values; a change is pushed when it lands.
    private lazy var statusCache = (screenRecording: CGPreflightScreenCaptureAccess(), loginItem: SMAppService.mainApp.status == .enabled)
    private var statusRefreshing = false
    private static let statusQueue = DispatchQueue(label: "wind.status", qos: .userInitiated)
    private func refreshMacStatus() {
        if statusRefreshing { return }
        statusRefreshing = true
        AppDelegate.statusQueue.async {
            let v = queueCPU("wind.status") { (screenRecording: CGPreflightScreenCaptureAccess(), loginItem: SMAppService.mainApp.status == .enabled) }
            DispatchQueue.main.async { [weak self] in
                guard let self else { return }
                self.statusRefreshing = false
                guard v != self.statusCache else { return }
                self.statusCache = v
                if self.settingsWindow.isOpen { self.settingsWindow.pushMacStatusIfChanged() }
                self.panel.pushMacStatusIfChanged()
            }
        }
    }

    @objc private func openSettings() { showSettings(onboard: false) }

    func showSettings(onboard: Bool, openUpdate: String = "") {
        settingsWindow.onCapture = { [weak self] on in self?.mag.bindsSuspended = on }
        settingsWindow.runningEngine = { DrawZoom.enabled ? (DrawZoom.backdrop ? "backdrop" : "draw") : "zoom" }
        settingsWindow.macStatus = { [weak self] in self?.macStatusDict() ?? [:] }
        settingsWindow.macAction = { [weak self] action, value in
            switch action {
            case "openAccessibility":
                self?.permissionAskedAt = Date()
                NSWorkspace.shared.open(URL(string: "x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility")!)
            case "openScreenRecording":
                self?.permissionAskedAt = Date()
                // The request adds Wind to the list; opened at the same moment, System Settings drew
                // the list before Wind was in it (2026-11-01). Ask first, open the pane a moment later.
                let asked = !CGPreflightScreenCaptureAccess()
                if asked { _ = CGRequestScreenCaptureAccess() }
                DispatchQueue.main.asyncAfter(deadline: .now() + (asked ? 1.0 : 0)) {
                    NSWorkspace.shared.open(URL(string: "x-apple.systempreferences:com.apple.preference.security?Privacy_ScreenCapture")!)
                }
            case "setLogin":
                let svc = SMAppService.mainApp
                do { if value == "1" { try svc.register() } else { try svc.unregister() } }
                catch { Log.error("open at login: \(error.localizedDescription)") }
                self?.statusCache.loginItem = svc.status == .enabled
            case "showLog": NSWorkspace.shared.open(Paths.log)
            case "rerunSetup": self?.showSettings(onboard: true)
            default: Log.verbose("settings: unknown mac action \(action)")
            }
        }
        settingsWindow.show(config: mag.config, save: { [weak self] c in
            self?.saveConfig { $0 = c }
        }, fixZoom: { [weak self] in self?.turnOffSystemZoom() }, onboard: onboard, openUpdate: openUpdate)
    }

    /// The icon shows while Wind lacks Accessibility whatever the setting: it is where Wind says so.
    private func applyMenuBarIcon() {
        statusItem?.isVisible = mag.config.showMenuBarIcon || !started
        if statusItem?.isVisible == false { panel.close("icon hidden") }
    }

    @objc private func hideMenuBarIcon() {
        let a = NSAlert()
        a.messageText = "Hide Wind from the menu bar?"
        a.informativeText = "Wind keeps running. To show the icon again, open Wind again (from Spotlight or Finder) and turn on Show in menu bar in Settings."
        a.addButton(withTitle: "Hide"); a.addButton(withTitle: "Cancel")
        NSApp.activate(ignoringOtherApps: true)
        guard a.runModal() == .alertFirstButtonReturn else { return }
        saveConfig { $0.showMenuBarIcon = false }
    }

    @objc private func toggleLogin() {
        let svc = SMAppService.mainApp
        do {
            if svc.status == .enabled { try svc.unregister() } else { try svc.register() }
            statusCache.loginItem = svc.status == .enabled
            Log.info("open at login: \(svc.status == .enabled ? "on" : "off")")
        } catch {
            Log.error("open at login: \(error.localizedDescription)")
            alert("Could not change Open at login", error.localizedDescription)
        }
    }

    @objc private func openConfig() { NSWorkspace.shared.open(Paths.config) }
    @objc private func openLog() { NSWorkspace.shared.open(Paths.log) }
    @objc private func openPrivacy() {
        permissionAskedAt = Date()
        NSWorkspace.shared.open(URL(string: "x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility")!)
    }
    @objc private func quit() { NSApp.terminate(nil) }

    private func alert(_ title: String, _ text: String) {
        let a = NSAlert(); a.messageText = title; a.informativeText = text; a.runModal()
    }

    #if WIND_TEST_CHANNEL
    // MARK: command channel (tests and diagnostics)

    private func runCommandFile() {
        let fm = FileManager.default
        guard fm.fileExists(atPath: Paths.command.path),
              let text = try? String(contentsOf: Paths.command, encoding: .utf8) else { return }
        try? fm.removeItem(at: Paths.command)
        for line in text.split(separator: "\n") { CommandChannel.run(String(line), self) }
        Log.flush()                                  // a script reads the log right after its command
        writeState()
    }

    /// Open Wind's own native menu (the right-click menu) for `secs` (it closes itself: the command file
    /// is not read while a menu tracks). scripts/blink_truth.py moves the pointer through it while zoomed.
    func testMenu(_ secs: Double) {
        if let f = statusItem.button?.window?.frame { Log.info(String(format: "status item at %.0f,%.0f %.0fx%.0f", f.minX, f.minY, f.width, f.height)) }
        DispatchQueue.main.async {
            let menu = self.contextMenu
            let t = Timer(timeInterval: secs, repeats: false) { _ in Log.info("test menu: closing (run loop mode \(RunLoop.current.currentMode?.rawValue ?? "?"))"); menu.cancelTracking() }
            RunLoop.main.add(t, forMode: .common)
            self.showContextMenu()
        }
    }

    /// Menu bar panel commands for scripts/e2e_menubar.py: open, close, js <base64 body>.
    func testPanel(_ w: [String]) {
        switch w.first ?? "" {
        case "open": panel.open()
        case "close": panel.close("test")
        case "js":
            guard w.count > 1, let d = Data(base64Encoded: w[1]), let body = String(data: d, encoding: .utf8) else { return }
            panel.testEval(body)
        default: break
        }
    }

    /// Settings window commands for scripts/e2e_settings.py: js <base64 body>, onboard, close, offscreen on|off.
    func testSettings(_ w: [String]) {
        switch w.first ?? "" {
        case "js":
            guard w.count > 1, let d = Data(base64Encoded: w[1]), let body = String(data: d, encoding: .utf8) else { return }
            settingsWindow.testEval(body)
        case "onboard": showSettings(onboard: true)
        case "close": settingsWindow.testClose()
        case "offscreen": SettingsWindowController.testOffscreen = w.count > 1 && w[1] == "on"
        default: showSettings(onboard: false)
        }
    }

    /// Title of the focused window of the frontmost app (tests type only into their own window).
    private func focusedWindowTitle() -> String {
        guard let app = NSWorkspace.shared.frontmostApplication else { return "" }
        let el = AXUIElementCreateApplication(app.processIdentifier)
        AXUIElementSetMessagingTimeout(el, 0.25)
        var w: CFTypeRef?, t: CFTypeRef?
        guard AXUIElementCopyAttributeValue(el, kAXFocusedWindowAttribute as CFString, &w) == .success, let w,
              AXUIElementCopyAttributeValue(w as! AXUIElement, kAXTitleAttribute as CFString, &t) == .success else { return "" }
        return (app.localizedName ?? "") + ": " + ((t as? String) ?? "")
    }

    /// Bundle id of the app that has keyboard focus, which need not be the frontmost one (Spotlight).
    private func keyFocusApp() -> String {
        let sys = AXUIElementCreateSystemWide()
        var v: CFTypeRef?
        guard AXUIElementCopyAttributeValue(sys, kAXFocusedApplicationAttribute as CFString, &v) == .success, let v else { return "" }
        var p: pid_t = 0
        AXUIElementGetPid(v as! AXUIElement, &p)
        return NSRunningApplication(processIdentifier: p)?.bundleIdentifier ?? ""
    }

    /// Wind's own screenshot selection (its own function: inline, the state literal outgrew the type checker).
    private func shotState() -> [String: Any] {
        let sh = mag.shot
        func pts(_ r: CGRect?) -> [Double] { r.map { [$0.minX, $0.minY, $0.width, $0.height] } ?? [] }
        return ["mode": "\(sh.mode)", "anchor": sh.anchor.map { [$0.x, $0.y] } ?? [], "cross": sh.cross.map { [$0.x, $0.y] } ?? [],
                "saving": sh.saving, "box": pts(sh.box), "picked": pts(sh.picked?.rect)]
    }

    func writeState() {
        let z = SkyLight.get()
        let p = Magnifier.pointer() ?? .zero
        let s: [String: Any] = [
            "started": started, "axTrusted": AXIsProcessTrusted(), "tap": mag.tapActive,
            "version": Updater.current, "bundle": Bundle.main.bundleURL.path, "pid": Int(getpid()),
            "level": mag.level, "center": [mag.currentCenter.x, mag.currentCenter.y],
            "owner": "\(mag.viewOwner)", "locked": mag.isLocked, "inspect": mag.inspect,
            "anchored": mag.anchored, "anchorEff": mag.anchorEff,
            "pointer": [p.x, p.y],
            "focusedWindow": focusedWindowTitle(), "keyFocusApp": keyFocusApp(),
            "screen": [CGDisplayBounds(CGMainDisplayID()).width, CGDisplayBounds(CGMainDisplayID()).height],
            "cursorVisible": SkyLight.cursorVisible, "look": [mag.inspectLookPoint.x, mag.inspectLookPoint.y],
            "drawn": DrawZoom.shared.visible, "windShapes": mag.windCursor.shapeChanges, "motionTap": mag.motionTapOn, "aboveOverlay": DrawZoom.ownersAboveOverlay(),
            // Visible = what the owner sees: shown by the hide count and the system cursor not Wind's
            // transparent one (read back, so a set refused over the Dock shows up as visible).
            // Shown alone = what SwiftUI hover checks (it must stay true while Wind draws the cursor).
            "realCursorVisible": SkyLight.realCursorVisible && !ClearCursor.shared.systemIsClear,
            "realCursorShown": SkyLight.realCursorVisible, "realCursorClear": ClearCursor.shared.isActive,
            "ownsCursor": SkyLight.ownsCursor,
            "clearCursorCounts": ClearCursor.shared.counts, "clearCursorPoll": ClearCursor.shared.busyCounts,
            "health": ["leaks": Health.leaksSinceLaunch, "leaking": Health.leaking, "log": Health.url.path],
            "windCursor": mag.windCursorAt.map { [$0.x, $0.y] } ?? [],
            "cursorCovered": mag.cursorCovered ?? 0, "handedOver": DrawZoom.handedOver, "drawCapturing": DrawZoom.shared.capturing,
            "drawHiddenFromCapture": DrawZoom.hiddenFromCapture, "drawFrames": DrawZoom.shared.frames, "drawCapture": DrawZoom.shared.captureCounts, "moveEvents": MoveEventProbe.state, "drawMoveDrops": ["cleared": DrawZoom.moveDrops.cleared, "swallowed": DrawZoom.moveDrops.swallowed], "queueCpuMs": QueueCPU.ms,
            "windCursorWindow": mag.windCursor.serverBounds.map { [$0.minX, $0.minY, $0.width, $0.height] } ?? [],
            "cross": mag.crosshairAt.map { [$0.x, $0.y] } ?? [],
            "shot": shotState(),
            "scaling": DrawZoom.shared.scalingState(),
            "saturation": ["pct": Saturation.shared.pct, "windows": Saturation.shared.windowIDs.map(Int.init), "covered": Saturation.shared.covered],
            "sky": z.map { ["center": [$0.center.x, $0.center.y], "scale": $0.scale, "smooth": $0.smooth] } ?? NSNull(),
            "config": (try? JSONSerialization.jsonObject(with: mag.config.encoded())) ?? NSNull(),   // what Wind runs on now
            "settings": ["open": settingsWindow.isOpen, "windowId": settingsWindow.testWindowId, "url": settingsWindow.testLoadedURL],
            "panel": panel.testState(),
            "caret": ["kind": "\(mag.caret.snapshot.kind)", "seq": mag.caret.snapshot.seq,
                      "rect": [mag.caret.snapshot.rect.l, mag.caret.snapshot.rect.t, mag.caret.snapshot.rect.r, mag.caret.snapshot.rect.b]],
        ]
        if let d = try? JSONSerialization.data(withJSONObject: s, options: [.prettyPrinted, .sortedKeys]) {
            try? d.write(to: Paths.state)
        }
    }
    #endif
}
