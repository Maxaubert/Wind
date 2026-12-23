// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
import Foundation

// A tiny test runner: Command Line Tools ship neither XCTest nor the swift-testing macros.
// `swift run wind-checks` exits 0 when every check passes.

var failures = 0
var current = ""

func expect(_ ok: Bool, file: StaticString = #fileID, line: UInt = #line) {
    if !ok { failures += 1; print("FAIL \(current) at \(file):\(line)") }
}

func run(_ name: String, _ body: () throws -> Void) {
    current = name
    do { try body() } catch { failures += 1; print("FAIL \(name): threw \(error)") }
}

if CommandLine.arguments.contains("--write-defaults") {
    do { try DefaultsFixture.write(); print("wrote \(DefaultsFixture.url.path)"); exit(0) }
    catch { print("could not write the defaults fixture: \(error)"); exit(1) }
}

let z = ZoomTests()
run("holdZoomsInAtTheBaseRate", z.holdZoomsInAtTheBaseRate)
run("releaseEasesOutThenStops", z.releaseEasesOutThenStops)
run("clampsAtMax", z.clampsAtMax)
run("zoomOutStopsAtOne", z.zoomOutStopsAtOne)
run("wheelGlidesToTarget", z.wheelGlidesToTarget)
run("bothHeldFreezes", z.bothHeldFreezes)
run("quickZoomToggles", z.quickZoomToggles)
let v = ViewTests()
run("centreClampsToScreen", v.centreClampsToScreen)
run("edgePanMovesOnlyPastTheBand", v.edgePanMovesOnlyPastTheBand)
run("stillViewHoldsThenRecentres", v.stillViewHoldsThenRecentres)
run("springConverges", v.springConverges)
run("trackTargetRejectsBogusRects", v.trackTargetRejectsBogusRects)
let l = LockTests()
run("hiddenWhileMovingLocks", l.hiddenWhileMovingLocks)
run("typingHideDoesNotLock", l.typingHideDoesNotLock)
run("hiddenButStillIsNotALock", l.hiddenButStillIsNotALock)
run("hiddenButFollowingTheHandIsNotALock", l.hiddenButFollowingTheHandIsNotALock)
let o = OwnerTests()
run("typedCaretTakesTheViewAndMouseTakesItBack", o.typedCaretTakesTheViewAndMouseTakesItBack)
run("caretWithoutAKeyIsIgnored", o.caretWithoutAKeyIsIgnored)
let b = BindTests()
run("parseAndFormat", b.parseAndFormat)
run("rules", b.rules)
run("routerHoldsAndSwallowsBalanced", b.routerHoldsAndSwallowsBalanced)
run("timeoutStopsButKeepsSwallowing", b.timeoutStopsButKeepsSwallowing)
run("upPassesWhenSystemSawDown", b.upPassesWhenSystemSawDown)
run("suspendedBindsKeepUpsBalanced", b.suspendedBindsKeepUpsBalanced)
run("bindsChangedWhileHeld", b.bindsChangedWhileHeld)
run("secureInputReleasesKeysOnly", b.secureInputReleasesKeysOnly)
run("plusKeyBinds", b.plusKeyBinds)
run("sharedRuleCases", b.sharedRuleCases)
let c = ConfigTests()
run("partialFileKeepsDefaults", c.partialFileKeepsDefaults)
run("clampsValues", c.clampsValues)
run("clampsBindCounts", c.clampsBindCounts)
run("renderScalingClampsLikeWindows", c.renderScalingClampsLikeWindows)
run("wrongTypeDropsOnlyThatKey", c.wrongTypeDropsOnlyThatKey)
run("defaultBindsAreAllValid", c.defaultBindsAreAllValid)
run("clashingBindsAreReported", c.clashingBindsAreReported)
run("secondWheelModsAlsoZoom", c.secondWheelModsAlsoZoom)
run("wheelZoomSpeedRange", c.wheelZoomSpeedRange)
let an = AnchorTests()
run("anchorFixedCentreIsTheScreenCentre", an.fixedCentreIsTheScreenCentre)
run("anchorAppliesOnlyZoomedAndNotInInspect", an.anchorAppliesOnlyZoomedAndNotInInspect)
run("anchorViewEdgeIsNoLockEvidence", an.viewEdgeIsNoLockEvidence)
run("togglesShareACombo", an.togglesShareACombo)
run("switchesTurnBindsOff", an.switchesTurnBindsOff)
let sh = ShotTests()
run("hotkeysFollowTheUsersSettings", sh.hotkeysFollowTheUsersSettings)
run("rectRoundsToNearestPoints", sh.rectRoundsToNearestPoints)
run("defaultsFixtureIsCurrent", DefaultsFixture.isCurrent)
let sat = SaturationTests()
run("caMatrixIsTheSharedMatrixTransposed", sat.caMatrixIsTheSharedMatrixTransposed)
run("saturationNeutralOnlyAt100", sat.neutralOnlyAt100)
let sf = SharedFixtureTests()
run("sharedViewMathCases", sf.viewMathCases)
run("sharedZoomControllerCases", sf.zoomControllerCases)
run("sharedViewOwnerCases", sf.viewOwnerCases)
run("sharedCaretCases", sf.caretCases)
run("sharedColorCases", sf.colorCases)
let sc = SessionColourTests()
run("plainStartResetsOnlyTheColour", sc.plainStartResetsOnlyTheColour)
run("nothingToResetWritesNothing", sc.nothingToResetWritesNothing)
run("relaunchKeepsTheColour", sc.relaunchKeepsTheColour)
let ml = MenuLayoutTests()
run("menuLayoutDefaults", ml.defaults)
run("menuLayoutLoadsFromTheFile", ml.loadsFromTheFile)
run("menuLayoutSerialiseRoundTrips", ml.serialiseRoundTrips)
run("menuLayoutSharedCases", ml.sharedCases)
let mp = MenuPanelTests()
run("menuPanelCardUnderTheIcon", mp.cardRightEdgeUnderTheIcon)
run("menuPanelClamped", mp.clampedToTheVisibleFrame)
run("menuPanelHiddenMenuBar", mp.underAHiddenMenuBar)
run("menuPanelReopenGuard", mp.reopenGuard)
run("menuPanelTickRing", mp.tickRing)
let up = UpdateTests()
run("updateVersions", up.versions)
run("updateNewestMacRelease", up.newestMacRelease)
run("updateNotes", up.notes)
run("updatePageAndAnswer", up.pageAndAnswer)
run("updateStartupStamp", up.startupStamp)
run("updateAssetDigestAndMarker", up.assetDigestAndMarker)
run("updateInstallMachine", up.installMachine)
run("updateSignatureDecision", up.signatureDecision)
run("updateLocationAndRelaunch", up.locationAndRelaunch)

print(failures == 0 ? "all checks passed" : "\(failures) check(s) failed")
exit(failures == 0 ? 0 : 1)
