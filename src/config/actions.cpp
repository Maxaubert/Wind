// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
#include "actions.h"
#include "ini_edit.h"
#include "ini_keys.h"   // kUiOnlyKeys, kSessionKeys, RemoveIniKey
namespace wind {
static std::vector<std::string> Split(const std::string& s, char sep) {
    std::vector<std::string> out;
    size_t from = 0;
    for (;;) {
        const size_t at = s.find(sep, from);
        out.push_back(TrimWs(s.substr(from, at == std::string::npos ? at : at - from)));
        if (at == std::string::npos) return out;
        from = at + 1;
    }
}
bool SameExe(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    auto low = [](char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; };
    for (size_t i = 0; i < a.size(); ++i) if (low(a[i]) != low(b[i])) return false;
    return true;
}
bool IsRuleKey(const std::string& key) {
    if (key.empty() || key == "actions" || key == "profile" || key == "lockApps" || key == "noSwallowApps") return false;
    for (const char* k : kUiOnlyKeys) if (key == k) return false;
    for (const char* k : kSessionKeys) if (key == k) return false;
    return true;
}
std::vector<AppRule> ParseActions(const std::string& value) {
    std::vector<AppRule> rules;
    for (const std::string& part : Split(value, '|')) {
        const std::vector<std::string> f = Split(part, ':');
        if (f.size() != 4 || f[0].empty()) continue;
        if ((f[1] != "front" && f[1] != "running") || (f[2] != "on" && f[2] != "off")) continue;
        AppRule r;
        r.exe = f[0];
        r.front = f[1] == "front";
        r.on = f[2] == "on";
        for (const std::string& kv : Split(f[3], ',')) {
            const size_t eq = kv.find('=');
            if (eq == std::string::npos) continue;
            const std::string key = TrimWs(kv.substr(0, eq)), val = TrimWs(kv.substr(eq + 1));
            if (!IsRuleKey(key)) continue;
            bool found = false;
            for (auto& e : r.set) if (e.first == key) { e.second = val; found = true; }
            if (!found) r.set.emplace_back(key, val);
        }
        rules.push_back(r);
    }
    return rules;
}
std::string WriteActions(const std::vector<AppRule>& rules) {
    std::string out;
    for (const AppRule& r : rules) {
        if (!out.empty()) out += '|';
        out += r.exe + (r.front ? ":front:" : ":running:") + (r.on ? "on:" : "off:");
        for (size_t i = 0; i < r.set.size(); ++i)
            out += (i ? "," : "") + r.set[i].first + "=" + r.set[i].second;
    }
    return out;
}
std::string ActiveOverrides(const std::vector<AppRule>& rules, const std::string& frontExe,
                            const std::vector<std::string>& runningExes) {
    std::string out;
    for (const bool front : { false, true }) {
        for (auto r = rules.rbegin(); r != rules.rend(); ++r) {
            if (!r->on || r->front != front) continue;
            bool applies = front && SameExe(r->exe, frontExe);
            if (!front) for (const std::string& e : runningExes) applies = applies || SameExe(r->exe, e);
            if (!applies) continue;
            for (const auto& kv : r->set)
                if (front || kv.first.compare(0, 3, "app") != 0) out += kv.first + "=" + kv.second + "\n";
        }
    }
    return out;
}
std::string MigrateAppLists(const std::string& iniText, bool* changed) {
    if (changed) *changed = false;
    const auto vals = ReadIniValues(iniText);
    if (!vals.count("lockApps") && !vals.count("noSwallowApps")) return iniText;
    auto get = [&](const char* k) { auto it = vals.find(k); return it == vals.end() ? std::string() : it->second; };
    std::vector<AppRule> rules = ParseActions(get("actions"));
    auto add = [&](const char* list, const char* key) {
        for (const std::string& exe : Split(get(list), ',')) {
            if (exe.empty() || exe.find_first_of(":|") != std::string::npos) continue;
            AppRule* hit = nullptr;
            for (AppRule& r : rules) if (r.front && SameExe(r.exe, exe)) { hit = &r; break; }
            if (!hit) { rules.push_back({ exe, true, true, {} }); hit = &rules.back(); }
            bool has = false;
            for (const auto& kv : hit->set) has = has || kv.first == key;
            if (!has) hit->set.emplace_back(key, "1");
        }
    };
    add("lockApps", "appMouseLocked");
    add("noSwallowApps", "appShareKeys");
    const std::string out = RemoveIniKey(RemoveIniKey(iniText, "lockApps"), "noSwallowApps");
    if (changed) *changed = true;
    return rules.empty() ? out : UpdateIniText(out, "actions", WriteActions(rules));
}
}  // namespace wind
