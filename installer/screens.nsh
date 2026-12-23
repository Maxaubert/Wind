; Copyright (c) 2026 Max Aubert. All rights reserved.
; Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
;
; Wind setup, the five screens.
;
; Each page is the same thing: an empty dialog, the canvas from video.nsh, and a timer. What
; differs is $Screen, which picks the overlay and decides what the clicks mean. There is not a
; single button control in this file.
;
; In plain mode (kit.nsh, plain.nsh, issue #513) every page here skips itself.
;
; Prism has a "where it goes" page with a Browse button. Wind does not, and the omission is
; deliberate: UIAccess is only granted to a signed binary in a secure location, so an install
; to D:\Apps\Wind would silently disable the elevated-window shortcuts and the desktop
; transform that the per-machine install exists to enable. The path is shown and the reason is
; given, which is more honest than a chooser whose wrong answers are quiet.
;

Function windPageStart
  ; A silent install still calls a custom page's creator, and nsDialogs::Show with nothing to
  ; show never returns: /S would hang here forever. Abort in a creator means "skip this page",
  ; which is exactly right. An update (/UPDATE) shows only the copy screen.
  ${If} ${Silent}
  ${OrIf} $Update = 1
    Abort
  ${EndIf}
  ; Plain mode (kit.nsh, plain.nsh) shows the stock pages instead; skipping here skips every
  ; picture screen that runs through this.
  ${If} $Plain = 1
    Abort
  ${EndIf}
  ; Back runs no leave function, so the page we came from may still hold its canvas: the
  ; bitmaps, the DC and the GDI+ images, one of which keeps its PNG locked. Free it here so
  ; nothing leaks and the next unpack can write (issue #263). Idempotent after a Next.
  Call WindCanvasFree
  !insertmacro HIDE_WIZARD_BUTTONS
  nsDialogs::Create 1018
  Pop $Dialog
  ${If} $Dialog == error
    !insertmacro WIND_THAW
    Abort
  ${EndIf}
  Push $Dialog
  Call WindCanvas
  Call WindPickOverlay
  Call WindDraw
  ; the first frame is in place: let the window show it (see WIND_FREEZE)
  !insertmacro WIND_THAW
  ${NSD_CreateTimer} WindTick ${TICK}
FunctionEnd

Function windPageLeave
  ${NSD_KillTimer} WindTick
  Call WindCanvasFree
FunctionEnd

; ---- 1. welcome --------------------------------------------------------------
Function windWelcomeCreate
  ${If} ${Silent}
  ${OrIf} $Plain = 1
  ${OrIf} $Update = 1
    Abort
  ${EndIf}
  ; once per run: Back returns here, and the art is already unpacked
  ${If} $ArtDir == ""
    InitPluginsDir
    !insertmacro UNPACK_MEDIA
  ${EndIf}
  StrCpy $Screen 0
  Call windPageStart
  nsDialogs::Show
FunctionEnd

; ---- 1b. licence --------------------------------------------------------------
; The terms are summarised on the screen and the full text is one click away; the box has to
; be ticked before Continue does anything. A silent install (/S) skips this page like every
; other one: whoever runs setup silently is deploying it deliberately, and LICENSE.txt lands
; next to Wind either way.
Function windLicenceCreate
  ; An update was accepted when Wind was installed.
  ${If} ${Silent}
  ${OrIf} $Update = 1
    Abort
  ${EndIf}
  StrCpy $Screen 4
  Call windPageStart
  ; NSIS leaves the keyboard focus on its Next button, hidden but still live. Space ticks the
  ; box (WindInput), and the same Space would then click that Next on key-up and leave the
  ; page the moment the box is ticked (or show the hint after an untick). The canvas is a
  ; static, which ignores keys; Enter still reaches Next through the dialog's default button.
  System::Call 'user32::SetFocus(p $Canvas)'
  nsDialogs::Show
FunctionEnd

Function windLicenceLeave
  ; Continue is dead until the box is ticked, so this is only a guard against anything that
  ; reaches Next another way (Enter, a stray WM_COMMAND). Abort keeps the page up, and the
  ; canvas and its timer with it.
  ${If} $Accepted <> 1
    ; staying on this page: undo what the click set up for leaving it
    StrCpy $Leaving 0
    !insertmacro WIND_THAW
    ; Not silently (issue #513): someone on the keyboard pressed Enter and got nothing. A
    ; message box is a real dialog, so it is also the one thing on this screen a screen
    ; reader can read. Space ticks the box (WindInput).
    MessageBox MB_ICONINFORMATION|MB_OK "To continue, accept the licence agreement: press Space or click the box.$\r$\n$\r$\nFor a setup that works with a screen reader and the keyboard, close Setup and run it again with /ACCESSIBLE."
    Abort
  ${EndIf}
  Call windPageLeave
FunctionEnd

; Opens the licence in the user's own text viewer. Through explorer.exe, like
; WIND_LAUNCH_DEELEVATED, so the viewer does not inherit setup's elevation: an elevated
; Notepad can open and save any file on the machine.
; Not from $PLUGINSDIR: an elevated NSIS locks that folder to Administrators, so the
; de-elevated viewer is refused. GetTempFileName makes a fresh, uniquely named entry in the
; user's own temp folder instead; turned into a folder, it inherits the user's access and no
; one can have planted anything at that name beforehand.
Function WindOpenLicence
  ${If} $LicenceDir == ""
    GetTempFileName $LicenceDir
    Delete $LicenceDir
    CreateDirectory $LicenceDir
    SetOutPath $LicenceDir
    File "/oname=LICENSE.txt" "..\LICENSE"
  ${EndIf}
  Exec '"$WINDIR\explorer.exe" "$LicenceDir\LICENSE.txt"'
FunctionEnd

; Tidies the viewer's copy when setup closes. A viewer reads the whole file on open, so
; one still showing it is unaffected; RMDir without /r only removes the folder once empty.
Function .onGUIEnd
  ${If} $LicenceDir != ""
    Delete "$LicenceDir\LICENSE.txt"
    RMDir $LicenceDir
  ${EndIf}
FunctionEnd

; ---- 2. setup ----------------------------------------------------------------
Function windSetupCreate
  StrCpy $Screen 1
  Call windPageStart
  nsDialogs::Show
FunctionEnd

; ---- 3. copying --------------------------------------------------------------
; MUI owns this page, and the section runs on the script thread, so nothing can call back into
; script while files are being written. This screen draws one frame and hands the motion to
; the progress bar, which Windows paints for us.
Function windCopyShow
  ; Plain mode keeps the stock page: status line, log and buttons, all readable.
  ${If} ${Silent}
  ${OrIf} $Plain = 1
    Return
  ${EndIf}
  ; An update (/UPDATE) starts here: the welcome screen that unpacks the art did not run.
  ${If} $ArtDir == ""
    InitPluginsDir
    !insertmacro UNPACK_MEDIA
  ${EndIf}
  FindWindow $R4 "#32770" "" $HWNDPARENT
  GetDlgItem $R5 $R4 1004   ; progress bar
  GetDlgItem $0 $R4 1006    ; status line, which prints nothing here
  ShowWindow $0 ${SW_HIDE}
  GetDlgItem $0 $R4 1016    ; the log
  ShowWindow $0 ${SW_HIDE}
  GetDlgItem $0 $R4 1027    ; "show details"
  ShowWindow $0 ${SW_HIDE}
  !insertmacro HIDE_WIZARD_BUTTONS

  ; MUI sizes this dialog from its own template, which is smaller than our window
  IntOp $R2 ${ART_W} * $Dpi
  IntOp $R2 $R2 / 96
  IntOp $R3 ${ART_H} * $Dpi
  IntOp $R3 $R3 / 96
  System::Call 'user32::SetWindowPos(p $R4, p 0, i 0, i 0, i $R2, i $R3, i 0x14)'

  StrCpy $Screen 2
  Push $R4
  Call WindCanvas
  StrCpy $Frame 30          ; a frame with room under the words
  Call WindPickOverlay
  Call WindDraw

  ; the progress bar: theme off, smooth on, Wind's indigo, sat on the drawn trough and raised
  ; above the canvas
  System::Call 'uxtheme::SetWindowTheme(p $R5, w "", w "")'
  System::Call 'user32::GetWindowLong(p $R5, i -16) i .r0'
  IntOp $0 $0 | 0x01        ; PBS_SMOOTH
  System::Call 'user32::SetWindowLong(p $R5, i -16, i $0)'
  SendMessage $R5 ${PBM_SETBKCOLOR} 0 ${TRACK_BG}
  SendMessage $R5 ${PBM_SETBARCOLOR} 0 ${TRACK_FG}
  !insertmacro OAT COPY_TRACK
  System::Call 'user32::SetWindowPos(p $R5, p 0, i $R0, i $R1, i $R2, i $R3, i 0x10)'
  ; NSIS calls this before it shows its own page, so thawing now would repaint the window
  ; with nothing on it: one white frame (recorded). Show the page first; NSIS's own
  ; ShowWindow right after is then a no-op.
  ShowWindow $R4 8          ; SW_SHOWNA
  !insertmacro WIND_THAW
FunctionEnd

; ---- 4. done -----------------------------------------------------------------
Function windDoneCreate
  StrCpy $Screen 3
  Call windPageStart
  nsDialogs::Show
FunctionEnd

Function windDoneLeave
  Call windPageLeave

  ; Both of these are chosen on THIS screen, which runs after the section, so the section
  ; cannot act on them and they are applied here instead. ($WantAutostart is different: it is
  ; chosen on the setup screen, before the section, so the section applies it.)
  ${If} $WantDesktop == 1
    SetShellVarContext all
    CreateShortcut "$DESKTOP\Wind.lnk" "$INSTDIR\Wind.exe"
  ${EndIf}
  ${If} $RunAfter == 1
    !insertmacro WIND_LAUNCH_DEELEVATED
  ${EndIf}
FunctionEnd
