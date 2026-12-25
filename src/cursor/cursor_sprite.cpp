// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#include "cursor_sprite.h"
#include "tick_span.h"   // #361: per-tick spans
#include "crosshair.h"
#include "band_window.h"
#include <cstring>
#include <cstdint>
#include <algorithm>
#include <vector>
#include <dwmapi.h>
namespace wind {

static const wchar_t* kClassName = L"WindCursorSprite";

namespace {

// The GDI scaffolding every sprite paint needs: the screen DC, a memory DC compatible with it, and
// one or two S x S 32bpp top-down DIBs (renderMaskShape draws a black and a white one on the same
// memory DC). Nothing is selected until select() is called; the first select remembers the memory
// DC's original bitmap so release() can put it back before the DIBs are deleted. release() frees
// everything (restore, DIBs newest first, memory DC, screen DC) and is safe to call twice, so a
// caller that must let go of the DCs before it calls on (refreshShape, before renderMaskShape) can
// release early and leave the destructor with nothing to do.
class DibSurface {
public:
    explicit DibSurface(int size) : size_(size) {
        screenDc_ = GetDC(nullptr);
        memDc_ = CreateCompatibleDC(screenDc_);
    }
    ~DibSurface() { release(); }
    DibSurface(const DibSurface&) = delete;
    DibSurface& operator=(const DibSurface&) = delete;

    // Creates the next DIB and returns it (nullptr on failure); *bits receives its pixels. A DIB
    // that was created is held until release() even if *bits came back null, so each caller keeps
    // its own failure test.
    HBITMAP addDib(void** bits) {
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = size_;
        bmi.bmiHeader.biHeight = -size_; // top-down DIB
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        HBITMAP dib = CreateDIBSection(screenDc_, &bmi, DIB_RGB_COLORS, bits, nullptr, 0);
        if (dib != nullptr) dibs_[count_++] = dib;
        return dib;
    }

    void select(HBITMAP dib) {
        HGDIOBJ prev = SelectObject(memDc_, dib);
        if (!selected_) { oldBmp_ = prev; selected_ = true; }
    }

    HDC dc() const { return memDc_; }

    void release() {
        if (released_) return;
        released_ = true;
        if (selected_) SelectObject(memDc_, oldBmp_);
        for (int i = count_ - 1; i >= 0; i--) DeleteObject(dibs_[i]);
        DeleteDC(memDc_);
        ReleaseDC(nullptr, screenDc_);
    }

private:
    int size_;
    HDC screenDc_ = nullptr;
    HDC memDc_ = nullptr;
    HBITMAP dibs_[2] = {};
    int count_ = 0;
    HGDIOBJ oldBmp_ = nullptr;
    bool selected_ = false;
    bool released_ = false;
};

// Pushes the S x S premultiplied pixels selected into memDc to the layered window.
void PresentLayered(HWND hwnd, HDC memDc, int S) {
    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.BlendFlags = 0;
    blend.SourceConstantAlpha = 255;
    blend.AlphaFormat = AC_SRC_ALPHA;
    SIZE size{ S, S };
    POINT srcPt{ 0, 0 };
    UpdateLayeredWindow(hwnd, nullptr, nullptr, &size, memDc, &srcPt, 0, &blend, ULW_ALPHA);
}

} // namespace

// A topmost click-through layered window that carries the Inspect crosshair, and in the legacy
// sprite session (txNativeCursor=0, issue #463) a copy of the system cursor. It is positioned in
// desktop coordinates on the look point, in the same tick that sets the fullscreen transform; the
// transform magnifies it together with the content beneath it, so sprite and view are rigidly
// locked and cannot wobble against each other.

HWND CursorSprite::makeWindow(int band, int* usedBand) {
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    // Register once and keep the atom: RegisterClassExW returns 0 on a re-register (class is
    // process-global and never unregistered), and CreateWindowInBand needs a valid atom, so cache it.
    static ATOM s_atom = 0;
    if (!s_atom) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = hInst;
        wc.lpszClassName = kClassName;
        s_atom = RegisterClassExW(&wc);
    }

    const DWORD exStyle = WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT
                        | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
    // Match the render overlay's z-band (needs UIAccess) so the crosshair draws above the shell's
    // immersive bands - the only way it can cover the magnified taskbar / Start / tray. Without it
    // the sprite is an ordinary topmost window and the shell composites over it. Undocumented, so it is loaded
    // dynamically and cascades down to band 16 then plain topmost; see band_window.h.
    *usedBand = 0;
    HWND h = wind::CreateBandedWindow(exStyle, s_atom, L"WindCursor", WS_POPUP,
                                      0, 0, kSize, kSize, hInst, band, usedBand);
    if (!h) {
        *usedBand = 0;
        h = CreateWindowExW(exStyle, kClassName, L"WindCursor", WS_POPUP,
                            0, 0, kSize, kSize, nullptr, nullptr, hInst, nullptr);
    }
    if (h) {
        // Exempt the sprite from Aero Peek, exactly like the render overlay (issue #141). Resting
        // on a taskbar thumbnail makes DWM preview that window and hide every other one, and no
        // z-band beats that: it is a compositor effect. Unexempted, the cursor showed over the
        // thumbnail and then vanished ~0.5 s later, on every hover (issue #267, owner recording).
        BOOL exPeek = TRUE;
        DwmSetWindowAttribute(h, DWMWA_EXCLUDED_FROM_PEEK, &exPeek, sizeof(exPeek));
        // Invisible to screen capture, like the real Windows pointer, which screenshots never
        // contain. Captured, the sprite was frozen into the Snipping Tool's screenshot and panned
        // with the picture (issue #269, reproduced).
        SetWindowDisplayAffinity(h, WDA_EXCLUDEFROMCAPTURE);
    }
    return h;
}

bool CursorSprite::create(int zorderBand, bool autoHigh) {
    int used = 0;
    hwndLow_ = makeWindow(zorderBand, &used);
    usedBand_ = hwndLow_ ? used : 0;
    // The band-16 twin (issue #269). Only worth having when the low window is below 16 and the
    // band is actually granted (UIAccess): a refused request falls through to plain topmost,
    // which would be a second LOW window, so that one is discarded.
    if (hwndLow_ && autoHigh && usedBand_ < kSpriteHighBand) {
        int usedHigh = 0;
        hwndHigh_ = makeWindow(kSpriteHighBand, &usedHigh);
        if (hwndHigh_ && usedHigh != kSpriteHighBand) {
            DestroyWindow(hwndHigh_);
            hwndHigh_ = nullptr;
        }
    }
    hwnd_ = hwndLow_;
    layer_ = SpriteLayer::Low;
    return hwnd_ != nullptr;
}

void CursorSprite::setLayer(SpriteLayer l) {
    if (l == layer_) return;
    HWND to = (l == SpriteLayer::High) ? hwndHigh_ : hwndLow_;
    if (!to) return;
    // A switch back before the previous one finished: the window we return to is the pending
    // one, so it must not be hidden by the next show().
    if (pendingHide_ == to) pendingHide_ = nullptr;
    HWND from = hwnd_;
    hwnd_ = to;
    layer_ = l;
    // The incoming window holds stale or no pixels: force the next refreshShape()/showCrosshair()
    // to paint it, even though the cursor handle has not changed.
    lastCursor_ = nullptr;
    crosshairMode_ = false;
    placedHwnd_ = nullptr;         // each window has its own position
    reapplyPosition();
    if (visible_) {
        visible_ = false;          // so the next show() reveals the incoming window...
        pendingHide_ = from;       // ...and only then hides this one
    }
}

// Re-evaluates the system cursor and, for shapes that can be rendered
// faithfully, repaints the layered sprite bitmap. Cursors whose single-pass
// render comes back fully transparent (no per-pixel alpha - the modern
// I-beam caret among them) are rendered with a two-pass mask/inversion
// technique instead: opaque pixels keep their color, genuinely transparent
// pixels stay transparent, and inverting pixels are inked white and given a
// black outline (see renderMaskShape). Hidden = the app hides its pointer
// (or touch suppresses it); Unsupported = the shape could not be read.
CursorSprite::ShapeStatus CursorSprite::refreshShape() {
    wind::SpanScope span(wind::kSpanSprite);
    CURSORINFO info{};
    info.cbSize = sizeof(CURSORINFO);
    if (!GetCursorInfo(&info)) return ShapeStatus::Unsupported;
    if ((info.flags & CURSOR_SHOWING) == 0) return ShapeStatus::Hidden;
    if ((info.flags & CURSOR_SUPPRESSED) != 0) return ShapeStatus::Hidden;
    if (!info.hCursor) return ShapeStatus::Hidden;   // SetCursor(NULL): hidden, with the flag still set

    static const HCURSOR s_arrow = LoadCursorW(nullptr, IDC_ARROW);   // shared handle, never freed
    const bool shownOther = lastCursor_ != nullptr && lastCursor_ != s_arrow &&
                            lastVerdict_ == ShapeStatus::Rendered;
    if (arrowSettle_.hold(info.hCursor == s_arrow, shownOther, GetTickCount64())) return lastVerdict_;

    if (info.hCursor == lastCursor_) return lastVerdict_;

    // The on-screen object for standard cursors is blanked while magnifying; render from the
    // original shape the blanker copied before blanking. A handle not in the map is an APP-CUSTOM
    // cursor (games!): it was never blanked, but the model hides the whole cursor plane via
    // MagShowSystemCursor, so we must render it ourselves too - the handle itself is a valid
    // shape source (issue #148: Foundation's cursor went unrendered and the raw cursor roamed).
    HCURSOR shapeSource = info.hCursor;
    if (originals_) {
        auto it = originals_->find(info.hCursor);
        if (it != originals_->end()) shapeSource = it->second;
    }

    HICON hIconCopy = CopyIcon((HICON)shapeSource);
    if (hIconCopy == nullptr) return ShapeStatus::Unsupported; // transient failure; don't imitate

    ICONINFO iconInfo{};
    if (!GetIconInfo(hIconCopy, &iconInfo)) {
        DestroyIcon(hIconCopy);
        return ShapeStatus::Unsupported;
    }
    // These mask/color bitmaps are owned by us once GetIconInfo returns; read the native size
    // (needed to scale DrawIconEx) and the hotspot, then free them immediately - otherwise they
    // leak every tick the cursor shape changes. Mask-only cursors report a double-height mask.
    BITMAP bm{};
    int nw = 0, nh = 0;
    if (iconInfo.hbmColor && GetObjectW(iconInfo.hbmColor, sizeof(bm), &bm)) {
        nw = bm.bmWidth; nh = bm.bmHeight;
    } else if (iconInfo.hbmMask && GetObjectW(iconInfo.hbmMask, sizeof(bm), &bm)) {
        nw = bm.bmWidth; nh = bm.bmHeight / 2;
    }
    if (iconInfo.hbmMask) DeleteObject(iconInfo.hbmMask);
    if (iconInfo.hbmColor) DeleteObject(iconInfo.hbmColor);
    // The canvas grows with the pointer (review #494: a >64 px pointer was drawn at 32 px with its
    // native hotspot); a shape over the cap scales with its hotspot (FitSpriteShape, tested).
    const SpriteShapeFit fit = FitSpriteShape(nw, nh, (int)iconInfo.xHotspot, (int)iconInfo.yHotspot, kSize);
    natW_ = fit.drawW; natH_ = fit.drawH;
    int hotX = fit.hotX * scale_;   // hotspots live in FINAL (scaled) pixels
    int hotY = fit.hotY * scale_;

    const int S = fit.canvas * scale_;
    // Released explicitly on every path below: the mask path must let go of the screen DC and DIB
    // BEFORE it calls renderMaskShape(), which makes its own.
    DibSurface surf(S);

    void* bits = nullptr;
    HBITMAP dib = surf.addDib(&bits);
    if (dib == nullptr || bits == nullptr) {
        surf.release();
        DestroyIcon(hIconCopy);
        return ShapeStatus::Unsupported;
    }
    surf.select(dib);

    // Zero the bits buffer before drawing so unpainted pixels are
    // transparent rather than whatever garbage the allocation happened to
    // contain. DrawIconEx with DI_NORMAL onto a zeroed 32bpp DIB gives
    // usable premultiplied alpha for cursors that carry their own
    // per-pixel alpha channel - this single pass is tried for every
    // cursor, regardless of whether GetIconInfo reported an hbmColor.
    // Drawn at native * scale_ so the sprite matches the zoom level.
    memset(bits, 0, (size_t)S * S * 4);
    DrawIconEx(surf.dc(), 0, 0, hIconCopy, natW_ * scale_, natH_ * scale_, 0, nullptr, DI_NORMAL);

    // Some cursors (the modern I-beam among them) report a color bitmap
    // via GetIconInfo, but that color bitmap's alpha channel is empty, so
    // the single pass above yields a fully transparent result (every
    // pixel's alpha byte is 0). Detect the all-transparent case here, by
    // output rather than by type, and fall back to the two-pass
    // mask/inversion renderer for these mask cursors.
    bool anyAlpha = false;
    uint32_t* pixels = (uint32_t*)bits;
    for (int i = 0; i < S * S; i++) {
        if ((pixels[i] & 0xFF000000u) != 0) { anyAlpha = true; break; }
    }

    if (!anyAlpha) {
        surf.release();

        DestroyIcon(iconCopy_); // destroy the previous copy we were holding
        iconCopy_ = hIconCopy;
        hotX_ = hotX;
        hotY_ = hotY;
        shapeSize_ = fit.canvas;
        lastCursor_ = info.hCursor;
        lastVerdict_ = ShapeStatus::Rendered;
        renderMaskShape();
        crosshairMode_ = false;   // the window now holds the cursor shape again
        // Same as the alpha path below (issue #229): the hotspot changed with the shape, and
        // nothing else re-places the window until the pointer moves. Missing here, a mask cursor
        // (the Snipping Tool's cross, the I-beam) sat off by the old hotspot until the first
        // move, most visibly on the band switch into the snip overlay (issue #269).
        reapplyPosition();
        return ShapeStatus::Rendered;
    }

    PresentLayered(hwnd_, surf.dc(), S);
    surf.release();

    DestroyIcon(iconCopy_); // destroy the previous copy we were holding
    iconCopy_ = hIconCopy;
    hotX_ = hotX;
    hotY_ = hotY;
    shapeSize_ = fit.canvas;
    lastCursor_ = info.hCursor;
    lastVerdict_ = ShapeStatus::Rendered;
    crosshairMode_ = false;   // the window now holds the cursor shape again
    reapplyPosition();        // the hotspot may have changed with the shape (issue #229)
    return ShapeStatus::Rendered;
}

// Two-pass mask/inversion renderer for cursors whose single-pass render came
// back fully transparent (legacy AND/XOR mask cursors, e.g. the I-beam
// caret). Draws iconCopy_ once onto an opaque black-filled DIB and once onto
// an opaque white-filled DIB: pixels where both renders agree are opaque
// color pixels; pixels that stayed background-colored (white on black bg,
// black on white bg) are transparent; pixels that inverted (black on the
// white-bg render, white on the black-bg render) are the inverting/mask pixels.
//
// An inverting pixel has no colour of its own, so the sprite replacing it must
// choose one. Sampling the background to pick black or white ink cannot be made
// stable: a mixed or mid-grey background sits near the decision threshold, so
// the caret flicks between inks as it moves, and no dead-band or hysteresis
// removes that (it only shrinks the band where it happens, and leaves the caret
// low-contrast there). Instead paint the mask pixels white and synthesise a 1px
// black outline around the shape, which is what the standard arrow cursor does.
// Contrast then comes from the outline rather than from a guess about what lies
// underneath, so the caret is legible on any background and there is no verdict
// left to oscillate.
void CursorSprite::renderMaskShape() {
    const int S = shapeSize_ * scale_;   // the shape's canvas (refreshShape sized it)
    DibSurface surf(S);

    void* blackBits = nullptr;
    void* whiteBits = nullptr;
    HBITMAP blackDib = surf.addDib(&blackBits);
    HBITMAP whiteDib = nullptr;
    if (blackDib != nullptr) whiteDib = surf.addDib(&whiteBits);
    if (blackDib == nullptr || whiteDib == nullptr) return;

    surf.select(blackDib);
    std::fill_n((uint32_t*)blackBits, (size_t)S * S, 0xFF000000u);
    DrawIconEx(surf.dc(), 0, 0, iconCopy_, natW_ * scale_, natH_ * scale_, 0, nullptr, DI_NORMAL);

    surf.select(whiteDib);
    std::fill_n((uint32_t*)whiteBits, (size_t)S * S, 0xFFFFFFFFu);
    DrawIconEx(surf.dc(), 0, 0, iconCopy_, natW_ * scale_, natH_ * scale_, 0, nullptr, DI_NORMAL);

    const uint32_t kOpaqueWhite = 0xFFFFFFFFu;   // premultiplied opaque white (the ink)
    const uint32_t kOpaqueBlack = 0xFF000000u;   // premultiplied opaque black (the outline)
    uint32_t* black = (uint32_t*)blackBits;
    uint32_t* white = (uint32_t*)whiteBits;
    // shape[i] = 1 for every opaque pixel of the cursor: a baked colour pixel, or an inverting
    // pixel we are inking white. The outline pass below dilates this, so it must be recorded
    // BEFORE the outline is drawn, or the outline would feed on itself and keep growing.
    std::vector<uint8_t> shape((size_t)S * S);   // heap: S*S is up to 256x256 (the canvas cap)
    for (int i = 0; i < S * S; i++) {
        uint32_t rgbB = black[i] & 0x00FFFFFFu;
        uint32_t rgbW = white[i] & 0x00FFFFFFu;
        if (rgbB == rgbW) {
            white[i] = rgbB | 0xFF000000u; // opaque, alpha 255, premultiplied color from either render
            shape[i] = 1;
        } else {
            int lumB = (int)(rgbB & 0xFFu) + (int)((rgbB >> 8) & 0xFFu) + (int)((rgbB >> 16) & 0xFFu);
            int lumW = (int)(rgbW & 0xFFu) + (int)((rgbW >> 8) & 0xFFu) + (int)((rgbW >> 16) & 0xFFu);
            bool inverting = lumB > lumW;
            white[i] = inverting ? kOpaqueWhite : 0u;
            shape[i] = inverting ? 1 : 0;
        }
    }

    // Outline: every transparent pixel touching the shape (8-neighbourhood) becomes opaque black.
    // One desktop pixel thick, so the fullscreen transform magnifies it in step with the ink, the
    // same way the arrow cursor's own outline scales.
    for (int y = 0; y < S; y++) {
        for (int x = 0; x < S; x++) {
            int i = y * S + x;
            if (shape[i]) continue;                  // already ink or baked colour
            bool touches = false;
            for (int dy = -1; dy <= 1 && !touches; dy++) {
                for (int dx = -1; dx <= 1 && !touches; dx++) {
                    int ny = y + dy, nx = x + dx;
                    if (ny < 0 || nx < 0 || ny >= S || nx >= S) continue;
                    if (shape[ny * S + nx]) touches = true;
                }
            }
            if (touches) white[i] = kOpaqueBlack;
        }
    }

    PresentLayered(hwnd_, surf.dc(), S);   // the white DIB is selected: it holds the result
}


// Puts the active window's top-left corner at a desktop point, only when it changes. A position-only
// UpdateLayeredWindow keeps the pixels, size and z-order and costs about 40% of the SetWindowPos it
// replaces (0.23 against 0.60 ms per call, measured 2026-12-24).
void CursorSprite::place(int x, int y) {
    if (!hwnd_ || (hwnd_ == placedHwnd_ && x == placedX_ && y == placedY_)) return;
    POINT dst{ x, y };
    const bool ok = UpdateLayeredWindow(hwnd_, nullptr, &dst, nullptr, nullptr, nullptr, 0, nullptr, 0) ||
                    SetWindowPos(hwnd_, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    placedHwnd_ = ok ? hwnd_ : nullptr;
    placedX_ = x; placedY_ = y;
}

// Moves the sprite so its hotspot sits at the given desktop point. The target is remembered:
// painting the crosshair sets a NEW hotspot, and the window must then be repositioned even though
// the target point never moved (issue #229).
void CursorSprite::moveTo(int desktopX, int desktopY) {
    wind::SpanScope span(wind::kSpanSprite);
    lastTargetX_ = desktopX; lastTargetY_ = desktopY; haveTarget_ = true;
    place(desktopX - hotX_, desktopY - hotY_);
}

// Re-applies the remembered target with the current hotspot (called after a repaint that changed
// hotX_/hotY_).
void CursorSprite::reapplyPosition() {
    if (haveTarget_) place(lastTargetX_ - hotX_, lastTargetY_ - hotY_);
}

// True if a visible, non-cloaked window overlapping the sprite sits above it in z-order - i.e. a
// popup (tray/context menu, notification flyout, always-on-top app) has been raised over us. Walks
// the windows above us (GW_HWNDPREV); when we are already on top (the common case) the first
// GetWindow returns NULL and this is one cheap syscall. Same technique as RenderEngine's
// overlayDisplaced, scoped to the sprite's own small rect. Cloaked windows (another virtual desktop)
// and non-overlapping windows are ignored so we do not thrash SetWindowPos chasing them.
bool CursorSprite::displaced() const {
    if (!hwnd_) return false;
    HWND above = GetWindow(hwnd_, GW_HWNDPREV);
    if (!above) return false;
    RECT self{};
    if (!GetWindowRect(hwnd_, &self)) return false;
    for (; above; above = GetWindow(above, GW_HWNDPREV)) {
        if (!IsWindowVisible(above)) continue;
        RECT wr, inter;
        if (!GetWindowRect(above, &wr) || !IntersectRect(&inter, &wr, &self)) continue;
        int cloaked = 0;   // asked last: it is a DWM query
        if (SUCCEEDED(DwmGetWindowAttribute(above, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked)
            continue;
        return true;
    }
    return false;
}

// Walks the z-order from the top only while it is in band 2: Windows keeps that band first, so this
// is a handful of windows. Our own (the render overlay, the MPO ghost, the sprite) do not count.
bool CursorSprite::underUiAccessWindow() const {
    RECT self{};
    if (!hwnd_ || !GetWindowRect(hwnd_, &self)) return false;
    int left = 64;   // the z-order can change under the walk: never loop on it
    for (HWND h = GetTopWindow(nullptr); h && left-- > 0; h = GetWindow(h, GW_HWNDNEXT)) {
        if (QueryWindowBand(h) != kUiAccessBand) break;
        RECT wr, inter;
        if (!IsWindowVisible(h) || !GetWindowRect(h, &wr) || !IntersectRect(&inter, &wr, &self)) continue;
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid == GetCurrentProcessId()) continue;
        int cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) continue;
        return true;
    }
    return false;
}

// Reclaim top-of-band when displaced (immediate), plus a 1s unconditional backstop that self-heals
// if the displaced check ever misses a case. A banded window stays in its band across SetWindowPos,
// so this raises us to the top of our z-band without leaving it. Not done every tick: a per-tick
// z-order SetWindowPos synchronizes with the window manager and can microstutter (the same reason
// RenderEngine gates its re-assert). Moves go through place(), which never touches the z-order.
void CursorSprite::keepOnTop() {
    if (!hwnd_ || !visible_) return;
    // Displaced-check only - NO periodic backstop: an unconditional SetWindowPos(TOPMOST) is a
    // synchronous DWM z-order transaction that hitches a fullscreen game (issue #148; same fix
    // as the render overlay's calm-topmost). The per-tick displaced() walk reclaims immediately.
    if (displaced()) {
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
}

// Paints the Inspect crosshair (shared design: BuildCrosshairBGRA, same as the render model's
// sprite) into the layered window, premultiplied for UpdateLayeredWindow. The design centers at
// texel (kSize-2)/2's center, so the hotspot is that texel: moveTo() then puts the cross center
// (within half a pixel) on the look point.
void CursorSprite::renderCrosshair() {
    const int S = bufSize();   // crosshair fills the whole (scaled) canvas: it grows with zoom too
    DibSurface surf(S);
    void* bits = nullptr;
    HBITMAP dib = surf.addDib(&bits);
    if (dib == nullptr || bits == nullptr) return;
    surf.select(dib);
    std::vector<uint32_t> px = BuildCrosshairBGRA(S, /*premultiply=*/true);
    memcpy(bits, px.data(), (size_t)S * S * 4);
    PresentLayered(hwnd_, surf.dc(), S);
}

void CursorSprite::showCrosshair() {
    wind::SpanScope span(wind::kSpanSprite);
    if (!hwnd_) return;
    if (!crosshairMode_) {
        renderCrosshair();
        crosshairMode_ = true;
        hotX_ = hotY_ = (bufSize() - 2) / 2;   // the cross centers on this texel (see BuildCrosshairBGRA)
        reapplyPosition();                     // new hotspot, same target (issue #229)
        // The window no longer holds the cursor pixels, so the next refreshShape() (Inspect off in a
        // legacy sprite session) must repaint even if the cursor HANDLE never changed.
        lastCursor_ = nullptr;
    }
    show();
}

void CursorSprite::show() {
    wind::SpanScope span(wind::kSpanSprite);
    if (!visible_) { ShowWindow(hwnd_, SW_SHOWNOACTIVATE); visible_ = true; }
    if (pendingHide_) { ShowWindow(pendingHide_, SW_HIDE); pendingHide_ = nullptr; }
}
void CursorSprite::hide() {
    wind::SpanScope span(wind::kSpanSprite);
    if (visible_) { ShowWindow(hwnd_, SW_HIDE); visible_ = false; placedHwnd_ = nullptr; }
    if (pendingHide_) { ShowWindow(pendingHide_, SW_HIDE); pendingHide_ = nullptr; }
}

void CursorSprite::destroy() {
    hide();
    if (hwndLow_)  { DestroyWindow(hwndLow_);  hwndLow_ = nullptr; }
    if (hwndHigh_) { DestroyWindow(hwndHigh_); hwndHigh_ = nullptr; }
    hwnd_ = nullptr;
    placedHwnd_ = nullptr;
    if (iconCopy_) { DestroyIcon(iconCopy_); iconCopy_ = nullptr; }
}
}
