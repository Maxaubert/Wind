# Copyright (c) 2026 Max Aubert. All rights reserved.
# Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
# What's new: CHANGELOG.md (Windows) and mac/CHANGELOG.md hold one section per version, in plain
# words for users. The release workflows put the section at the top of the release page, and a PR
# that changes an app must bring a new version with its section.
#
#   pwsh -File tools/changelog.ps1 -Notes windows|mac             # print the current version's section; exit 1 without one
#   pwsh -File tools/changelog.ps1 -Check -Base <ref> -Head <ref> # the PR gate: exit 1 with the reason
#
# The gate looks only at files that end up in an app. Docs, tests, tooling, workflows and npm package
# updates (package.json, package-lock.json) pass without a new version.
param([ValidateSet('windows', 'mac')][string]$Notes, [switch]$Check, [string]$Base, [string]$Head = 'HEAD')
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
$root = Split-Path -Parent $PSScriptRoot

$apps = [ordered]@{
    windows = @{ name = 'Wind for Windows'; log = 'CHANGELOG.md'; versionFile = 'src/version.h'
                 files = '^(src/|ui/(src|public)/|ui/index\.html$|installer/|assets/|third_party/webview2/|Wind(\.uiaccess)?\.manifest$)' }
    mac     = @{ name = 'Wind for Mac'; log = 'mac/CHANGELOG.md'; versionFile = 'mac/VERSION'
                 files = '^mac/(Sources/|assets/|ui/(src|public)/|ui/[^/]+\.html$)' }
}
$shared = '^ui-shared/src/'                      # ships in both apps; a new version of either one covers it
$never  = '(\.md|\.mjs)$|(^|/)Preview\.svelte$'  # docs, artwork scripts and dev-only preview pages

function Read-Version([string]$App, [string]$Text) {
    if ($App -eq 'mac') { return $Text.Trim() }
    ('MAJOR', 'MINOR', 'PATCH' | ForEach-Object {
        $m = [regex]::Match($Text, "#define\s+WIND_VER_$_\s+(\d+)")
        if (-not $m.Success) { throw "could not read WIND_VER_$_" }
        $m.Groups[1].Value }) -join '.'
}
# The text under "## <version>", without the heading. Empty when the section is missing or blank.
function Get-Section([string]$Text, [string]$Version) {
    $m = [regex]::Match($Text, "(?ms)^## $([regex]::Escape($Version))[ \t]*\r?\n(.*?)(?=^## |\z)")
    $m.Success ? $m.Groups[1].Value.Trim() : ''
}
function Read-At([string]$Ref, [string]$Path) {
    $t = git -C $root show "${Ref}:$Path" 2>$null
    $LASTEXITCODE -eq 0 ? ($t -join "`n") : ''
}

if ($Notes) {
    $a = $apps[$Notes]
    $v = Read-Version $Notes (Get-Content (Join-Path $root $a.versionFile) -Raw)
    $log = Join-Path $root $a.log
    $s = (Test-Path $log) ? (Get-Section (Get-Content $log -Raw) $v) : ''
    # stderr: the release workflows capture stdout (new=$(...)), so a reason on stdout would vanish.
    if (-not $s) { [Console]::Error.WriteLine("$($a.log) has no section '## $v'. Nothing is released without one."); exit 1 }
    Write-Output $s
    exit 0
}

if (-not $Check -or -not $Base) { throw 'use -Notes <app>, or -Check -Base <ref>' }
$changed = @(git -C $root diff --name-only --no-renames $Base $Head)
if ($LASTEXITCODE -ne 0) { throw "git diff $Base $Head failed" }
$changed = @($changed | Where-Object { $_ -notmatch $never })
$failures = @(); $released = @()
foreach ($app in $apps.Keys) {
    $a = $apps[$app]
    $old = Read-Version $app (Read-At $Base $a.versionFile)
    $new = Read-Version $app (Read-At $Head $a.versionFile)
    $bumped = [version]$new -gt [version]$old
    if ($bumped) { $released += $app }
    $files = @($changed | Where-Object { $_ -match $a.files })
    if ($files -and -not $bumped) {
        $failures += "$($a.name): $($files.Count) app file(s) changed (first: $($files[0])) but $($a.versionFile) is still $new. Give it a new version."
    }
    if ($bumped -and -not (Get-Section (Read-At $Head $a.log) $new)) {
        $failures += "$($a.name): $($a.log) needs a section '## $new' that says what is new."
    }
}
if (-not $released -and ($changed -match $shared)) {
    $failures += 'ui-shared/src changed. Give Windows or Mac a new version, with its section.'
}
if ($failures) { $failures | ForEach-Object { Write-Host "FAIL  $_" }; exit 1 }
Write-Host "ok    $($released ? "new version with a section: $($released -join ', ')" : 'no app change, no new version needed')"
