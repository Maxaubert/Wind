// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#include "update_check.h"
#include <cstdio>
#include <cstdlib>
#ifndef WIND_TESTS
#include <windows.h>
#include <winhttp.h>
#endif

namespace wind {

bool ParseVersion(const std::string& text, int out[3]) {
    size_t i = (!text.empty() && (text[0] == 'v' || text[0] == 'V')) ? 1 : 0;
    for (int part = 0; part < 3; ++part) {
        if (i >= text.size() || text[i] < '0' || text[i] > '9') return false;
        int v = 0;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9') { v = v * 10 + (text[i] - '0'); if (v > 100000) return false; ++i; }
        out[part] = v;
        if (part < 2) { if (i >= text.size() || text[i] != '.') return false; ++i; }
    }
    return i == text.size() || text[i] == '-' || text[i] == '+';   // "0.35.0-alpha.x" still parses
}

bool IsNewerVersion(const std::string& candidate, const std::string& current) {
    int a[3], b[3];
    if (!ParseVersion(candidate, a) || !ParseVersion(current, b)) return false;
    for (int i = 0; i < 3; ++i) if (a[i] != b[i]) return a[i] > b[i];
    return false;
}

// The JSON string that starts at s[i] (on its opening quote), unescaped. i moves past the closing quote.
static bool ReadJsonString(const std::string& s, size_t& i, std::string& out) {
    if (i >= s.size() || s[i] != '"') return false;
    out.clear();
    for (++i; i < s.size(); ++i) {
        char c = s[i];
        if (c == '"') { ++i; return true; }
        if (c != '\\') { out += c; continue; }
        if (++i >= s.size()) return false;
        switch (s[i]) {
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'u': {
                if (i + 4 >= s.size()) return false;
                unsigned cp = static_cast<unsigned>(std::strtoul(s.substr(i + 1, 4).c_str(), nullptr, 16));
                i += 4;
                // A surrogate pair: the second half follows as \uDCxx.
                if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 < s.size() && s[i + 1] == '\\' && s[i + 2] == 'u') {
                    unsigned lo = static_cast<unsigned>(std::strtoul(s.substr(i + 3, 4).c_str(), nullptr, 16));
                    if (lo >= 0xDC00 && lo <= 0xDFFF) { cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); i += 6; }
                }
                if (cp < 0x80) out += static_cast<char>(cp);
                else if (cp < 0x800) { out += static_cast<char>(0xC0 | (cp >> 6)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
                else if (cp < 0x10000) { out += static_cast<char>(0xE0 | (cp >> 12)); out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
                else { out += static_cast<char>(0xF0 | (cp >> 18)); out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F)); out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
                break;
            }
            default: out += s[i]; break;   // \" \\ \/
        }
    }
    return false;
}
// The string value of the first "key": "..." at or after `from`.
static bool StringField(const std::string& s, const std::string& key, std::string& out, size_t from = 0) {
    const std::string k = "\"" + key + "\"";
    for (size_t p = s.find(k, from); p != std::string::npos; p = s.find(k, p + 1)) {
        size_t i = p + k.size();
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
        if (i >= s.size() || s[i] != ':') continue;
        ++i;
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
        if (ReadJsonString(s, i, out)) return true;
    }
    return false;
}

static void SkipWs(const std::string& s, size_t& i) {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
}
// Moves i past one JSON value of any kind (strings may hold brackets and braces). False on bad data.
static bool SkipValue(const std::string& s, size_t& i) {
    SkipWs(s, i);
    if (i >= s.size()) return false;
    if (s[i] == '"') { std::string tmp; return ReadJsonString(s, i, tmp); }
    if (s[i] == '{' || s[i] == '[') {
        int depth = 0;
        while (i < s.size()) {
            const char c = s[i];
            if (c == '"') { std::string tmp; if (!ReadJsonString(s, i, tmp)) return false; continue; }
            if (c == '{' || c == '[') ++depth;
            else if (c == '}' || c == ']') { if (--depth == 0) { ++i; return true; } }
            ++i;
        }
        return false;
    }
    while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']') ++i;   // number, true, false, null
    return true;
}
// The size of the asset named `name` in the top-level "assets" array: each asset object is read key by
// key at its own level, so nested objects (uploader) and their URLs cannot be mistaken for it.
static long long AssetSize(const std::string& s, const std::string& name) {
    const size_t key = s.find("\"assets\"");
    if (key == std::string::npos) return 0;
    size_t i = s.find(':', key);
    if (i == std::string::npos) return 0;
    ++i; SkipWs(s, i);
    if (i >= s.size() || s[i] != '[') return 0;
    ++i;
    for (;;) {
        SkipWs(s, i);
        if (i >= s.size() || s[i] != '{') return 0;   // the end of the array, or bad data
        ++i;
        std::string assetName; long long size = -1;
        for (;;) {
            SkipWs(s, i);
            if (i < s.size() && s[i] == '}') { ++i; break; }
            std::string k;
            if (!ReadJsonString(s, i, k)) return 0;
            SkipWs(s, i);
            if (i >= s.size() || s[i] != ':') return 0;
            ++i; SkipWs(s, i);
            if (k == "name" && i < s.size() && s[i] == '"') { if (!ReadJsonString(s, i, assetName)) return 0; }
            else if (k == "size") { size = std::atoll(s.c_str() + i); if (!SkipValue(s, i)) return 0; }
            else if (!SkipValue(s, i)) return 0;
            SkipWs(s, i);
            if (i < s.size() && s[i] == ',') ++i;
        }
        if (assetName == name && size > 0) return size;
        SkipWs(s, i);
        if (i < s.size() && s[i] == ',') ++i;
    }
}

ReleaseInfo ParseLatestRelease(const std::string& json) {
    ReleaseInfo r;
    std::string tag, body;
    int v[3];
    if (StringField(json, "tag_name", tag) && ParseVersion(tag, v))
        r.version = std::to_string(v[0]) + "." + std::to_string(v[1]) + "." + std::to_string(v[2]);
    if (StringField(json, "body", body)) r.whatsNew = WhatsNewSection(body);
    r.installerBytes = AssetSize(json, "Wind-Setup-x64.exe");   // the installer with the stable name
    return r;
}

std::string WhatsNewSection(const std::string& body) {
    std::string text = body;
    for (size_t p; (p = text.find('\r')) != std::string::npos;) text.erase(p, 1);
    const std::string head = "## What's new";
    size_t p = text.find(head);
    if (p == std::string::npos) return {};
    p = text.find('\n', p);
    if (p == std::string::npos) return {};
    size_t end = text.find("\n## ", p);
    std::string s = text.substr(p + 1, end == std::string::npos ? std::string::npos : end - p - 1);
    while (!s.empty() && (s.back() == '\n' || s.back() == ' ')) s.pop_back();
    size_t a = s.find_first_not_of("\n ");
    return a == std::string::npos ? std::string() : s.substr(a);
}

std::vector<UpdateNote> ParseNotes(const std::string& section) {
    std::vector<UpdateNote> out;
    size_t start = 0;
    bool joinable = false;   // the last line was part of a kept top-level bullet
    while (start <= section.size()) {
        size_t nl = section.find('\n', start);
        std::string line = section.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
        start = nl == std::string::npos ? section.size() + 1 : nl + 1;
        // A wrapped bullet goes on in indented lines: join them on. A nested "- " sub-point does not.
        if (!line.empty() && line[0] == ' ') {
            const size_t a = line.find_first_not_of(' ');
            const bool sub = a != std::string::npos && line[a] == '-' && a + 1 < line.size() && line[a + 1] == ' ';
            if (sub) joinable = false;
            else if (joinable && a != std::string::npos) out.back().text += " " + line.substr(a);
            continue;
        }
        joinable = false;
        if (line.size() < 3 || line[0] != '-' || line[1] != ' ') continue;   // top-level bullets only
        std::string text = line.substr(2);
        UpdateNote n{ "new", text };
        for (const char* k : { "New:", "Faster:", "Fixed:" }) {
            const std::string pre = k;
            if (text.compare(0, pre.size(), pre) == 0) {
                n.kind = pre == "New:" ? "new" : pre == "Faster:" ? "faster" : "fixed";
                size_t a = text.find_first_not_of(' ', pre.size());
                n.text = a == std::string::npos ? std::string() : text.substr(a);
                if (!n.text.empty() && n.text[0] >= 'a' && n.text[0] <= 'z') n.text[0] = static_cast<char>(n.text[0] - 'a' + 'A');
            }
        }
        if (!n.text.empty()) { out.push_back(n); joinable = true; }
    }
    return out;
}

std::string ReleasePageUrl(const std::string& version) {
    int v[3];
    if (!ParseVersion(version, v)) return {};
    return "https://github.com/Maxaubert/Wind/releases/tag/v" + std::to_string(v[0]) + "." + std::to_string(v[1]) + "." + std::to_string(v[2]);
}

static std::string JsonStr(const std::string& s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += static_cast<char>(c); }
        else if (c == '\n') o += "\\n";
        else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += static_cast<char>(c);
    }
    return o + "\"";
}

std::string UpdateInfoJson(const std::string& status, const std::string& current, const ReleaseInfo* rel) {
    std::string j = "{\"type\":\"updateInfo\",\"status\":" + JsonStr(status) + ",\"current\":" + JsonStr(current);
    if (rel) {
        char mb[32];
        std::snprintf(mb, sizeof mb, "%.1f", static_cast<double>(rel->installerBytes) / (1024.0 * 1024.0));
        j += ",\"version\":" + JsonStr(rel->version) + ",\"sizeMb\":" + (rel->installerBytes ? std::string(mb) : std::string("0")) + ",\"notes\":[";
        bool first = true;
        for (const auto& n : ParseNotes(rel->whatsNew)) {
            j += (first ? "" : ",") + std::string("{\"kind\":") + JsonStr(n.kind) + ",\"text\":" + JsonStr(n.text) + "}";
            first = false;
        }
        j += "]";
    }
    return j + "}";
}

#ifndef WIND_TESTS
bool FetchLatestRelease(std::string& json) {
    json.clear();
    bool ok = false;
    HINTERNET s = WinHttpOpen(L"Wind-Updater", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) return false;
    WinHttpSetTimeouts(s, 5000, 5000, 8000, 8000);
    HINTERNET c = WinHttpConnect(s, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", L"/repos/Maxaubert/Wind/releases/latest", nullptr, WINHTTP_NO_REFERER,
                                         WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    if (r && WinHttpSendRequest(r, L"Accept: application/vnd.github+json\r\n", (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(r, nullptr)) {
        DWORD code = 0, len = sizeof(code);
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &len, WINHTTP_NO_HEADER_INDEX);
        if (code == 200) {
            for (;;) {
                DWORD avail = 0;
                if (!WinHttpQueryDataAvailable(r, &avail) || avail == 0) break;
                if (json.size() + avail > (4u << 20)) { json.clear(); break; }   // a release page is a few KB
                std::string buf(avail, '\0');
                DWORD got = 0;
                if (!WinHttpReadData(r, buf.data(), avail, &got)) { json.clear(); break; }
                json.append(buf.data(), got);
            }
            ok = !json.empty();
        }
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return ok;
}
#endif

}  // namespace wind
