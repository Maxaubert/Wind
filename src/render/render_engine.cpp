// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#include "render_engine.h"
#include "com_util.h"
#include "render_shaders.h"
#include "hdr_info.h"
#include "hdr_scale.h"
#include "cursor_decode.h"
#include "crosshair.h"
#include "png_dump.h"
#include "logging.h"
#include "band_window.h"
#include "mag_host.h"   // shared Magnification-runtime refcount (both models use the API)
#include "upscale_pass.h"   // the xBR / NIS scaling filters (issue #456)
#include "dwm_watch.h"      // DwmGeneration: re-apply the overlay's exclusions after a DWM restart (#458)
#include "hlsl_compile.h"   // CompileHlsl: the one D3DCompile wrapper
#include "capture_policy.h"  // DuplRetry, CropDebt, FreshDrainContinue (pure, tested)
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <magnification.h>
#include <dwmapi.h>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <climits>
#include <cstdio>
#include <cstdarg>
#include <vector>
#include <unordered_map>
#include <wrl/client.h>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "Magnification.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "Dwmapi.lib")

namespace wind {

using Microsoft::WRL::ComPtr;

// Render-engine events route through the unified logger (category "render").
#define RLog(...) wind::Log(wind::LogLevel::Info, "render", __VA_ARGS__)

// Default compile flags; the caller owns (and releases) the returned blob.
static ID3DBlob* CompileShader(const char* src, const char* entry, const char* target) {
    return CompileHlsl(src, std::strlen(src), nullptr, entry, target, 0, "render").Detach();
}

// ---------------------------------------------------------------------------
struct RenderEngine::State {
    int sw = 0, sh = 0;
    int originX = 0, originY = 0;          // target monitor top-left in virtual-desktop pixels
    wchar_t targetDevice[32] = {};         // DXGI output DeviceName to capture ("" = first output)
    HWND hwnd = nullptr;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<IDXGISwapChain> swap;               // blt-model (layered window needs the redirection surface)
    ComPtr<ID3D11RenderTargetView> rtv;
    int lastClickX = INT_MIN, lastClickY = INT_MIN;   // skip redundant SetCursorPos
    bool parkedLastFrame = false;               // did the last renderFrame SetCursorPos? (#169)
    unsigned long long lastTopmostMs = 0;       // last HWND_TOPMOST re-assert (throttled)
    bool inBand = false;                        // created in a high z-order band (CreateWindowInBand)
    bool parked = false;                        // overlay shrunk to 1x1 while idle (see setParked)
    unsigned long dwmGenSeen = 0;               // DwmGeneration() the exclusions were applied in (#458)
    void applyExclusions();                     // capture + Peek exclusion on the overlay (DWM-held)

    // Desktop Duplication.
    ComPtr<IDXGIOutputDuplication> dupl;
    ComPtr<IDXGIOutput> waitOutput;           // target output, cached for waitVBlank (issue #148)
    ComPtr<ID3D11Texture2D> desktopCopy;      // SRV-able copy of the captured desktop (no cursor)
    ComPtr<ID3D11ShaderResourceView> desktopSRV;
    bool haveDesktop = false;
    bool freshCapture = false;   // next capture() must drain to the latest desktop frame (zoom-in)
    DuplRetry duplRetry;         // paces re-creating a duplication that keeps failing (review 2026-10-16 #21)
    bool duplNoOutput = false;   // the last recreateDupl found no output for targetDevice on our adapter
    CropDebt cropDebt;           // a cropped copy left the cache outside the view stale (review 2026-10-16 #5)
    bool quietRecreate = false;  // the next recreateDupl is a crop-debt refresh: no settle diagnostics
    LONGLONG primeQpc = 0;             // QPC at the last primeReveal() (evidence gate, issue #140)
    LONGLONG lastCopiedPresentQpc = 0; // LastPresentTime of the newest desktop frame we copied
    ComPtr<ID3D11Query> revealFence;   // event query: has the reveal frame's Present executed on the GPU?
    bool revealFenceArm    = false;    // issue the fence right after the next Present (set on activation)
    bool revealFenceIssued = false;    // End() was called; GetData is meaningful
    bool revealFenceDone   = false;    // cached S_OK so we stop polling once complete
    // Present-completion fence (issue #148): an event query issued after EVERY Present. When
    // p.gatePresent is set (zoomed over a fullscreen game), renderFrame skips the whole frame
    // (capture/draw/present) while the previous present hasn't executed on the GPU yet, so a
    // starved/saturated GPU can never block the main thread inside Present - the wedge that froze
    // input, teardown, and the cursor restore when the GPU scheduler starved our low-priority work.
    ComPtr<ID3D11Query> presentFence;
    bool presentFenceIssued = false;
    std::vector<unsigned char> metaBuf;   // reused buffer for GetFrameMoveRects/GetFrameDirtyRects
    // Diagnostics for the HDR investigation: the duplication's surface format + the output's
    // color space / bit depth (tells us whether the desktop is HDR and what we're capturing).
    UINT ddaFormat = 0;          // DXGI_FORMAT of the duplicated surface
    int  outColorSpace = -1;     // DXGI_COLOR_SPACE_TYPE of the output (12 = HDR10 G2084)
    int  outBitsPerColor = 0;
    bool wantHdrTonemap = false; // config: opt-in HDR->SDR tonemap (default off = current path)
    int  gpuPri = 0;             // config: -1 low / 0 normal / +1 high WDDM priority (issue #148)
    // Frame-perf counters (issue #148 diagnostics): CPU ms building the frame vs blocked in
    // Present, plus presented-frame and fence-gate-skip counts. Drained by debugPerf().
    double perfRenderSumMs = 0.0, perfRenderMaxMs = 0.0;
    double perfPresentSumMs = 0.0, perfPresentMaxMs = 0.0;
    int    perfFrames = 0, perfGateSkips = 0;
    bool rotated = false;        // target output is portrait (90/270); capture not supported - logged
    bool capFp16 = false;        // capturing FP16 scRGB (tonemap active)
    // OS SDR white level ("SDR content brightness") driving the tonemap scale. The user can move
    // that slider at any time and DWM re-applies the new level to our SDR overlay immediately, so a
    // cached value shows up as a brightness step on every zoom-in/out (see hdr_scale.h). Re-read on
    // each duplication rebuild (i.e. every zoom-in) and on a throttle while rendering; the 200.0
    // seed only ever shows before the first successful query.
    double sdrWhiteNits = 200.0;
    unsigned long long lastSdrWhiteMs = 0;   // throttle stamp for the live re-read
    void refreshSdrWhite();                  // re-query + fold in (keeps last known good on failure)
    DXGI_FORMAT copyFormat = DXGI_FORMAT_B8G8R8A8_UNORM;  // current desktopCopy format
    int copyW = 0, copyH = 0;                             // current desktopCopy dimensions
    bool sizeMismatchLogged = false;                      // captured surface != desktop size (M3)
    bool ensureDesktopCopy(DXGI_FORMAT fmt);  // (re)create desktopCopy+SRV to match the capture

    // Magnify pass.
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11Buffer> cb;                   // uvMin/uvMax + brightness/HDR params
    ComPtr<ID3D11SamplerState> sampLinear;
    ComPtr<ID3D11SamplerState> sampPoint;

    // Cursor pass (live OS cursor decoded to a texture; works even while hidden).
    ComPtr<ID3D11VertexShader> cvs;
    ComPtr<ID3D11PixelShader> cps;
    ComPtr<ID3D11Buffer> ccb;                  // posClip/sizeClip for the cursor quad

    // Border (edge-outline) pass: a solid-color quad pipeline reused for all four edges.
    ComPtr<ID3D11VertexShader> bvs;
    ComPtr<ID3D11PixelShader> bps;
    ComPtr<ID3D11Buffer> bcb;                  // posClip/sizeClip + rgba for the outline quad

    ComPtr<ID3D11BlendState> blend;            // alpha blend for normal cursors
    ComPtr<ID3D11BlendState> blendInvert;      // invert blend for I-beam-style cursors
    ComPtr<ID3D11Texture2D> cursorTex;         // the ACTIVE cursor's texture (an alias into the cache)
    ComPtr<ID3D11ShaderResourceView> cursorSRV;
    ComPtr<ID3D11ShaderResourceView> crosshairSRV;  // Inspect-mode crosshair sprite (48x48, built once)
    HCURSOR lastCursor = nullptr;              // re-decode only when the OS cursor changes
    int curW = 0, curH = 0, hotX = 0, hotY = 0;
    bool cursorReady = false;
    bool cursorInvert = false;                 // current cursor uses the invert blend
    bool osCursorShowing = true;               // the focused app's cursor is visible (CURSOR_SHOWING)
    // Decoded-cursor cache keyed by HCURSOR. Animated cursors (busy spinner, AppStarting) cycle a
    // fixed set of HCURSORs every frame; without a cache each frame re-did a GDI decode + a D3D
    // texture upload. The OS reuses the same handles, so this hits the cache after the first cycle.
    // Bounded (kCursorCacheMax) so a process that churns many distinct cursors can't grow unbounded.
    struct CachedCursor { ComPtr<ID3D11Texture2D> tex; ComPtr<ID3D11ShaderResourceView> srv;
                          int w=0,h=0,hotX=0,hotY=0; bool invert=false;
                          unsigned long long bornMs=0; };
    std::unordered_map<HCURSOR, CachedCursor> cursorCache;
    static constexpr size_t kCursorCacheMax = 16;
    // Staleness bound: HCURSOR values are recycled by the OS, so a cache entry (or the lastCursor
    // early-out) can silently keep drawing an old shape for a NEW cursor that got the same handle.
    // Entries older than this are re-decoded on next use - one GDI decode every few seconds at
    // worst, invisible next to the per-frame work it protects.
    static constexpr unsigned long long kCursorMaxAgeMs = 5000;
    unsigned long long lastCursorRefreshMs = 0;
    // The last handle that failed to decode or was over the size cap, so it is not re-decoded every
    // frame. Short: the failure can be transient, and the handle can be recycled.
    HCURSOR rejectedCursor = nullptr;
    unsigned long long rejectedMs = 0;
    static constexpr unsigned long long kCursorRejectRetryMs = 250;

    void updateCursorTexture(int cursorMode);  // read osCursorShowing; decode/upload only if it'll be drawn

    bool magInited = false;
    bool ready = false;
    bool deviceLost = false;                   // set when Present/AcquireNextFrame reports DEVICE_REMOVED/RESET
    unsigned long long lastRemovedPollMs = 0;  // throttle stamp for pollDeviceRemoved

    // Find the output on our D3D device's adapter whose DeviceName matches `device`. Returns an
    // AddRef'd output, or (if fallbackToFirst) output 0, or nullptr. Used to capture a specific
    // monitor and to validate a retarget before touching the window/swapchain.
    IDXGIOutput* selectOutput(const wchar_t* deviceName, bool fallbackToFirst);

    // Create the D3D11 device and everything that hangs off it (swapchain+rtv, shaders, buffers,
    // blend/sampler states, desktop-copy texture, Desktop Duplication). Shared by initialize() and
    // the device-lost recovery path so the two can't drift. The HWND must already exist.
    bool buildDeviceResources();
    bool buildPresent();          // create the blt-model swapchain + rtv
    void releasePresent();        // drop rtv + swapchain (device kept)
    bool acquireBackbufferRtv();  // (re)create rtv from the swapchain's back buffer (buffer 0)
    bool recreateDupl();
    // AcquireNextFrame -> desktopCopy (+ pointer info); handles loss/timeout. `view` is the
    // magnified source rect (desktop px, clamped to screen); `crop` enables copying only it on a
    // full-screen repaint.
    bool capture(const RECT& view, bool crop);
    // Patch only DDA's changed (dirty) rects into desktopCopy from `src` (steady-state fast path).
    // Returns false when a partial update isn't safe, so the caller does a full CopyResource. When
    // `crop` and the dirty area is a near-full repaint, copies only the parts within `view`.
    // `cropped` is set when a rect was clipped (the cache outside `view` was left as it was).
    bool copyChangedRegions(ID3D11Texture2D* src, const DXGI_OUTDUPL_FRAME_INFO& fi,
                            const RECT& view, bool crop, bool& cropped);
    void render(const RenderFrameParams& p);  // draw into the back-buffer (no Present)
    UpscalePass upscale;                      // renderScaling xBR / NIS (issue #456)
};

IDXGIOutput* RenderEngine::State::selectOutput(const wchar_t* deviceName, bool fallbackToFirst) {
    IDXGIDevice* dxgiDev = nullptr;
    if (FAILED(this->device->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgiDev))) return nullptr;
    IDXGIAdapter* adapter = nullptr;
    dxgiDev->GetAdapter(&adapter);
    SafeRelease(dxgiDev);
    if (!adapter) return nullptr;

    IDXGIOutput* match = nullptr;   // name match (preferred)
    IDXGIOutput* first = nullptr;   // output 0 (fallback)
    for (UINT i = 0; ; ++i) {
        IDXGIOutput* o = nullptr;
        if (adapter->EnumOutputs(i, &o) == DXGI_ERROR_NOT_FOUND || !o) break;
        DXGI_OUTPUT_DESC od{};
        if (deviceName && deviceName[0] && SUCCEEDED(o->GetDesc(&od)) && wcscmp(od.DeviceName, deviceName) == 0) {
            match = o;              // keep this ref; stop searching
            break;
        }
        if (i == 0) first = o;      // keep output 0 for the fallback
        else o->Release();
    }
    SafeRelease(adapter);
    if (match) { SafeRelease(first); return match; }
    if (fallbackToFirst) return first;   // may be nullptr if the adapter has no outputs
    SafeRelease(first);
    return nullptr;
}

// Re-read the OS SDR white level for the monitor we magnify and fold it into the cached value
// (a failed query keeps the last known good one). Cheap but not free (~0.007 ms of DisplayConfig
// round trip), so callers gate it: per duplication rebuild, and on a throttle while rendering.
void RenderEngine::State::refreshSdrWhite() {
    lastSdrWhiteMs = GetTickCount64();
    double queried = GetSDRWhiteNits(targetDevice);
    double next = AcceptSdrWhiteNits(queried, sdrWhiteNits);
    if (next != sdrWhiteNits) {
        RLog("refreshSdrWhite: %.1f -> %.1f nits (scale %.4f)", sdrWhiteNits, next, ScRgbScale(next));
        sdrWhiteNits = next;
    }
}

// Recreate the duplication interface (after ACCESS_LOST or first use).
void RenderEngine::State::applyExclusions() {
    // CRITICAL: exclude our own overlay from screen capture, or Desktop Duplication captures
    // our presented frame and we magnify our own output -> a feedback loop (degenerates to
    // black). WDA_EXCLUDEFROMCAPTURE (Win10 2004+) keeps the window visible on screen but
    // invisible to DDA, so we always capture the real desktop beneath it.
    SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE);
    // Exempt the overlay from Aero Peek's glass-sheet treatment (taskbar thumbnail hover shows a
    // full-screen preview). Peek is a compositor effect, not a window, so no z-order band can beat
    // it: DWM hides every window except the previewed one - including this overlay, which made the
    // preview cover the magnifier unmagnified. Excluded, the overlay stays visible during peek and
    // keeps magnifying what Desktop Duplication captures (issue #141).
    BOOL exPeek = TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_EXCLUDED_FROM_PEEK, &exPeek, sizeof(exPeek));
}

bool RenderEngine::State::recreateDupl() {
    // A restarted dwm.exe forgets the capture exclusion while win32k still reports it, so every
    // zoom then captured the overlay itself and went black until Wind restarted (#458). Re-apply it
    // here (once per zoom-in, before any frame is captured or revealed). Clear first: setting the
    // value win32k already holds may not reach the new DWM.
    if (hwnd && DwmGeneration() != dwmGenSeen) {
        dwmGenSeen = DwmGeneration();
        SetWindowDisplayAffinity(hwnd, WDA_NONE);
        applyExclusions();
        DWORD aff = 0; GetWindowDisplayAffinity(hwnd, &aff);
        RLog("dwm restarted: overlay exclusions re-applied (affinity=0x%lx)", (unsigned long)aff);
    }
    dupl.Reset();
    // A crop-debt refresh re-creates the duplication on every settle; its success diagnostics would
    // repeat the session's first ones each time, so it logs nothing (refreshSdrWhite still runs).
    const bool settle = quietRecreate;
    quietRecreate = false;
    // A retry after a failure stays quiet until it succeeds (capture() logs the failures, paced).
    const bool quiet = duplRetry.failures > 0 || settle;
    // Capture the target monitor's output (matched by device name). Only the legacy
    // single-monitor path (empty targetDevice) falls back to the first output: a NAMED monitor
    // that is not on our adapter (multi-GPU) fails, as retarget() does, rather than silently
    // capturing another monitor's pixels.
    IDXGIOutput* output = selectOutput(targetDevice, /*fallbackToFirst=*/targetDevice[0] == 0);
    duplNoOutput = output == nullptr;
    if (!output) { if (!quiet) RLog("recreateDupl: no output for targetDevice=%ls on our adapter", targetDevice); return false; }
    if (!quiet) RLog("recreateDupl: targetDevice=%ls", targetDevice[0] ? targetDevice : L"(first)");
    // Diagnostics: the output's color space + bit depth (HDR detection).
    IDXGIOutput6* output6 = nullptr;
    if (SUCCEEDED(output->QueryInterface(__uuidof(IDXGIOutput6), (void**)&output6)) && output6) {
        DXGI_OUTPUT_DESC1 od1{};
        if (SUCCEEDED(output6->GetDesc1(&od1))) {
            outColorSpace = (int)od1.ColorSpace;
            outBitsPerColor = (int)od1.BitsPerColor;
        }
        output6->Release();
    }
    // Use Windows' actual HDR-enabled flag, not the DXGI color space (some monitors stay in
    // HDR10 color space even when Windows HDR is off -> we'd wrongly tonemap SDR and dim it).
    // Matched to THIS output's device so a multiMonitor retarget answers for its own display.
    bool isHdr = GetHdrEnabled(targetDevice[0] ? targetDevice : nullptr);
    HRESULT hr = E_FAIL;
    capFp16 = false;

    // Opt-in HDR path: request FP16 scRGB (clean linear HDR) via DuplicateOutput1, so we can
    // tonemap to SDR ourselves. Falls back to plain DuplicateOutput (the working SDR path).
    if (wantHdrTonemap && isHdr) {
        IDXGIOutput5* output5 = nullptr;
        if (SUCCEEDED(output->QueryInterface(__uuidof(IDXGIOutput5), (void**)&output5)) && output5) {
            DXGI_FORMAT fmts[] = { DXGI_FORMAT_R16G16B16A16_FLOAT };
            hr = output5->DuplicateOutput1(device.Get(), 0, ARRAYSIZE(fmts), fmts, dupl.ReleaseAndGetAddressOf());
            output5->Release();
            if (SUCCEEDED(hr) && dupl) { capFp16 = true; if (!settle) RLog("recreateDupl: DuplicateOutput1 FP16 OK"); }
            else if (!quiet) RLog("recreateDupl: DuplicateOutput1 FP16 failed hr=0x%08lX", (unsigned long)hr);
        }
    }
    if (FAILED(hr)) {  // SDR, not opted in, or FP16 unavailable -> plain duplication
        IDXGIOutput1* output1 = nullptr;
        output->QueryInterface(__uuidof(IDXGIOutput1), (void**)&output1);
        if (output1) { hr = output1->DuplicateOutput(device.Get(), dupl.ReleaseAndGetAddressOf()); output1->Release(); }
        if (!quiet || (SUCCEEDED(hr) && !settle))
            RLog("recreateDupl: DuplicateOutput hr=0x%08lX capFp16=0", (unsigned long)hr);
    }
    waitOutput = output;          // keep a ref for waitVBlank (released with the device set)
    SafeRelease(output);
    if (SUCCEEDED(hr) && dupl) {
        DXGI_OUTDUPL_DESC dd{};
        dupl->GetDesc(&dd);
        ddaFormat = (UINT)dd.ModeDesc.Format;
        // A rotated (portrait 90/270) output delivers a transposed surface relative to the desktop
        // rect; our copy/UV math assumes an unrotated surface, so it would magnify garbage. We don't
        // (yet) support rotated capture - record it and log loudly so it's diagnosable rather than a
        // silent wrong image. (Landscape, the overwhelmingly common case, is Rotation IDENTITY/0.)
        rotated = (dd.Rotation == DXGI_MODE_ROTATION_ROTATE90 ||
                   dd.Rotation == DXGI_MODE_ROTATION_ROTATE270);
        // The duplication is rebuilt on every zoom-in (invalidateCapture) and on ACCESS_LOST, so
        // this is where a session picks up the current slider position before its first frame.
        if (capFp16) refreshSdrWhite();
        if (!settle) RLog("recreateDupl: ddaModeFormat=%u colorSpace=%d isHdr=%d wantTonemap=%d rotation=%d%s",
             ddaFormat, outColorSpace, (int)isHdr, (int)wantHdrTonemap, (int)dd.Rotation,
             rotated ? " (ROTATED - capture unsupported, image may be wrong)" : "");
    }
    return SUCCEEDED(hr);
}

// (Re)create desktopCopy + its SRV to match the captured frame's actual format, so
// CopyResource can never hit a format mismatch (which black-screened the magnify pass).
bool RenderEngine::State::ensureDesktopCopy(DXGI_FORMAT fmt) {
    if (desktopCopy && copyFormat == fmt && copyW == sw && copyH == sh) return true;
    // (Re)creating the copy yields a BLANK texture, so we no longer hold a valid cached desktop
    // image: force the next capture to do a full CopyResource (copyChangedRegions bails on
    // !haveDesktop) instead of patching dirty rects onto blank pixels (HDR toggle / size change).
    haveDesktop = false;
    desktopSRV.Reset();
    desktopCopy.Reset();
    D3D11_TEXTURE2D_DESC dc{};
    dc.Width = sw; dc.Height = sh; dc.MipLevels = 1; dc.ArraySize = 1;
    dc.Format = fmt; dc.SampleDesc.Count = 1;
    dc.Usage = D3D11_USAGE_DEFAULT; dc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(device->CreateTexture2D(&dc, nullptr, desktopCopy.ReleaseAndGetAddressOf()))) { RLog("ensureDesktopCopy: tex fail fmt=%u", fmt); return false; }
    if (FAILED(device->CreateShaderResourceView(desktopCopy.Get(), nullptr, desktopSRV.ReleaseAndGetAddressOf()))) { RLog("ensureDesktopCopy: srv fail fmt=%u", fmt); return false; }
    copyFormat = fmt;
    copyW = sw; copyH = sh;
    RLog("ensureDesktopCopy: format=%u size=%dx%d", (unsigned)fmt, sw, sh);
    return true;
}

// Patch only the regions DDA reports changed into desktopCopy, from the freshly acquired frame
// `src`, leaving the rest of the cached copy intact. Returns false (caller then does a full
// CopyResource) whenever a partial update isn't safe: no previous frame to patch onto, no/oversized
// metadata, any move (scroll) rects present, no dirty rects, or a rect outside the texture. Must
// run before ReleaseFrame() while `src` is still valid. A bail-out after some sub-copies is safe:
// the caller's full copy overwrites everything anyway.
bool RenderEngine::State::copyChangedRegions(ID3D11Texture2D* src, const DXGI_OUTDUPL_FRAME_INFO& fi,
                                             const RECT& view, bool crop, bool& cropped) {
    cropped = false;
    if (!haveDesktop) return false;                    // no valid previous frame to patch onto
    const UINT meta = fi.TotalMetadataBufferSize;
    if (meta == 0) return false;                       // no dirty/move metadata -> full copy
    if (metaBuf.size() < meta) metaBuf.resize(meta);
    // Move (scroll) rects reference the PREVIOUS frame's positions; we keep no move-temp, so if any
    // are present fall back to a full copy (correct + simpler; a scroll changes a lot anyway). The
    // buffer is shared with the dirty fetch below, which is fine since we only continue when there
    // are zero move rects (so the buffer is unused at that point).
    UINT moveBytes = 0;
    if (FAILED(dupl->GetFrameMoveRects(meta, reinterpret_cast<DXGI_OUTDUPL_MOVE_RECT*>(metaBuf.data()), &moveBytes)))
        return false;
    if (moveBytes > 0) return false;
    UINT dirtyBytes = 0;
    if (FAILED(dupl->GetFrameDirtyRects(meta, reinterpret_cast<RECT*>(metaBuf.data()), &dirtyBytes)))
        return false;
    const UINT n = dirtyBytes / sizeof(RECT);
    if (n == 0) return false;                          // image changed but no dirty rects -> full copy
    const RECT* rects = reinterpret_cast<const RECT*>(metaBuf.data());
    // Crop the copy to the magnified `view` ONLY on a near-full repaint (a game redrawing the whole
    // screen). Then copying just the view saves the most, and because the screen keeps fully
    // repainting, regions panned-to are dirty again next frame -> no visible staleness. Small
    // desktop changes (notifications, clocks) keep being copied in full, so panning to them later is
    // never stale. Threshold: dirty area covers > 50% of the screen. The "keeps repainting" part
    // does not hold once the screen settles (a page turn in a fullscreen viewer, Win+D), so a crop
    // leaves a debt (cropDebt): the next uncropped frame is copied in full, and capture() asks for
    // a fresh grab when the screen goes quiet first (review 2026-10-16 #5).
    long long dirtyArea = 0;
    for (UINT i = 0; i < n; ++i) {
        const RECT& r = rects[i];
        if (r.right > r.left && r.bottom > r.top)
            dirtyArea += (long long)(r.right - r.left) * (r.bottom - r.top);
    }
    const bool cropNow = crop && dirtyArea * 2 > (long long)sw * sh;
    if (cropDebt.fullCopyNow(cropNow)) return false;   // pay the debt: this frame is copied whole
    for (UINT i = 0; i < n; ++i) {
        RECT r = rects[i];
        if (cropNow) {                          // clamp to the magnified view (skip if fully outside)
            const RECT raw = r;
            if (r.left   < view.left)   r.left   = view.left;
            if (r.top    < view.top)    r.top    = view.top;
            if (r.right  > view.right)  r.right  = view.right;
            if (r.bottom > view.bottom) r.bottom = view.bottom;
            if (raw.right > raw.left && raw.bottom > raw.top && !EqualRect(&raw, &r)) cropped = true;
        }
        if (r.right <= r.left || r.bottom <= r.top) continue;          // empty (or fully outside view)
        if (r.left < 0 || r.top < 0 || r.right > sw || r.bottom > sh)  // out of range -> bail to full copy
            return false;
        D3D11_BOX box{ (UINT)r.left, (UINT)r.top, 0, (UINT)r.right, (UINT)r.bottom, 1 };
        ctx->CopySubresourceRegion(desktopCopy.Get(), 0, r.left, r.top, 0, src, 0, &box);
    }
    return true;
}

bool RenderEngine::State::capture(const RECT& view, bool crop) {
    if (!dupl) {
        // Paced (review 2026-10-16 #21): while the secure desktop is up or the output's duplication
        // slots are taken, every attempt fails. The cached frame stays on screen meanwhile.
        const unsigned long long nowMs = GetTickCount64();
        if (!duplRetry.due(nowMs)) return false;
        if (!recreateDupl()) {
            duplRetry.fail(nowMs);
            if (duplRetry.logThisFailure())
                RLog("capture: duplication unavailable (%s), failure %u, next try in %llu ms",
                     duplNoOutput ? "no output" : "DuplicateOutput failed", duplRetry.failures, duplRetry.delayMs);
            return false;
        }
        if (duplRetry.failures) RLog("capture: duplication back after %u failed tries", duplRetry.failures);
        duplRetry.reset();
    }

    // A settled desktop polls non-blocking (0 ms, 1 attempt): a static screen returns
    // WAIT_TIMEOUT immediately and we re-pan the cached copy, so panning is never gated on a
    // desktop change. (An 8 ms wait here stalled every pan frame -> microstutter.)
    //
    // A "fresh" grab (first frame ever, or a forced refresh on zoom-in) instead retries to land
    // the initial frame and then DRAINS to the most-recent frame: the first AcquireNextFrame
    // after a (re)created duplication can briefly be a transitional composite - the window
    // *underneath* the current one, before it has painted into the captured surface. Taking the
    // first frame flashed that on reveal; draining past it to the latest avoids it. Bounded:
    // once one frame is copied we only wait ~3 ms for a newer one, then stop.
    const bool fresh = freshCapture || !haveDesktop;
    freshCapture = false;
    const int firstAttempts = fresh ? 40 : 1;
    // Bound the fresh-grab wall time. Without this, a desktop that delivers no first frame makes
    // the loop wait 25 ms per attempt (~1s) on the render/main thread, stalling the whole
    // tick + input sampling on zoom-in. Normally the first AcquireNextFrame returns immediately, so
    // this only caps the pathological case; if we give up frameless, fresh stays true (haveDesktop
    // unchanged) and the next tick retries.
    // Once a frame is copied, the drain toward a newer one is bounded by time too, not only by the
    // attempt count: on a 360-500 Hz panel a new frame lands inside every 3 ms wait, which ran all
    // 40 attempts (~110 ms on the tick thread, review 2026-10-16 #36). QPC: GetTickCount64 ticks at
    // ~15.6 ms, coarser than the drain budget.
    LARGE_INTEGER qf{}, q0{}, qFirst{};
    if (fresh) { QueryPerformanceFrequency(&qf); QueryPerformanceCounter(&q0); }
    auto msSince = [&](const LARGE_INTEGER& from) {
        LARGE_INTEGER qn; QueryPerformanceCounter(&qn);
        return (double)(qn.QuadPart - from.QuadPart) * 1000.0 / (double)qf.QuadPart;
    };
    bool gotThisCall = false;
    // A settled screen with crop debt owed: ask for a fresh grab (the next capture re-creates the
    // duplication, whose first frame is the whole current desktop). The cached copy stays on screen
    // meanwhile; haveDesktop is kept so nothing goes black. Quiet means no desktop image change:
    // a timeout, or a pointer-only frame (while panning DDA keeps returning those).
    auto askCropRefresh = [&]() {
        if (fresh) return false;
        const unsigned long long nowMs = GetTickCount64();
        if (!cropDebt.refreshDue(nowMs, 250)) return false;
        cropDebt.refreshAsked(nowMs);
        dupl.Reset();
        quietRecreate = true;
        freshCapture = true;
        return true;
    };

    for (int a = 0; a < firstAttempts; ++a) {
        if (fresh && !FreshDrainContinue(gotThisCall, msSince(q0), gotThisCall ? msSince(qFirst) : 0.0))
            break;   // budget spent (no frame yet, or the drain after the first copy)
        IDXGIResource* res = nullptr;
        DXGI_OUTDUPL_FRAME_INFO fi{};
        // After a copy, only briefly seek a newer frame. A settled poll never waits.
        const DWORD to = gotThisCall ? 3 : (fresh ? FirstFrameWaitMs(msSince(q0)) : 0);
        HRESULT hr = dupl->AcquireNextFrame(to, &fi, &res);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
            SafeRelease(res);
            if (askCropRefresh()) return haveDesktop;
            if (gotThisCall) break;
            continue;
        }
        if (hr == DXGI_ERROR_ACCESS_LOST) { SafeRelease(res); dupl.Reset(); quietRecreate = false; return gotThisCall || haveDesktop; }
        if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
            SafeRelease(res); deviceLost = true; RLog("capture: device lost hr=0x%08lX", (unsigned long)hr);
            return gotThisCall || haveDesktop;
        }
        if (FAILED(hr)) { SafeRelease(res); return haveDesktop; }

        ID3D11Texture2D* tex = nullptr;
        if (res) res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex);
        // LastPresentTime == 0 means only the pointer moved (no desktop image change). We ignore
        // the OS pointer (drawn from GetCursorInfo), so the cached copy is still valid - copy
        // nothing. This keeps a busy-pointer-but-static desktop from forcing any copy at all.
        const bool desktopChanged = tex && fi.LastPresentTime.QuadPart != 0;
        if (desktopChanged) {
            // Match the copy texture to the captured format so the copy never mismatches (incl.
            // after a runtime HDR toggle changes the duplication format). The tonemap is gated on
            // capFp16, not on the format, so BGRA8 captures stay passthrough.
            D3D11_TEXTURE2D_DESC td{}; tex->GetDesc(&td);
            if (ensureDesktopCopy(td.Format) && desktopCopy) {
                // Steady state: copy only the rects DDA reports changed, so a tiny once-a-second
                // on-screen element costs a tiny copy, not a full-screen one. Fall back to a full
                // copy for fresh/zoom-in grabs, scrolling (move rects), or missing metadata.
                // A surface of another size (a rotated output hands back the transposed panel
                // surface) cannot be copied: CopyResource between different sizes is invalid and
                // leaves the copy undefined. Keep the last good frame and say so once (M3; the
                // engine pick sends rotated outputs to the transform engine).
                if (td.Width != (UINT)copyW || td.Height != (UINT)copyH) {
                    if (!sizeMismatchLogged) {
                        RLog("capture: surface %ux%u != desktop %dx%d (rotated=%d) - frame skipped",
                             td.Width, td.Height, copyW, copyH, (int)rotated);
                        sizeMismatchLogged = true;
                    }
                    SafeRelease(tex);
                    SafeRelease(res);
                    dupl->ReleaseFrame();
                    return haveDesktop;
                }
                bool cropped = false;
                if (fresh || !copyChangedRegions(tex, fi, view, crop, cropped)) {
                    ctx->CopyResource(desktopCopy.Get(), tex);
                    cropDebt.paid();
                } else if (cropped) {
                    cropDebt.noteCropped(GetTickCount64());
                }
                if (!haveDesktop)
                    RLog("capture: first frame acquiredFormat=%u copyFormat=%u capFp16=%d",
                         (unsigned)td.Format, (unsigned)copyFormat, (int)capFp16);
                haveDesktop = true;
                if (!gotThisCall) QueryPerformanceCounter(&qFirst);
                gotThisCall = true;
                lastCopiedPresentQpc = fi.LastPresentTime.QuadPart;   // when DWM composited this frame
            }
        }
        SafeRelease(tex);
        // NB: DDA's pointer position/shape (fi.PointerPosition / GetFramePointerShape) is
        // intentionally ignored - we draw the cursor from GetCursorInfo (works while hidden),
        // so the captured desktop never needs the OS pointer baked in.
        SafeRelease(res);
        dupl->ReleaseFrame();

        if (!fresh) {                     // settled desktop: the single frame is enough
            if (!desktopChanged && askCropRefresh()) return haveDesktop;   // pointer-only = quiet
            return true;
        }
        // fresh: keep looping to drain to the latest frame (the short `to` breaks us out)
    }
    return gotThisCall || haveDesktop;   // no frame within budget; keep whatever we had
}

// The overlay must pass clicks through to the apps beneath. Cross-process click-through is
// provided by the window's WS_EX_LAYERED | WS_EX_TRANSPARENT styles; this HTTRANSPARENT
// hit-test is belt-and-braces (WS_EX_TRANSPARENT alone proved insufficient cross-process).
static LRESULT CALLBACK OverlayProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCHITTEST) return HTTRANSPARENT;
    return DefWindowProcW(h, m, w, l);
}

RenderEngine::RenderEngine() : s_(new State()) {}
RenderEngine::~RenderEngine() { shutdown(); delete s_; s_ = nullptr; }
bool RenderEngine::ready() const { return s_ && s_->ready; }
bool RenderEngine::deviceLost() const { return s_ && s_->deviceLost; }

void RenderEngine::pollDeviceRemoved() {
    if (!s_ || !s_->ready || s_->deviceLost || !s_->device) return;
    const unsigned long long now = GetTickCount64();
    if (now - s_->lastRemovedPollMs < 250) return;   // called every loop pass; 4 Hz is plenty
    s_->lastRemovedPollMs = now;
    const HRESULT hr = s_->device->GetDeviceRemovedReason();
    if (FAILED(hr)) { s_->deviceLost = true; RLog("poll: device removed hr=0x%08lX", (unsigned long)hr); }
}

bool RenderEngine::parkedLastFrame() const { return s_ && s_->parkedLastFrame; }

bool RenderEngine::recoverDeviceLost() {
    if (!s_ || !s_->hwnd) return false;
    // Release every device-dependent resource (the old device is dead), then rebuild the whole set
    // against a fresh device. The HWND, monitor geometry, and zoom state are untouched. Cursor state
    // is reset so updateCursorTexture re-uploads against the new device on the next frame.
    s_->ready = false;
    s_->dupl.Reset();
    s_->waitOutput.Reset();
    s_->desktopCopy.Reset(); s_->desktopSRV.Reset();
    s_->cursorTex.Reset(); s_->cursorSRV.Reset(); s_->cursorReady = false; s_->lastCursor = nullptr;
    s_->crosshairSRV.Reset();   // device-dependent; rebuilt in buildDeviceResources
    s_->presentFence.Reset(); s_->presentFenceIssued = false;
    s_->revealFence.Reset();
    s_->cursorCache.clear();   // cached cursor textures belong to the dead device
    s_->upscale.reset();       // the scaling filters' shaders and timers
    s_->vs.Reset(); s_->ps.Reset(); s_->cvs.Reset(); s_->cps.Reset();
    s_->cb.Reset(); s_->ccb.Reset();
    s_->bvs.Reset(); s_->bps.Reset(); s_->bcb.Reset();
    s_->blend.Reset(); s_->blendInvert.Reset(); s_->sampLinear.Reset(); s_->sampPoint.Reset();
    s_->releasePresent();              // rtv + swapchain
    s_->ctx.Reset(); s_->device.Reset();
    s_->haveDesktop = false; s_->freshCapture = true;
    if (!s_->buildDeviceResources()) { RLog("recoverDeviceLost: rebuild failed (will retry)"); return false; }
    ShowWindow(s_->hwnd, SW_SHOWNOACTIVATE);   // re-show in case the swapchain recreate hid it
    s_->ready = true;
    invalidateCapture();   // back at 1x: no duplication until the next render session (see initialize)
    RLog("recoverDeviceLost: rebuilt OK");
    return true;
}

void RenderEngine::debugHdr(unsigned& ddaFormat, int& colorSpace, int& bitsPerColor) const {
    ddaFormat = s_->ddaFormat; colorSpace = s_->outColorSpace; bitsPerColor = s_->outBitsPerColor;
}
void RenderEngine::debugPerf(double& renderSumMs, double& renderMaxMs,
                             double& presentSumMs, double& presentMaxMs,
                             int& frames, int& gateSkips, bool reset) {
    renderSumMs = s_->perfRenderSumMs;   renderMaxMs = s_->perfRenderMaxMs;
    presentSumMs = s_->perfPresentSumMs; presentMaxMs = s_->perfPresentMaxMs;
    frames = s_->perfFrames; gateSkips = s_->perfGateSkips;
    if (reset) {
        s_->perfRenderSumMs = s_->perfRenderMaxMs = 0.0;
        s_->perfPresentSumMs = s_->perfPresentMaxMs = 0.0;
        s_->perfFrames = 0; s_->perfGateSkips = 0;
    }
}

bool RenderEngine::initialize(const MonitorTarget& monitor, int zorderBand, bool hdrTonemap,
                              int gpuPriority) {
    const int screenW = monitor.w, screenH = monitor.h;
    s_->sw = screenW;
    s_->sh = screenH;
    s_->originX = monitor.x;
    s_->originY = monitor.y;
    lstrcpynW(s_->targetDevice, monitor.device, 32);   // "" = first output (legacy path)
    s_->wantHdrTonemap = hdrTonemap;   // read before recreateDupl decides the capture format
    s_->gpuPri = gpuPriority;          // read in buildPresent (device (re)build applies it)
    RLog("=== initialize device=%ls origin=(%d,%d) size=%dx%d band=%d hdrTonemap=%d gpuPri=%d ===",
         s_->targetDevice, monitor.x, monitor.y, screenW, screenH, zorderBand, (int)hdrTonemap,
         gpuPriority);

    // --- Overlay window: fullscreen, borderless, topmost, click-through, no-activate ---
    static const wchar_t* kClass = L"WindRenderOverlay";
    WNDCLASSW wc{};
    wc.lpfnWndProc = OverlayProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kClass;
    wc.hCursor = nullptr;            // we draw our own; never set an arrow on this window
    ATOM atom = RegisterClassW(&wc);
    // WS_EX_LAYERED is required for true cross-process click-through (WS_EX_TRANSPARENT +
    // HTTRANSPARENT alone only forwards to same-thread windows, so clicks to other apps were
    // being eaten). The blt-model swapchain composites through this layered window's redirection
    // surface (LWA_ALPHA 255 = fully opaque). A DirectComposition flip-model present was tried
    // twice (#11, #69) and abandoned: it tears on a VRR display and droops to the VRR-floated
    // composite rate when forced onto DwmFlush, so blt is the only present path.
    const DWORD exStyle = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST |
                          WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
    s_->hwnd = nullptr;
    // Higher z-band (needs UIAccess) so we draw above the shell's immersive bands - the only
    // way an overlay can cover the Start menu / taskbar / tray flyouts, and (band 17, issue #162)
    // the Snipping Tool capture overlay. Undocumented, so it is loaded dynamically and cascades
    // down to band 16 and then to a normal topmost window; see band_window.h.
    int usedBand = 0;
    s_->hwnd = wind::CreateBandedWindow(exStyle, atom, L"Wind Magnifier", WS_POPUP,
                                        monitor.x, monitor.y, screenW, screenH, wc.hInstance,
                                        zorderBand, &usedBand);
    if (s_->hwnd) s_->inBand = true;
    if (zorderBand > 0 && usedBand != zorderBand) {
        RLog("initialize: z-band %d unavailable, using %d", zorderBand, usedBand);
    }
    if (!s_->hwnd) {
        s_->hwnd = CreateWindowExW(exStyle, kClass, L"Wind Magnifier", WS_POPUP,
                                   monitor.x, monitor.y, screenW, screenH, nullptr, nullptr,
                                   wc.hInstance, nullptr);
    }
    if (!s_->hwnd) { RLog("initialize: CreateWindow failed gle=%lu", (unsigned long)GetLastError()); return false; }
    s_->dwmGenSeen = DwmGeneration();
    s_->applyExclusions();

    if (!s_->buildDeviceResources()) return false;

    // Show the window now (invisible at alpha 0). It stays shown for the process lifetime; the
    // overlay is transparent + click-through + capture-excluded + no-activate, so an always-on
    // invisible window doesn't interfere with apps or games beneath it.
    ShowWindow(s_->hwnd, SW_SHOWNOACTIVATE);
    // ...but parked at 1x1 until the first zoom. Shown-and-fullscreen from startup is what kept a
    // fullscreen game DWM-composited for its whole session while Wind merely sat idle (setParked).
    setParked(true);

    s_->ready = true;
    // The duplication exists only during a render session: DWM services a live one, and it takes one
    // of the output's limited slots from recorders. buildDeviceResources creates it only as a probe
    // (missing output, HDR diagnostics); capture() re-creates it on demand.
    invalidateCapture();
    return true;
}

// Build the D3D11 device + all device-dependent resources. Extracted from initialize() so the
// device-lost recovery path rebuilds exactly the same set. Assumes s_->hwnd already exists and the
// geometry (sw/sh/origin/targetDevice/wantHdrTonemap) is set.
bool RenderEngine::State::buildDeviceResources() {
    // --- D3D11 device ---
    D3D_FEATURE_LEVEL got{};
    const D3D_FEATURE_LEVEL want[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT, want, 2, D3D11_SDK_VERSION,
        device.ReleaseAndGetAddressOf(), &got, ctx.ReleaseAndGetAddressOf());
    if (FAILED(hr)) { RLog("buildDeviceResources: D3D11CreateDevice failed hr=0x%08lX", (unsigned long)hr); return false; }

    if (!buildPresent()) { RLog("buildDeviceResources: buildPresent failed"); return false; }

    // --- Desktop copy texture (SRV-able; DDA frames are copied into this). Starts BGRA8;
    //     capture() re-creates it to match the acquired format (e.g. FP16 scRGB on HDR). ---
    if (!ensureDesktopCopy(DXGI_FORMAT_B8G8R8A8_UNORM)) { RLog("buildDeviceResources: ensureDesktopCopy failed"); return false; }

    // --- Magnify shader pipeline ---
    ID3DBlob* vsb = CompileShader(kMagHLSL, "VSMain", "vs_5_0");
    ID3DBlob* psb = CompileShader(kMagHLSL, "PSMain", "ps_5_0");
    if (!vsb || !psb) { RLog("buildDeviceResources: magnify shader compile failed"); SafeRelease(vsb); SafeRelease(psb); return false; }
    hr = device->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, vs.ReleaseAndGetAddressOf());
    HRESULT hr2 = device->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, ps.ReleaseAndGetAddressOf());
    SafeRelease(vsb); SafeRelease(psb);
    if (FAILED(hr) || FAILED(hr2)) { RLog("buildDeviceResources: magnify shader create failed hr=0x%08lX hr2=0x%08lX", (unsigned long)hr, (unsigned long)hr2); return false; }

    D3D11_BUFFER_DESC cbd{};
    cbd.ByteWidth = sizeof(MagCB);
    cbd.Usage = D3D11_USAGE_DEFAULT;
    cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(device->CreateBuffer(&cbd, nullptr, cb.ReleaseAndGetAddressOf()))) { RLog("buildDeviceResources: CreateBuffer(magnify cb) failed"); return false; }

    // --- Cursor shader pipeline ---
    ID3DBlob* cvsb = CompileShader(kCursorHLSL, "VSMain", "vs_5_0");
    ID3DBlob* cpsb = CompileShader(kCursorHLSL, "PSMain", "ps_5_0");
    if (!cvsb || !cpsb) { RLog("buildDeviceResources: cursor shader compile failed"); SafeRelease(cvsb); SafeRelease(cpsb); return false; }
    HRESULT hr3 = device->CreateVertexShader(cvsb->GetBufferPointer(), cvsb->GetBufferSize(), nullptr, cvs.ReleaseAndGetAddressOf());
    HRESULT hr4 = device->CreatePixelShader(cpsb->GetBufferPointer(), cpsb->GetBufferSize(), nullptr, cps.ReleaseAndGetAddressOf());
    SafeRelease(cvsb); SafeRelease(cpsb);
    if (FAILED(hr3) || FAILED(hr4)) { RLog("buildDeviceResources: cursor shader create failed hr3=0x%08lX hr4=0x%08lX", (unsigned long)hr3, (unsigned long)hr4); return false; }

    D3D11_BUFFER_DESC ccbd{};
    ccbd.ByteWidth = sizeof(CursorCB);   // quad placement + the colour filter (issue #288)
    ccbd.Usage = D3D11_USAGE_DEFAULT;
    ccbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(device->CreateBuffer(&ccbd, nullptr, ccb.ReleaseAndGetAddressOf()))) { RLog("buildDeviceResources: CreateBuffer(cursor cb) failed"); return false; }

    // --- Border (edge-outline) shader pipeline ---
    ID3DBlob* bvsb = CompileShader(kBorderHLSL, "VSMain", "vs_5_0");
    ID3DBlob* bpsb = CompileShader(kBorderHLSL, "PSMain", "ps_5_0");
    if (!bvsb || !bpsb) { RLog("buildDeviceResources: border shader compile failed"); SafeRelease(bvsb); SafeRelease(bpsb); return false; }
    HRESULT hr5 = device->CreateVertexShader(bvsb->GetBufferPointer(), bvsb->GetBufferSize(), nullptr, bvs.ReleaseAndGetAddressOf());
    HRESULT hr6 = device->CreatePixelShader(bpsb->GetBufferPointer(), bpsb->GetBufferSize(), nullptr, bps.ReleaseAndGetAddressOf());
    SafeRelease(bvsb); SafeRelease(bpsb);
    if (FAILED(hr5) || FAILED(hr6)) { RLog("buildDeviceResources: border shader create failed hr5=0x%08lX hr6=0x%08lX", (unsigned long)hr5, (unsigned long)hr6); return false; }

    D3D11_BUFFER_DESC bcbd{};
    bcbd.ByteWidth = 32;   // float2 posClip + float2 sizeClip + float4 color
    bcbd.Usage = D3D11_USAGE_DYNAMIC;             // updated per-edge in a loop -> Map(WRITE_DISCARD)
    bcbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE; //   (a bound DEFAULT cb dropped edges; see the draw loop)
    bcbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(device->CreateBuffer(&bcbd, nullptr, bcb.ReleaseAndGetAddressOf()))) { RLog("buildDeviceResources: CreateBuffer(border cb) failed"); return false; }

    D3D11_BLEND_DESC bd{};
    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(device->CreateBlendState(&bd, blend.ReleaseAndGetAddressOf()))) { RLog("buildDeviceResources: CreateBlendState(alpha) failed"); return false; }

    // Invert blend for I-beam-style cursors: result = src*(1-dest) + dest*(1-src). A white
    // glyph pixel (src=1) becomes 1-dest (inverts the background); black (src=0) leaves dest.
    D3D11_BLEND_DESC ib{};
    ib.RenderTarget[0].BlendEnable = TRUE;
    ib.RenderTarget[0].SrcBlend = D3D11_BLEND_INV_DEST_COLOR;
    ib.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_COLOR;
    ib.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    ib.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
    ib.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
    ib.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    ib.RenderTarget[0].RenderTargetWriteMask =
        D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
    if (FAILED(device->CreateBlendState(&ib, blendInvert.ReleaseAndGetAddressOf()))) { RLog("buildDeviceResources: CreateBlendState(invert) failed"); return false; }

    D3D11_SAMPLER_DESC samp{};
    samp.AddressU = samp.AddressV = samp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    samp.ComparisonFunc = D3D11_COMPARISON_NEVER;
    samp.MaxLOD = D3D11_FLOAT32_MAX;
    samp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    device->CreateSamplerState(&samp, sampLinear.ReleaseAndGetAddressOf());
    samp.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    device->CreateSamplerState(&samp, sampPoint.ReleaseAndGetAddressOf());
    if (!sampLinear || !sampPoint) { RLog("buildDeviceResources: CreateSamplerState failed"); return false; }

    // --- Inspect-mode crosshair sprite (48x48). Thin full-length cross: the vertical and horizontal
    // lines run continuously through the center (no gap), light-grey core + black outline so it reads
    // on any background; drawn (scaled by zoom) in place of the cursor while Inspect mode is on. The
    // pixel design lives in BuildCrosshairBGRA (src/cursor/crosshair.cpp, pure + unit-tested) and is shared
    // with the transform model's layered-window crosshair, so the two models stay identical. ---
    {
        const int N = 48;
        std::vector<uint32_t> px = BuildCrosshairBGRA(N, /*premultiply=*/false);   // straight-alpha BGRA
        D3D11_TEXTURE2D_DESC td{}; td.Width = N; td.Height = N; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA sd{}; sd.pSysMem = px.data(); sd.SysMemPitch = N * 4;
        ComPtr<ID3D11Texture2D> tex;
        if (SUCCEEDED(device->CreateTexture2D(&td, &sd, &tex)))
            device->CreateShaderResourceView(tex.Get(), nullptr, crosshairSRV.ReleaseAndGetAddressOf());
        if (!crosshairSRV) RLog("buildDeviceResources: crosshairSRV creation failed (non-fatal)");
    }

    // --- Reveal fence (issue #140): event query issued after the first Present of a zoom-in so
    //     the reveal can wait for that Present's GPU work (the blt into the layered redirection
    //     surface) to complete. Non-fatal if unsupported; the caller's cap then paces the reveal. ---
    {
        D3D11_QUERY_DESC qd{ D3D11_QUERY_EVENT, 0 };
        if (FAILED(device->CreateQuery(&qd, revealFence.ReleaseAndGetAddressOf())))
            RLog("buildDeviceResources: reveal-fence CreateQuery failed (non-fatal)");
        if (FAILED(device->CreateQuery(&qd, presentFence.ReleaseAndGetAddressOf())))
            RLog("buildDeviceResources: present-fence CreateQuery failed (non-fatal)");
        presentFenceIssued = false;
    }

    // --- Desktop Duplication ---
    // A duplication that cannot be created right now is not fatal (review 2026-10-16 #20): the secure
    // desktop (UAC, lock screen) or recorders holding the output's duplication slots refuse it for a
    // while, and capture() re-creates it lazily, paced by duplRetry. Failing here made a start during
    // a UAC prompt transform-only until Wind restarted, and a device rebuild loop every 0.5 s. Only
    // a target output missing from our adapter stays fatal: no retry can capture it.
    quietRecreate = false;
    duplRetry.reset();
    if (!recreateDupl()) {
        if (duplNoOutput) { RLog("buildDeviceResources: recreateDupl failed (no output)"); return false; }
        duplRetry.fail(GetTickCount64());
        RLog("buildDeviceResources: recreateDupl failed (non-fatal, capture retries)");
    }
    RLog("buildDeviceResources done: capFp16=%d sdrWhiteNits=%.1f", (int)capFp16, sdrWhiteNits);
    deviceLost = false;
    return true;
}

// Park the overlay (1x1) while idle, restore full monitor bounds before we render.
//
// The overlay is a fullscreen, topmost, LAYERED window that is shown for the whole process
// lifetime (see initialize). primeReveal() already documents the consequence: a top window that
// is not fully transparent makes DWM stop granting a fullscreen game its independent-flip plane.
// The part that was missed is that the window's mere GEOMETRY costs the game too - DWM keeps a
// fullscreen game composited while a fullscreen topmost layered window is stacked over it, so a
// game ran DWM-composited for its entire session merely because Wind sat idle in the tray, and
// every promote/demote transition between "Hardware: Independent Flip" and "Composed: Flip" costs
// the game a frame (PresentMon-measured on RDR2: transition frames of 15-27 ms against an 8 ms
// baseline). That is the stutter, and it explains why quitting Wind did not fix it: once the game
// is demoted, DWM only re-promotes on its own terms, so the session stays composited.
//
// Parking MOVES the window instead of hiding it. SW_HIDE/SW_SHOW is NOT usable here: a layered
// window that is hidden and re-shown makes DWM cache and re-display the frame from when it was
// last visible, flashing the previous zoom session on the next zoom-in (see setVisible). A 1x1
// window is still "shown", so none of that machinery changes - it just stops covering the game.
// The swapchain is left at full size (no ResizeBuffers, no device churn); nothing is presented
// while parked, because every present path unparks first.
void RenderEngine::setParked(bool park) {
    if (!s_ || !s_->hwnd || s_->parked == park) return;
    // WIND_NOPARK=1: A/B diagnostic - never park, i.e. the pre-parking behaviour where the overlay
    // sits fullscreen over whatever is beneath it for the whole session. Costs the game its
    // independent-flip plane; kept so a parking-related artifact can be isolated in one run.
    static const bool noPark = GetEnvironmentVariableW(L"WIND_NOPARK", nullptr, 0) > 0;
    if (noPark) return;
    s_->parked = park;
    // MOVE the window off-screen rather than RESIZING it to 1x1. Both stop it covering the game,
    // but a resize forces DWM to reallocate the window's redirection surface, and the freshly
    // allocated area is undefined until we present into it - one black frame on the next composite.
    // A move keeps the surface (and the swapchain, which is never resized either) exactly as it is.
    // It also matters that this is a SetWindowPos over a fullscreen game at all: renderFrame already
    // documents that as a synchronous DWM z-order transaction that hitches the game, which is why
    // its periodic topmost re-assert is skipped while a game is foreground. Two per zoom session is
    // the floor; do not add more.
    //
    // Park just past the right edge of the VIRTUAL desktop so the overlay cannot land on another
    // monitor (parking it directly above the target monitor would sit on whatever is up there and
    // demote a fullscreen app on THAT display instead).
    const int parkX = GetSystemMetrics(SM_XVIRTUALSCREEN) + GetSystemMetrics(SM_CXVIRTUALSCREEN);
    const int x = park ? parkX : s_->originX;
    SetWindowPos(s_->hwnd, HWND_TOPMOST, x, s_->originY, s_->sw, s_->sh, SWP_NOACTIVATE);
}

void RenderEngine::setVisible(bool visible) {
    if (!s_ || !s_->hwnd) return;
    // Show/hide via LWA_ALPHA on the layered window (NOT SW_HIDE/SW_SHOW, which makes DWM cache and
    // re-display a stale frame). Window stays shown the whole time (alt-tab no-flash); callers
    // present the live frame before setVisible(true).
    SetLayeredWindowAttributes(s_->hwnd, 0, visible ? 255 : 0, LWA_ALPHA);
    // On hide, leave a BLACK frame on the redirection surface (defense in depth for issue #140):
    // the surface otherwise retains this session's last magnified frame forever, and any residual
    // reveal race in a future zoom-in would flash that stale content. Black at worst. STRICTLY
    // after the alpha-0 flip above: presenting first let DWM composite the black frame while the
    // overlay was still visible - a guaranteed one-frame black flash on every zoom-out. With the
    // alpha set first, any composite from here on shows nothing, and the black present lands on a
    // hidden surface (the same present-while-hidden pattern the zoom-in reveal relies on).
    // Same never-block rule as the gated renderFrame (issue #148): if the previous present is
    // still in flight on a starved/saturated GPU, SKIP the scrub rather than let its Present block
    // the teardown path (which must go on to restore the cursor). The retained frame then stays,
    // but the reveal gating (#140) already protects the next zoom-in from flashing it.
    if (!visible && s_->ready && !s_->deviceLost && s_->swap &&
        (s_->rtv || s_->acquireBackbufferRtv()) &&
        !(s_->presentFence && s_->presentFenceIssued &&
          s_->ctx->GetData(s_->presentFence.Get(), nullptr, 0, 0) == S_FALSE)) {
        const float clear[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
        s_->ctx->OMSetRenderTargets(1, s_->rtv.GetAddressOf(), nullptr);
        s_->ctx->ClearRenderTargetView(s_->rtv.Get(), clear);
        s_->swap->Present(0, 0);
        if (s_->presentFence) { s_->ctx->End(s_->presentFence.Get()); s_->presentFenceIssued = true; }
    }
    if (visible) {
        setParked(false);   // defensive: renderFrame already unparked before the frame we revealed
        SetWindowPos(s_->hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    } else {
        // Session over: stop covering whatever is underneath. STRICTLY after the black scrub above,
        // so the scrub still lands on a full-size surface and leaves no stale frame behind.
        setParked(true);
    }
}

// Alpha 1 = imperceptible, but enough to make DWM pull a fullscreen game off its independent-flip /
// MPO plane and composite it (see the header + issue #90). Crucially this does NOT block: the caller
// keeps running normal frames, and a compositor cycle (or two) of ordinary ticks passes before the
// full reveal - so the smooth-zoom ramp is never stalled the way a synchronous DwmFlush would stall it.
void RenderEngine::primeReveal() {
    if (!s_ || !s_->hwnd) return;
    // Timestamp BEFORE flipping the alpha: any desktop frame DWM composites after the prime then
    // has LastPresentTime > primeQpc, which is what frameCompositedSincePrime() keys on.
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    s_->primeQpc = now.QuadPart;
    // The prime only de-promotes the fullscreen app if we actually cover it, so restore full
    // bounds first (idle parks the overlay at 1x1 - see setParked).
    setParked(false);
    SetLayeredWindowAttributes(s_->hwnd, 0, 1, LWA_ALPHA);
    SetWindowPos(s_->hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

// Evidence gate for the deferred (game) reveal, issue #140: true once capture() has copied a
// desktop frame whose LastPresentTime is newer than the last primeReveal() - i.e. DWM composited
// the desktop AFTER the prime forced the fullscreen app off its independent-flip/MPO plane, so
// the app is actually in our capture. A fixed tick deferral flashed the pre-alt-tab window under
// GPU load, when DWM's de-promotion + first composite took longer than the timer.
bool RenderEngine::frameCompositedSincePrime() const {
    return s_ && s_->primeQpc != 0 && s_->lastCopiedPresentQpc > s_->primeQpc;
}

// Arm the reveal fence for a new zoom-in: the next Present issues the event query that
// revealFrameDone() polls. Called on activation, before the session's first present.
void RenderEngine::armRevealFence() {
    if (!s_) return;
    s_->revealFenceArm = true;
    s_->revealFenceIssued = false;
    s_->revealFenceDone = false;
}

// The other half of the issue #140 gate: true once the armed frame's Present has EXECUTED on the
// GPU, so the layered window's redirection surface provably holds this session's content. The
// alpha flip is a CPU call DWM honours at its next composite; under GPU load it used to win the
// race against the queued Present blt, and DWM composited the surface's retained frame - the last
// thing the PREVIOUS zoom session presented. spinBudgetMs > 0 polls up to that long so the common
// idle-GPU zoom-in still reveals within the same tick. Returns true (never wedging the reveal) if
// the query is unsupported or the device is failing; the caller's cap handles pathological waits.
bool RenderEngine::revealFrameDone(double spinBudgetMs) {
    if (!s_) return false;
    if (s_->revealFenceDone) return true;
    if (!s_->revealFence) return true;            // no query support: fall back to the old timing
    if (!s_->revealFenceIssued) return false;     // armed but nothing presented yet
    LARGE_INTEGER f{}, t0{}, now{};
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    for (;;) {
        HRESULT hr = s_->ctx->GetData(s_->revealFence.Get(), nullptr, 0, 0);
        if (hr == S_OK) { s_->revealFenceDone = true; return true; }
        if (FAILED(hr)) return true;              // device lost/reset: don't wedge the reveal
        if (spinBudgetMs <= 0.0) return false;
        QueryPerformanceCounter(&now);
        if ((now.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart >= spinBudgetMs) return false;
        YieldProcessor();
    }
}

// Drop the current duplication so the next capture() recreates it; the first AcquireNextFrame
// after DuplicateOutput returns the entire current desktop, so the first zoomed frame samples
// live content instead of a stale cached copy (the alt-tab "previous window" content). Clearing
// haveDesktop routes capture() through its blocking first-frame budget, which reliably lands
// that full frame. Pair this with showing the overlay only AFTER that frame is presented (see
// main.cpp), since the swapchain otherwise displays its last presented frame the instant the
// window becomes visible.
void RenderEngine::invalidateCapture() {
    if (!s_) return;
    s_->dupl.Reset();
    s_->quietRecreate = false;
    s_->duplRetry.reset();   // a deliberate fresh start (zoom-in/out) tries at once
    s_->haveDesktop = false;
    s_->freshCapture = true;
}

void RenderEngine::State::releasePresent() {
    rtv.Reset();
    swap.Reset();
}

// (Re)create the rtv from the swapchain's back buffer (buffer 0). Called on (re)build and after a
// resize - NOT per frame: a D3D11 swapchain keeps buffer 0 stable across Present, so one RTV is reused.
bool RenderEngine::State::acquireBackbufferRtv() {
    if (!swap) return false;
    ComPtr<ID3D11Texture2D> back;
    if (FAILED(swap->GetBuffer(0, IID_PPV_ARGS(&back)))) return false;
    rtv.Reset();
    return SUCCEEDED(device->CreateRenderTargetView(back.Get(), nullptr, rtv.ReleaseAndGetAddressOf()));
}

// Set this PROCESS's WDDM scheduling class (one-shot). Lowering needs no privilege; RAISING
// above normal needs increased-base-priority rights and may be denied - logged, non-fatal (the
// per-device SetGPUThreadPriority below is the lever that matters). D3DKMT* lives in gdi32 and
// is loaded dynamically (a kernel-thunk API, not in any import lib we link). Issue #148.
static void ApplyProcessGpuPriority(int gpuPri) {
    static bool s_done = false;
    if (s_done) return;
    s_done = true;
    enum KmtPriorityClass { KMT_PRIO_IDLE = 0, KMT_PRIO_BELOW_NORMAL = 1,
                            KMT_PRIO_NORMAL = 2, KMT_PRIO_ABOVE_NORMAL = 3, KMT_PRIO_HIGH = 4 };
    using PFN_SetPrio = LONG(APIENTRY*)(HANDLE, int);
    if (HMODULE gdi = GetModuleHandleW(L"gdi32.dll")) {
        if (auto p = reinterpret_cast<PFN_SetPrio>(
                GetProcAddress(gdi, "D3DKMTSetProcessSchedulingPriorityClass"))) {
            const int cls = gpuPri < 0 ? KMT_PRIO_BELOW_NORMAL : KMT_PRIO_ABOVE_NORMAL;
            LONG st = p(GetCurrentProcess(), cls);
            RLog("gpuPriority %d: process scheduling class %d status=0x%08lX",
                 gpuPri, cls, (unsigned long)st);
        }
    }
}

bool RenderEngine::State::buildPresent() {
    releasePresent();
    ComPtr<IDXGIDevice1> dxgiDev;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgiDev)))) { RLog("buildPresent: QI IDXGIDevice1 failed"); return false; }
    dxgiDev->SetMaximumFrameLatency(1);
    if (gpuPri != 0) {
        const INT prio = gpuPri > 0 ? 7 : -7;
        HRESULT hp = dxgiDev->SetGPUThreadPriority(prio);
        ApplyProcessGpuPriority(gpuPri);
        RLog("buildPresent: SetGPUThreadPriority(%d) hr=0x%08lX", prio, (unsigned long)hp);
    }
    ComPtr<IDXGIAdapter> adapter;
    if (FAILED(dxgiDev->GetAdapter(&adapter))) { RLog("buildPresent: GetAdapter failed"); return false; }
    ComPtr<IDXGIFactory2> factory;
    if (FAILED(adapter->GetParent(IID_PPV_ARGS(&factory)))) { RLog("buildPresent: GetParent factory failed"); return false; }

    // blt-model swapchain on the layered HWND (composites through the window's DWM redirection
    // surface). This is the only present path - a DComp flip-model variant was tried and abandoned
    // (#11, #69): it tears under VRR and droops to the floated composite rate under DwmFlush.
    DXGI_SWAP_CHAIN_DESC bd{};
    bd.BufferDesc.Width = sw; bd.BufferDesc.Height = sh; bd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    bd.SampleDesc.Count = 1; bd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; bd.BufferCount = 1;
    bd.OutputWindow = hwnd; bd.Windowed = TRUE; bd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    HRESULT hr = factory->CreateSwapChain(device.Get(), &bd, swap.ReleaseAndGetAddressOf());
    factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
    if (FAILED(hr)) { RLog("buildPresent: blt CreateSwapChain failed hr=0x%08lX", (unsigned long)hr); return false; }

    SetLayeredWindowAttributes(hwnd, 0, 0, LWA_ALPHA);   // start hidden (alpha 0); toggled on reveal
    if (!acquireBackbufferRtv()) { RLog("buildPresent: rtv failed"); return false; }
    RLog("buildPresent: ok");
    return true;
}

bool RenderEngine::retarget(const MonitorTarget& m) {
    if (!s_ || !s_->ready || !s_->hwnd || !s_->swap) return false;

    // Validate the target's output is on OUR adapter BEFORE touching the window/swapchain, so we
    // never end up displaying one monitor's pixels on another monitor's overlay (multi-GPU).
    if (m.device[0]) {
        IDXGIOutput* probe = s_->selectOutput(m.device, /*fallbackToFirst=*/false);
        if (!probe) {
            RLog("retarget: device=%ls not on our adapter; keeping current monitor", m.device);
            return false;
        }
        probe->Release();
    }

    const bool sizeChanged = (m.w != s_->sw || m.h != s_->sh);

    // Resize the swapchain to the new monitor FIRST (the only fallible step). The RTV is the sole
    // back-buffer reference, so release it before ResizeBuffers, then recreate it. On any failure,
    // best-effort restore the RTV from the current back buffer and bail WITHOUT moving the window
    // or changing geometry, so the engine keeps rendering the current monitor (caller keeps it).
    if (sizeChanged) {
        s_->rtv.Reset();   // release the back-buffer ref before ResizeBuffers
        HRESULT hb = s_->swap->ResizeBuffers(1, m.w, m.h, DXGI_FORMAT_B8G8R8A8_UNORM, 0);
        if (FAILED(hb)) {
            RLog("retarget: ResizeBuffers failed hb=0x%08lX; keeping current monitor", (unsigned long)hb);
            s_->acquireBackbufferRtv();   // best-effort restore of the rtv
            return false;
        }
        if (!s_->acquireBackbufferRtv()) {
            RLog("retarget: RTV recreate failed after ResizeBuffers; keeping current monitor");
            return false;
        }
    }

    // Committed (resize succeeded, or no resize needed): move/resize the overlay (still at alpha 0
    // during zoom-in, so no flash), adopt the new geometry + device, and force a fresh capture on
    // the new output (same flags as invalidateCapture). The next capture() rebinds the duplication
    // via selectOutput and recreates desktopCopy at the new size (ensureDesktopCopy is size-aware).
    // Adopt the new geometry BEFORE moving the window, so a retarget that happens while we are
    // parked (idle, e.g. the cursor changed monitor between zooms) keeps the overlay at 1x1 on the
    // new monitor rather than re-covering it at full size (setParked).
    s_->originX = m.x; s_->originY = m.y;
    s_->sw = m.w; s_->sh = m.h;
    // Full size either way (parking is a MOVE, not a resize - see setParked); only the x differs.
    const int px = s_->parked ? (GetSystemMetrics(SM_XVIRTUALSCREEN) + GetSystemMetrics(SM_CXVIRTUALSCREEN))
                              : m.x;
    SetWindowPos(s_->hwnd, HWND_TOPMOST, px, m.y, m.w, m.h, SWP_NOACTIVATE);
    lstrcpynW(s_->targetDevice, m.device, 32);
    s_->dupl.Reset();
    s_->quietRecreate = false;
    s_->duplRetry.reset();
    s_->haveDesktop = false;
    s_->freshCapture = true;
    s_->lastClickX = s_->lastClickY = INT_MIN;   // don't skip the first SetCursorPos on the new monitor
    RLog("retarget: device=%ls origin=(%d,%d) size=%dx%d sizeChanged=%d",
         s_->targetDevice, m.x, m.y, m.w, m.h, (int)sizeChanged);
    return true;
}

// cursorMode: 0=auto (draw only if the app shows its cursor), 1=always. We always read
// osCursorShowing, but decode/upload only when the cursor will actually be drawn - a game that
// hides its cursor and rapidly swaps shapes would otherwise pay the decode for a never-drawn sprite.
void RenderEngine::State::updateCursorTexture(int cursorMode) {
    CURSORINFO ci{ sizeof(ci) };
    if (!GetCursorInfo(&ci) || !ci.hCursor) { osCursorShowing = false; return; }
    // Whether the focused app wants a cursor shown. Read every frame (not just on shape
    // change) because a game can toggle it without changing the shape. Our own
    // MagShowSystemCursor(FALSE) does NOT clear this flag, so it reflects the app's intent.
    osCursorShowing = (ci.flags & CURSOR_SHOWING) != 0;
    bool willDraw = (cursorMode == 1) || osCursorShowing;   // mode 0 draws only when the app shows it
    if (!willDraw) return;                                  // won't be drawn - don't decode/upload
    const unsigned long long nowMs = GetTickCount64();
    if (ci.hCursor == lastCursor && cursorReady &&
        nowMs - lastCursorRefreshMs < kCursorMaxAgeMs) return;   // active cursor unchanged + fresh

    // Cache hit: just re-point the active texture/SRV at the cached entry (no GDI decode, no
    // upload) - unless the entry is old enough that the handle may have been recycled.
    auto it = cursorCache.find(ci.hCursor);
    if (it != cursorCache.end() && nowMs - it->second.bornMs >= kCursorMaxAgeMs) {
        cursorCache.erase(it);
        it = cursorCache.end();
    }
    if (it != cursorCache.end()) {
        const CachedCursor& cc = it->second;
        cursorTex = cc.tex; cursorSRV = cc.srv;
        curW = cc.w; curH = cc.h; hotX = cc.hotX; hotY = cc.hotY; cursorInvert = cc.invert;
        lastCursor = ci.hCursor; cursorReady = true;
        lastCursorRefreshMs = nowMs;
        return;
    }

    if (ci.hCursor == rejectedCursor && nowMs - rejectedMs < kCursorRejectRetryMs) return;
    std::vector<uint32_t> bgra; int w = 0, h = 0, hx = 0, hy = 0; bool inv = false;
    if (!DecodeCursorBGRA(ci.hCursor, bgra, w, h, hx, hy, inv) ||
        w <= 0 || h <= 0 || w > 256 || h > 256) {           // sanity-cap pathological/oversized cursors
        rejectedCursor = ci.hCursor; rejectedMs = nowMs;
        return;
    }
    rejectedCursor = nullptr;
    CachedCursor cc; cc.w = w; cc.h = h; cc.hotX = hx; cc.hotY = hy; cc.invert = inv;
    D3D11_TEXTURE2D_DESC td{};
    td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA srd{}; srd.pSysMem = bgra.data(); srd.SysMemPitch = w * 4;
    if (FAILED(device->CreateTexture2D(&td, &srd, cc.tex.ReleaseAndGetAddressOf()))) { cursorReady = false; return; }
    if (FAILED(device->CreateShaderResourceView(cc.tex.Get(), nullptr, cc.srv.ReleaseAndGetAddressOf()))) { cursorReady = false; return; }
    // Bound the cache: a cheap eviction (clear all) when it grows past the cap. Animated sets are
    // small (a few frames), so this effectively never fires in practice.
    if (cursorCache.size() >= kCursorCacheMax) cursorCache.clear();
    cc.bornMs = nowMs;
    auto& stored = cursorCache[ci.hCursor] = cc;
    cursorTex = stored.tex; cursorSRV = stored.srv;
    curW = w; curH = h; hotX = hx; hotY = hy; cursorInvert = inv; lastCursor = ci.hCursor; cursorReady = true;
    lastCursorRefreshMs = nowMs;
}

void RenderEngine::State::render(const RenderFrameParams& p) {
    // RTV is cached: the blt swapchain keeps buffer 0 stable across Present, so we create the RTV
    // once and reuse it. acquireBackbufferRtv() runs only on (re)build or resize, not per frame.
    if (!rtv && !acquireBackbufferRtv()) return;
    // Magnified source rect in desktop pixels (what the magnify pass samples below), clamped to the
    // screen with a margin for the filter taps: 1 px for bilinear, 4 for xBR and NIS (they read up to
    // 2-3 texels outside the view, issue #456). capture() can copy only this region on a
    // full-screen repaint to cut the 4K HDR copy.
    double vlevel = p.level < 1.0 ? 1.0 : p.level;
    double vw = sw / vlevel, vh = sh / vlevel;
    const double margin = p.scaling != 0 ? 4.0 : 1.0;
    double vl = p.srcLeft - margin, vt = p.srcTop - margin;
    double vr = p.srcLeft + vw + margin, vb = p.srcTop + vh + margin;
    if (vl < 0) vl = 0;            if (vt < 0) vt = 0;
    if (vr > sw) vr = sw;          if (vb > sh) vb = sh;
    RECT view{ (LONG)vl, (LONG)vt, (LONG)vr, (LONG)vb };
    capture(view, p.cropCapture);
    // cursorMode==2 (never draw) skips the GetCursorInfo syscall entirely. Otherwise update reads
    // osCursorShowing and decodes/uploads only when the cursor will actually be drawn (mode 1, or
    // mode 0 with the app showing its cursor) - so a game that hides its cursor pays no decode.
    if (p.cursorMode != 2) updateCursorTexture(p.cursorMode);

    ID3D11DeviceContext* c = ctx.Get();
    D3D11_VIEWPORT vp{}; vp.Width = (float)sw; vp.Height = (float)sh; vp.MaxDepth = 1.0f;
    c->RSSetViewports(1, &vp);
    c->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
    // The magnify pass is a full-screen opaque triangle that writes every output pixel, so the
    // clear is only needed when there's no desktop to draw (else we'd show stale/garbage). Skipping
    // it when haveDesktop drops a 4K-sized clear per zoomed frame (#72).
    if (!haveDesktop) {
        const float clear[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
        c->ClearRenderTargetView(rtv.Get(), clear);
    }
    c->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);     // opaque magnify pass
    c->IASetInputLayout(nullptr);

    if (haveDesktop) {
        // Reuse the view width/height computed above (vlevel/vw/vh) - same clamp + divisions.
        float bright = (p.brightness > 0.0) ? (float)p.brightness : 1.0f;
        float hdrMode = capFp16 ? 1.0f : 0.0f;
        float scRgbScale = capFp16 ? ScRgbScale(sdrWhiteNits) : 1.0f;
        float sharp = (p.sharpness > 0.0) ? (float)p.sharpness : 0.0f;
        MagCB cbv{
            (float)(p.srcLeft / sw), (float)(p.srcTop / sh),
            (float)((p.srcLeft + vw) / sw), (float)((p.srcTop + vh) / sh),
            bright, hdrMode, scRgbScale, sharp,
            (sw > 0 ? 1.0f / (float)sw : 0.0f), (sh > 0 ? 1.0f / (float)sh : 0.0f), p.colorOn ? 1.0f : 0.0f, 0.0f, {} };
        for (int i = 0; i < 5; ++i)
            for (int j = 0; j < 4; ++j) cbv.cm[i][j] = p.color.m[i][j];
        if (p.upscaleTiming) upscale.timeBegin(device.Get(), c);
        // xBR / NIS (issue #456) draw the whole magnify pass; nearest, or a filter whose shader
        // failed to build, takes the plain pass below.
        UpscaleInputs ui;
        ui.dev = device.Get(); ui.ctx = c; ui.desktopSrv = desktopSRV.Get(); ui.backRtv = rtv.Get();
        ui.linear = sampLinear.Get(); ui.point = sampPoint.Get(); ui.magCb = &cbv;
        ui.sw = sw; ui.sh = sh; ui.scaling = p.scaling;
        const bool filtered = p.scaling != 0 && upscale.draw(ui);
        if (!filtered) {
        c->UpdateSubresource(cb.Get(), 0, nullptr, &cbv, 0, 0);
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->VSSetShader(vs.Get(), nullptr, 0);
        c->VSSetConstantBuffers(0, 1, cb.GetAddressOf());
        c->PSSetShader(ps.Get(), nullptr, 0);
        c->PSSetConstantBuffers(0, 1, cb.GetAddressOf());     // PS needs brightness/HDR params
        c->PSSetShaderResources(0, 1, desktopSRV.GetAddressOf());
        ID3D11SamplerState* samp = (p.bilinear ? sampLinear : sampPoint).Get();
        c->PSSetSamplers(0, 1, &samp);
        c->Draw(3, 0);
        }
        if (p.upscaleTiming) upscale.timeEnd(c, filtered ? p.scaling : 0, vlevel);
    }

    // Edge-outline pass: ONE full-screen quad whose pixel shader colors only the border band (within
    // `t` px of an edge) and discards the interior. Into the capture-excluded overlay, so it never
    // feeds back into Desktop Duplication. Alpha-blended (supports the idle fade). Gated on level > 1.0.
    // (Replaces an earlier four-quads-in-a-loop draw that dropped individual edges on some GPUs.)
    if (p.outline && p.level > 1.0 && haveDesktop && p.outlineAlpha > 0.0f) {
        int t = p.outlineThicknessPx;
        if (t < 1) t = 1;
        const int maxT = (sw < sh ? sw : sh) / 2;   // never let opposite edges overlap
        // Inset the outline frame a few px from the screen edge (fixed, physical px). At non-integer
        // DPI the layered blt present can be DWM-shifted down-left by a few px, which clips a flush
        // left/bottom band off the panel; a frame inset a few px in survives the shift. See the
        // CLAUDE.md render-engine non-integer-DPI gotcha. Clamped so inset+thickness stays on-screen.
        int inset = 6;
        if (inset > maxT - 1) inset = (maxT > 1) ? maxT - 1 : 0;   // degenerate guard (tiny surfaces)
        if (inset < 0) inset = 0;
        if (t > maxT - inset) t = maxT - inset;                    // keep inset+thickness within half
        if (t < 1) t = 1;
        c->OMSetBlendState(blend.Get(), nullptr, 0xFFFFFFFF);
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        c->IASetInputLayout(nullptr);
        c->VSSetShader(bvs.Get(), nullptr, 0);
        c->PSSetShader(bps.Get(), nullptr, 0);
        c->PSSetConstantBuffers(0, 1, bcb.GetAddressOf());
        // cb layout matches kBorderHLSL: rgba color, screen size (px), thickness (px), inset (px).
        float oR = p.outlineR, oG = p.outlineG, oB = p.outlineB;
        if (p.colorOn) {   // the outline is dimmed/warmed like everything else (issue #288)
            double fr, fg, fb;
            wind::ApplyToRgb(p.color, oR, oG, oB, fr, fg, fb);
            auto sat = [](double v) { return (float)(v < 0 ? 0 : (v > 1 ? 1 : v)); };
            oR = sat(fr); oG = sat(fg); oB = sat(fb);
        }
        const float bcbv[8] = { oR, oG, oB, p.outlineAlpha,
                                (float)sw, (float)sh, (float)t, (float)inset };
        D3D11_MAPPED_SUBRESOURCE ms{};
        if (SUCCEEDED(c->Map(bcb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
            memcpy(ms.pData, bcbv, sizeof(bcbv));
            c->Unmap(bcb.Get(), 0);
            c->Draw(4, 0);
        }
    }

    // Cursor pass: alpha-blended quad at the centered hotspot, scaled by zoom. In auto mode
    // (cursorMode 0) we skip it when the focused app hides its own cursor (games), so we don't
    // paint a pointer the game intentionally hid. 1 = always draw, 2 = never draw.
    bool drawCursor = cursorReady && p.cursorMode != 2 &&
                      (p.cursorMode == 1 || osCursorShowing);
    if (drawCursor) {
        double scale = p.cursorScaleWithZoom ? (p.level < 1.0 ? 1.0 : p.level) : 1.0;
        // Inspect mode while zoomed: draw the 48x48 thin full-length crosshair sprite (centered) in
        // place of the captured cursor. Otherwise draw the captured cursor.
        bool useCross = p.cursorLocked && crosshairSRV;
        // The crosshair texture is 48x48 with its centre between texels 23 and 24: draw all 48
        // texels (a 46 px quad squeezed them, ~0.48*scale px off) and put the hotspot at 23.5.
        double cw = useCross ? 48.0 : curW, ch = useCross ? 48.0 : curH;
        double chx = useCross ? 23.5 : hotX, chy = useCross ? 23.5 : hotY;
        double drawW = cw * scale, drawH = ch * scale;
        double tlX = p.cursorScreenX - chx * scale;   // top-left so the hotspot lands at cursorScreen
        double tlY = p.cursorScreenY - chy * scale;
        float posClipX = (float)(tlX / sw * 2.0 - 1.0);
        float posClipY = (float)(1.0 - tlY / sh * 2.0);
        float sizeClipX = (float)(drawW / sw * 2.0);
        float sizeClipY = (float)(-(drawH / sh * 2.0));   // clip-y up vs screen-y down
        CursorCB ccbv{ posClipX, posClipY, sizeClipX, sizeClipY, 0.0f, 0.0f, 0.0f, 0.0f, {} };
        // An inverting cursor (the classic text beam) inverts what is behind it: a colour matrix
        // on its texture would change the inversion, not tint it, so it is drawn as is.
        if (p.colorOn && !(cursorInvert && !useCross)) {
            ccbv.colorOn = 1.0f;
            for (int i = 0; i < 5; ++i)
                for (int j = 0; j < 4; ++j) ccbv.cm[i][j] = p.color.m[i][j];
        }
        c->UpdateSubresource(ccb.Get(), 0, nullptr, &ccbv, 0, 0);
        c->OMSetBlendState(((cursorInvert && !useCross) ? blendInvert : blend).Get(), nullptr, 0xFFFFFFFF);
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        c->VSSetShader(cvs.Get(), nullptr, 0);
        c->VSSetConstantBuffers(0, 1, ccb.GetAddressOf());
        c->PSSetShader(cps.Get(), nullptr, 0);
        c->PSSetConstantBuffers(0, 1, ccb.GetAddressOf());   // PS reads the colour filter
        c->PSSetShaderResources(0, 1, useCross ? crosshairSRV.GetAddressOf() : cursorSRV.GetAddressOf());
        c->PSSetSamplers(0, 1, sampLinear.GetAddressOf());
        c->Draw(4, 0);
    }
}

// True if a visible, non-cloaked window sits above our overlay in z-order and overlaps it - i.e.
// we have been displaced and must re-assert topmost. Walks the windows above us (GW_HWNDPREV);
// when we are already on top (the common case) the first GetWindow returns NULL and this is one
// cheap syscall with no DWM round-trip. Cloaked windows (e.g. on another virtual desktop) and
// windows that don't overlap our rect are ignored so we don't thrash SetWindowPos chasing them.
// The cloak query is a DWM round trip, so it runs only for a window that overlaps.
static bool overlayDisplaced(HWND hwnd) {
    HWND above = GetWindow(hwnd, GW_HWNDPREV);
    if (!above) return false;
    RECT self{};
    if (!GetWindowRect(hwnd, &self)) return false;
    for (; above; above = GetWindow(above, GW_HWNDPREV)) {
        if (!IsWindowVisible(above)) continue;
        RECT wr, inter;
        if (!GetWindowRect(above, &wr) || !IntersectRect(&inter, &wr, &self)) continue;
        int cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(above, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked)
            continue;
        return true;
    }
    return false;
}

bool RenderEngine::renderFrame(const RenderFrameParams& p) {
    s_->parkedLastFrame = false;   // set true only if the weld below actually fires (#169)
    if (!s_->ready || s_->deviceLost) return false;   // device gone: skip until recoverDeviceLost()
    // Keep the overlay above everything (transparent + click-through + capture-excluded, so
    // being on top is safe; if we sit below an always-on-top app overlay like RTSS it draws a
    // second, unmagnified copy over our view). Re-assert ONLY when actually displaced, NOT every
    // frame: per-frame SetWindowPos synchronizes with the window manager / DWM and caused a
    // constant microstutter. overlayDisplaced() is one cheap GetWindow when we are already on top
    // (the common case), so steady-state ticks do no DWM z-order work, and reclaim is immediate
    // when something does pop above us. The 1 s unconditional backstop self-heals if the displaced
    // check ever misses a case. A banded window stays in its band across SetWindowPos.
    // The 1 s unconditional backstop is SKIPPED while a fullscreen game is foreground (p.fsGame):
    // SetWindowPos over a game is a synchronous DWM z-order transaction that hitches it once a
    // second, and nothing that isn't caught by overlayDisplaced can displace us over a fullscreen
    // app anyway (issue #148). The displaced check still runs every frame, so real displacement
    // (RTSS et al.) is reclaimed immediately in both cases.
    // Full monitor bounds before anything is presented: while idle the overlay is parked at 1x1 so
    // it does not hold a fullscreen game off independent flip (setParked). Cheap no-op once live.
    setParked(false);
    unsigned long long nowMs = GetTickCount64();
    // Track the "SDR content brightness" slider while we render, so dragging it mid-zoom converges
    // instead of leaving the magnified view off until the next zoom-in. Throttled to 4 Hz (a
    // human-speed control needs no more) and skipped entirely off the HDR path.
    if (ShouldRefreshSdrWhite(s_->capFp16, nowMs, s_->lastSdrWhiteMs, 250)) s_->refreshSdrWhite();
    if (overlayDisplaced(s_->hwnd) || (!p.fsGame && nowMs - s_->lastTopmostMs >= 1000)) {
        s_->lastTopmostMs = nowMs;
        SetWindowPos(s_->hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    // Keep the (hidden) OS cursor under the drawn cursor so clicks pass through the
    // transparent overlay to the app at the right desktop point. Only when it actually moved
    // (avoids redundant synthetic mouse events while idle).
    // DRAG-FOLLOW (issue #169): while a mouse button is held, the pointer IS the interaction (a
    // window drag, a text selection) - welding it to the lens centre every tick fights the hand,
    // and the dragged content flickers between the hand's position and the weld's (probe-measured
    // ~85 px square wave). So mid-drag the weld is suspended entirely and the lens follows the
    // pointer instead (RunTick feeds unscaled pointer deltas). lastClick is invalidated so the
    // first frame after release always re-parks, even onto an unchanged centre pixel.
    if (p.suppressCursorSync) {
        s_->lastClickX = INT_MIN; s_->lastClickY = INT_MIN;
    } else if (p.clickDesktopX != s_->lastClickX || p.clickDesktopY != s_->lastClickY) {
        SetCursorPos(p.clickDesktopX, p.clickDesktopY);
        s_->lastClickX = p.clickDesktopX; s_->lastClickY = p.clickDesktopY;
        s_->parkedLastFrame = true;
    }
    // Present-fence gate (issue #148): while zoomed over a fullscreen game, never queue a present
    // behind one the GPU hasn't executed yet. With the previous present still in flight, a vsync'd
    // or latency-limited Present BLOCKS the calling (main) thread until the GPU gets scheduled -
    // and a saturated game can starve us for minutes, wedging input, teardown, and the cursor
    // restore. Skipping the frame keeps the tick loop live; the view simply updates when the GPU
    // next lets it. Cursor sync (above) and the displaced check already ran, so responsiveness of
    // clicks/topmost is unaffected. A FAILED GetData falls through to Present, which reports
    // device-removed properly.
    if (p.gatePresent && s_->presentFence && s_->presentFenceIssued &&
        s_->ctx->GetData(s_->presentFence.Get(), nullptr, 0, 0) == S_FALSE) {
        s_->perfGateSkips++;
        return true;
    }
    // Perf split (issue #148 diagnostics): time the CPU cost of building the frame (capture +
    // draw submission) separately from the time blocked inside Present - the latter is where GPU
    // contention with a game manifests. Two QPC reads per frame; negligible.
    LARGE_INTEGER pf{}, t0{}, t1{}, t2{};
    QueryPerformanceFrequency(&pf);
    QueryPerformanceCounter(&t0);
    s_->render(p);
    QueryPerformanceCounter(&t1);
    // p.vsync = (cfg.vsync && !cfg.dwmFlush): sync interval 1 locks the present to the refresh;
    // 0 presents immediately and the caller paces via DwmFlush or the timer. syncOverride > 0
    // forces that interval (2 = the steady half-rate game mode).
    const UINT si = p.syncOverride > 0 ? (UINT)p.syncOverride : (p.vsync ? 1u : 0u);
    static UINT s_lastSi = 99;
    if (si != s_lastSi) { s_lastSi = si; RLog("present: sync interval -> %u", si); }
    HRESULT hr = s_->swap->Present(si, 0);
    QueryPerformanceCounter(&t2);
    {
        const double renderMs  = double(t1.QuadPart - t0.QuadPart) * 1000.0 / double(pf.QuadPart);
        const double presentMs = double(t2.QuadPart - t1.QuadPart) * 1000.0 / double(pf.QuadPart);
        s_->perfRenderSumMs += renderMs;
        s_->perfPresentSumMs += presentMs;
        if (renderMs  > s_->perfRenderMaxMs)  s_->perfRenderMaxMs  = renderMs;
        if (presentMs > s_->perfPresentMaxMs) s_->perfPresentMaxMs = presentMs;
        s_->perfFrames++;
    }
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        s_->deviceLost = true; RLog("present: device lost hr=0x%08lX", (unsigned long)hr);
        return false;
    }
    // Reveal fence (issue #140): mark the GPU timeline right after the first Present of a zoom-in.
    // The event completes only when everything queued before it - including this Present's blt into
    // the layered redirection surface - has executed, which is what revealFrameDone() polls.
    if (s_->revealFenceArm && s_->revealFence && SUCCEEDED(hr)) {
        s_->ctx->End(s_->revealFence.Get());
        s_->revealFenceArm = false;
        s_->revealFenceIssued = true;
    }
    // Present-completion fence: mark the GPU timeline after every Present so the next gated frame
    // (and the hide-scrub) can check whether this present has actually executed (issue #148).
    if (s_->presentFence && SUCCEEDED(hr)) {
        s_->ctx->End(s_->presentFence.Get());
        s_->presentFenceIssued = true;
    }
    return SUCCEEDED(hr);
}

// Render one frame and dump it WITHOUT presenting, so the PNG reflects exactly the drawn
// frame (a DISCARD swap-chain back-buffer read after Present is undefined). Verification only.
bool RenderEngine::dumpFrame(const RenderFrameParams& p, const wchar_t* path) {
    if (!s_->ready) return false;
    s_->render(p);
    return dumpBackbufferPng(path);
}

bool RenderEngine::waitVBlank() {
    if (!s_ || !s_->waitOutput) return false;
    return SUCCEEDED(s_->waitOutput->WaitForVBlank());
}

void RenderEngine::hideSystemCursor(bool hide) {
    if (!s_) return;
    // Shared refcount, NOT a private MagInitialize: the transform model uses the same
    // process-wide runtime, and independent init/uninit pairs break each other (mag_host.h).
    // Symmetric - the reference is held only while the cursor is actually hidden, so an idle
    // desktop leaves the runtime released (which is what keeps DWM out of magnification mode).
    if (hide) {
        if (!s_->magInited) {
            s_->magInited = wind::MagApiAcquire();
            SetUnhandledExceptionFilter(wind::CursorCrashFilter);   // installed once, before first hide
        }
        if (s_->magInited && MagShowSystemCursor(FALSE) == FALSE)
            wind::Log(wind::LogLevel::Warn, "render", "MagShowSystemCursor(FALSE) failed");
    } else if (s_->magInited) {
        MagShowSystemCursor(TRUE);
        wind::MagApiRelease();
        s_->magInited = false;
    }
}

void RenderEngine::shutdown() {
    if (!s_) return;
    if (s_->magInited) {
        MagShowSystemCursor(TRUE);          // never leave the cursor hidden
        ClipCursor(nullptr);                // nor clipped (Inspect mode) - heal both on teardown
        wind::MagApiRelease();
        s_->magInited = false;
        SystemParametersInfoW(SPI_SETCURSORS, 0, nullptr, SPIF_SENDCHANGE);  // safety net
    }
    // COM objects are ComPtr members of State; they release automatically when State is destroyed
    // (in ~RenderEngine, immediately after this returns). `device` is declared first so it releases
    // last; the windowed BLT-model swapchain has no fullscreen/HWND-outlives-swapchain constraint,
    // so releasing it after DestroyWindow below is safe.
    if (s_->hwnd) { DestroyWindow(s_->hwnd); s_->hwnd = nullptr; }
    s_->ready = false;
}

// ---------------------------------------------------------------------------
// Verification helper: copy back-buffer 0 to a PNG (WIC encode lives in png_dump).
bool RenderEngine::dumpBackbufferPng(const wchar_t* path) {
    if (!s_->ready || !s_->swap) return false;
    ID3D11Texture2D* back = nullptr;
    if (FAILED(s_->swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back))) return false;
    bool ok = SaveTextureToPng(s_->device.Get(), s_->ctx.Get(), back, path);
    SafeRelease(back);
    return ok;
}

}  // namespace wind
