// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#include "ini_keys.h"
#include "ini_edit.h"
#include "config.h"   // DefaultIniText: the built-in default of every templated key
#include <map>
#include <sstream>
namespace wind {
std::string ResetSessionKeys(const std::string& liveText) {
    static const std::map<std::string, std::string> defaults = ReadIniValues(DefaultIniText());
    const auto vals = ReadIniValues(liveText);
    std::string out = liveText;
    for (const char* k : kSessionKeys) {
        auto v = vals.find(k);
        auto d = defaults.find(k);
        if (v != vals.end() && d != defaults.end() && v->second != d->second) out = UpdateIniText(out, k, d->second);
    }
    return out;
}
std::string RemoveIniKey(const std::string& iniText, const std::string& key) {
    std::istringstream in(iniText);
    std::string line, out;
    while (std::getline(in, line)) {
        const std::string t = TrimWs(line);
        const size_t eq = t.find('=');
        if (eq == std::string::npos || TrimWs(t.substr(0, eq)) != key) out += line + "\n";
    }
    return out;
}
std::string DropProfileKeys(const std::string& iniText) {
    const auto v = ReadIniValues(iniText);
    if (!v.count("profile") && !v.count("trayInProfiles")) return iniText;
    return RemoveIniKey(RemoveIniKey(iniText, "profile"), "trayInProfiles");
}
bool ParseIniTmpName(const std::wstring& fileName, unsigned long& pid) {
    auto low = [](wchar_t c) { return (c >= L'A' && c <= L'Z') ? (wchar_t)(c + 32) : c; };
    const std::wstring tmp = L".tmp", ini = L".ini";
    if (fileName.size() <= tmp.size() + ini.size() + 2) return false;   // stem + ".ini" + "." + digit + ".tmp"
    const size_t end = fileName.size() - tmp.size();
    for (size_t i = 0; i < tmp.size(); ++i) if (low(fileName[end + i]) != tmp[i]) return false;
    size_t d = end;
    while (d > 0 && fileName[d - 1] >= L'0' && fileName[d - 1] <= L'9') --d;
    if (d == end || d == 0 || fileName[d - 1] != L'.' || end - d > 10) return false;
    const size_t stemEnd = d - 1;   // the "." before the pid
    if (stemEnd < ini.size() + 1) return false;
    for (size_t i = 0; i < ini.size(); ++i) if (low(fileName[stemEnd - ini.size() + i]) != ini[i]) return false;
    unsigned long long v = 0;
    for (size_t i = d; i < end; ++i) v = v * 10 + (unsigned)(fileName[i] - L'0');
    if (v > 0xFFFFFFFFULL) return false;
    pid = (unsigned long)v;
    return true;
}
}
