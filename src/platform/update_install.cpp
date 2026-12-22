// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <shellapi.h>
#include "update_install.h"
#include "config_path.h"
#include "ini_io.h"
#include <vector>

namespace wind {

static std::wstring IniDir() {
    std::wstring dir = ResolveIniPath();
    const size_t cut = dir.find_last_of(L"\\/");
    return cut == std::wstring::npos ? std::wstring(L".") : dir.substr(0, cut);
}
std::wstring UpdateDir() { return IniDir() + L"\\update"; }
std::wstring UpdatePendingPath() { return IniDir() + L"\\update.pending"; }
std::wstring InstallerPathFor(const std::string& tag) {
    return UpdateDir() + L"\\Wind-Setup-x64-" + std::wstring(tag.begin() + (tag.empty() ? 0 : 1), tag.end()) + L".exe";
}

namespace {
// SHA-256 over a stream of blocks (BCrypt, the system's own implementation).
struct Sha256 {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    bool ok = false;
    Sha256() {
        ok = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 &&
             BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0) >= 0;
    }
    ~Sha256() { if (h) BCryptDestroyHash(h); if (alg) BCryptCloseAlgorithmProvider(alg, 0); }
    void add(const void* p, ULONG n) { if (ok && n) ok = BCryptHashData(h, (PUCHAR)p, n, 0) >= 0; }
    std::string hex() {
        unsigned char d[32];
        if (!ok || BCryptFinishHash(h, d, sizeof d, 0) < 0) return {};
        static const char* k = "0123456789abcdef";
        std::string s;
        for (unsigned char c : d) { s += k[c >> 4]; s += k[c & 15]; }
        return s;
    }
};

bool HashHandle(HANDLE f, std::string& hex) {
    LARGE_INTEGER zero{};
    if (!SetFilePointerEx(f, zero, nullptr, FILE_BEGIN)) return false;
    Sha256 sha;
    std::vector<char> buf(1 << 16);
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(f, buf.data(), (DWORD)buf.size(), &got, nullptr)) return false;
        if (got == 0) break;
        sha.add(buf.data(), got);
    }
    hex = sha.hex();
    return !hex.empty();
}

struct Http {
    HINTERNET s = nullptr, c = nullptr, r = nullptr;
    ~Http() { if (r) WinHttpCloseHandle(r); if (c) WinHttpCloseHandle(c); if (s) WinHttpCloseHandle(s); }
};
}  // namespace

bool FileSha256(const std::wstring& path, std::string& hex) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    const bool ok = HashHandle(f, hex);
    CloseHandle(f);
    return ok;
}

DownloadResult DownloadInstaller(const ReleaseInfo& r, bool allowAlpha, const std::wstring& dest, const std::atomic<bool>& cancel,
                                 const std::function<void(long long, long long)>& progress) {
    if (!CanInstall(r, allowAlpha)) return DownloadResult::Mismatch;
    std::string have;
    if (FileSha256(dest, have) && have == r.installerSha256) { progress(r.installerBytes, r.installerBytes); return DownloadResult::Ok; }

    CreateDirectoryW(UpdateDir().c_str(), nullptr);
    const std::wstring part = dest + L".part";
    const std::wstring url(r.installerUrl.begin(), r.installerUrl.end());   // ASCII, checked by InstallerUrlOk
    URL_COMPONENTS u{ sizeof(u) };
    wchar_t host[256], path[2048];
    u.lpszHostName = host; u.dwHostNameLength = 256;
    u.lpszUrlPath = path;  u.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &u) || u.nScheme != INTERNET_SCHEME_HTTPS) return DownloadResult::Mismatch;

    Http h;
    h.s = WinHttpOpen(L"Wind-Updater", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!h.s) return DownloadResult::NetError;
    WinHttpSetTimeouts(h.s, 8000, 8000, 15000, 15000);
    // GitHub answers with a redirect to its download host; the default policy follows it, and never
    // from HTTPS down to HTTP. The bytes are judged by their SHA-256, not by where they came from.
    h.c = WinHttpConnect(h.s, host, u.nPort, 0);
    h.r = h.c ? WinHttpOpenRequest(h.c, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    if (!h.r || !WinHttpSendRequest(h.r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !WinHttpReceiveResponse(h.r, nullptr))
        return DownloadResult::NetError;
    DWORD code = 0, len = sizeof(code);
    WinHttpQueryHeaders(h.r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &len, WINHTTP_NO_HEADER_INDEX);
    if (code != 200) return DownloadResult::NetError;

    HANDLE f = CreateFileW(part.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return DownloadResult::DiskError;
    Sha256 sha;
    long long got = 0, lastReport = -1;
    DownloadResult res = DownloadResult::Ok;
    std::vector<char> buf(1 << 16);
    progress(0, r.installerBytes);
    for (;;) {
        if (cancel) { res = DownloadResult::Cancelled; break; }
        DWORD n = 0;
        if (!WinHttpReadData(h.r, buf.data(), (DWORD)buf.size(), &n)) { res = DownloadResult::NetError; break; }
        if (n == 0) break;
        got += n;
        if (got > r.installerBytes) { res = DownloadResult::Mismatch; break; }   // more than GitHub said: stop at once
        DWORD wrote = 0;
        if (!WriteFile(f, buf.data(), n, &wrote, nullptr) || wrote != n) { res = DownloadResult::DiskError; break; }
        sha.add(buf.data(), n);
        if (got - lastReport >= (256 << 10)) { progress(got, r.installerBytes); lastReport = got; }
    }
    CloseHandle(f);
    if (res == DownloadResult::Ok && (got != r.installerBytes || sha.hex() != r.installerSha256)) res = DownloadResult::Mismatch;
    if (res == DownloadResult::Ok && !MoveFileExW(part.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING)) res = DownloadResult::DiskError;
    if (res != DownloadResult::Ok) DeleteFileW(part.c_str());
    else progress(got, r.installerBytes);
    return res;
}

LaunchResult StartInstaller(const std::wstring& path, const std::string& sha256, const std::string& version) {
    // Open for reading and let others only read: nothing can write, rename or delete the file while
    // this handle is open, so what runs is what was checked. The handle stays open until the installer
    // has started (Setup then closes Settings, and the handle with it).
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return LaunchResult::Failed;
    std::string have;
    if (!HashHandle(f, have) || have != sha256) { CloseHandle(f); return LaunchResult::Mismatch; }
    const std::wstring pending = UpdatePendingPath();
    if (!WriteTextFileAtomic(pending, version + "\n")) { CloseHandle(f); return LaunchResult::Failed; }

    SHELLEXECUTEINFOW sei{ sizeof(sei) };
    sei.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    sei.lpVerb = L"runas";
    sei.lpFile = path.c_str();
    sei.lpParameters = L"/UPDATE";
    sei.nShow = SW_SHOWNORMAL;
    const BOOL ok = ShellExecuteExW(&sei);
    const DWORD err = ok ? 0 : GetLastError();
    CloseHandle(f);
    if (ok) return LaunchResult::Started;
    DeleteFileW(pending.c_str());
    return err == ERROR_CANCELLED ? LaunchResult::Refused : LaunchResult::Failed;
}

std::string TakePendingUpdate() {
    const std::wstring p = UpdatePendingPath();
    std::string v;
    if (!ReadTextFileOk(p, v, 0)) return {};
    DeleteFileW(p.c_str());
    while (!v.empty() && (v.back() == '\n' || v.back() == '\r' || v.back() == ' ')) v.pop_back();
    return v;
}

void ClearDownloadedInstallers() {
    const std::wstring dir = UpdateDir();
    WIN32_FIND_DATAW fd;
    HANDLE fh = FindFirstFileW((dir + L"\\Wind-Setup-x64-*").c_str(), &fd);
    if (fh != INVALID_HANDLE_VALUE) {
        do { if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW((dir + L"\\" + fd.cFileName).c_str()); } while (FindNextFileW(fh, &fd));
        FindClose(fh);
    }
    RemoveDirectoryW(dir.c_str());   // only when empty
}

}  // namespace wind
