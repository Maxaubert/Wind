// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
// Actions: settings that differ while a program is running or in front. Pure (no <windows.h>).
//
// A rule stores only the settings that are its own. Presence is what makes a setting the rule's own, never
// its value: a stored value equal to the global one still stays put when the global one changes, and a
// setting the rule does not store follows the global one. The rules never write to the global settings.
//
// One ini key holds them all, so every edit is one atomic write:
//   actions=<exe>:<front|running>:<on|off>:<key>=<value>,<key>=<value>|<next rule>
// ':' and '|' cannot occur in a Windows file name, so the exe needs no escaping.
#pragma once
#include <string>
#include <utility>
#include <vector>
namespace wind {
struct AppRule {
    std::string exe;        // bare file name, matched case-insensitively
    bool front = false;     // true: while in front; false: while running
    bool on = true;
    std::vector<std::pair<std::string, std::string>> set;   // the rule's own settings, in stored order
};
// Keys a rule may not set: the rules themselves, UI-only keys and the session-only screen colour.
bool IsRuleKey(const std::string& key);
// Malformed rules and settings are skipped, never fatal.
std::vector<AppRule> ParseActions(const std::string& value);
std::string WriteActions(const std::vector<AppRule>& rules);
// ASCII case-insensitive exe name equality.
bool SameExe(const std::string& a, const std::string& b);
// Ini lines for the rules that apply, lowest priority first, because ParseConfig's last line wins.
// In front beats running; within one kind the rule higher in the list wins. Decided per setting.
// The app* switches (mouse-locked, share keys, anchor) only count in an in-front rule.
std::string ActiveOverrides(const std::vector<AppRule>& rules, const std::string& frontExe,
                            const std::vector<std::string>& runningExes);
// One-time move of lockApps and noSwallowApps into in-front rules. Both keys are removed from the text.
std::string MigrateAppLists(const std::string& iniText, bool* changed = nullptr);
}  // namespace wind
