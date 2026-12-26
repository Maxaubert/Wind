// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
// vmouse: real HID pointer motion through Karabiner's virtual HID device (test harness for Wind).
// Run as root. Reads stdin lines: "move <dx> <dy> <count> <interval_ms>", "wheel <notches> <count> <interval_ms>",
// "type <text> [ms]" (a-z, 0-9, _ = space, < = backspace, > = tab, ^ = escape), "button <n> down|up", "ctrl down|up",
// "mod opt|shift|cmd down|up", "key <hid usage, hex> down|up" (hold any key, e.g. 68 = F13),
// "pan <vx> <vy> <hz> <leg_ms> <secs>" (a steady square pan, see below), "quit".
#include <atomic>
#include <iostream>
#include <sstream>
#include <thread>
#include <cmath>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <pqrs/karabiner/driverkit/virtual_hid_device_driver.hpp>
#include <pqrs/karabiner/driverkit/virtual_hid_device_service.hpp>

namespace kd = pqrs::karabiner::driverkit;

int main() {
  pqrs::dispatcher::extra::initialize_shared_dispatcher();
  auto client = std::make_unique<kd::virtual_hid_device_service::client>();
  std::atomic<bool> ready(false), kbReady(false);
  client->connected.connect([&] {
    client->async_virtual_hid_pointing_initialize();
    kd::virtual_hid_device_service::virtual_hid_keyboard_parameters parameters;
    parameters.set_country_code(pqrs::hid::country_code::us);
    client->async_virtual_hid_keyboard_initialize(parameters);
  });
  client->virtual_hid_keyboard_ready.connect([&](auto&& r) { if (r) kbReady = true; });
  client->connect_failed.connect([](auto&& e) { std::cerr << "connect_failed " << e << std::endl; });
  client->virtual_hid_pointing_ready.connect([&](auto&& r) { if (r && !ready) { ready = true; std::cout << "ready" << std::endl; } });
  client->async_start();
  for (int i = 0; i < 100 && (!ready || !kbReady); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
  if (!ready) { std::cerr << "not ready" << std::endl; return 1; }
  kd::virtual_hid_device_driver::hid_report::pointing_input report;
  // Modifiers held by "mod": every key report carries them (Cmd+Space), until "mod ... up".
  kd::virtual_hid_device_driver::hid_report::keyboard_input held;
  std::string line;
  while (std::getline(std::cin, line)) {
    std::istringstream in(line);
    std::string cmd; in >> cmd;
    if (cmd == "move") {
      int dx = 0, dy = 0, n = 1, ms = 8; in >> dx >> dy >> n >> ms;
      for (int i = 0; i < n; ++i) {
        report.x = static_cast<uint8_t>(static_cast<int8_t>(dx));
        report.y = static_cast<uint8_t>(static_cast<int8_t>(dy));
        client->async_post_report(report);
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
      }
      report.x = 0; report.y = 0;
      client->async_post_report(report);
    } else if (cmd == "type") {
      // type <text>: lowercase letters, digits and '_' for space; real HID key presses
      std::string text; in >> text;
      int ms = 120; in >> ms;
      for (char ch : text) {
        uint16_t u = 0;
        if (ch >= 'a' && ch <= 'z') u = 0x04 + (ch - 'a');
        else if (ch >= '1' && ch <= '9') u = 0x1E + (ch - '1');
        else if (ch == '0') u = 0x27;
        else if (ch == '_') u = 0x2C;   // space
        else if (ch == '<') u = 0x2A;   // backspace
        else if (ch == '>') u = 0x2B;   // tab
        else if (ch == '^') u = 0x29;   // escape
        if (!u) continue;
        auto kr = held;
        kr.keys.insert(u);
        client->async_post_report(kr);
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        client->async_post_report(held);
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
      }
    } else if (cmd == "circle") {
      // circle <radius counts per report> <reports> <interval_ms> <turns>: smooth round path,
      // fractional deltas carried so the integer reports trace the circle exactly
      double r = 1, turns = 1; int n = 100, ms = 1; in >> r >> n >> ms >> turns;
      double ax = 0, ay = 0;
      for (int i = 0; i < n; ++i) {
        double a = 2 * M_PI * turns * i / n;
        ax += r * cos(a); ay += r * sin(a);
        int ix = (int)lround(ax), iy = (int)lround(ay);
        ax -= ix; ay -= iy;
        report.x = static_cast<uint8_t>(static_cast<int8_t>(ix));
        report.y = static_cast<uint8_t>(static_cast<int8_t>(iy));
        client->async_post_report(report);
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
      }
      report.x = 0; report.y = 0;
      client->async_post_report(report);
    } else if (cmd == "pan") {
      // pan <vx> <vy> <hz> <leg_ms> <secs>: reports at a steady <hz> (absolute deadlines on a time-constraint
      // thread) moving vx counts/s right, then vy down, then left, then up, <leg_ms> each, for <secs>; fractional
      // counts carried. "move" sleeps per report and every command ends in a 60 ms wait, so "move 14 0 6 8" in a
      // loop came out at 50 reports/s in bursts, and 1 ms intervals at about 390/s (perf_bench, 2026-12-24).
      double vx = 1750, vy = 1125, hz = 125, leg = 48, secs = 1; in >> vx >> vy >> hz >> leg >> secs;
      mach_timebase_info_data_t tb; mach_timebase_info(&tb);
      auto toAbs = [&](double s) { return (uint64_t)(s * 1e9 * tb.denom / tb.numer); };
      thread_time_constraint_policy_data_t pol;
      pol.period = (uint32_t)toAbs(1 / hz); pol.computation = (uint32_t)toAbs(0.0002);
      pol.constraint = (uint32_t)toAbs(0.0005); pol.preemptible = 1;
      thread_policy_set(mach_thread_self(), THREAD_TIME_CONSTRAINT_POLICY, (thread_policy_t)&pol, THREAD_TIME_CONSTRAINT_POLICY_COUNT);
      long n = lround(secs * hz); double ax = 0, ay = 0;
      uint64_t t0 = mach_absolute_time();
      for (long i = 0; i < n; ++i) {
        int side = (int)(fmod(i / hz * 1000, 4 * leg) / leg);
        double dx = side == 0 ? vx : side == 2 ? -vx : 0, dy = side == 1 ? vy : side == 3 ? -vy : 0;
        ax += dx / hz; ay += dy / hz;
        int ix = (int)lround(ax), iy = (int)lround(ay);
        ax -= ix; ay -= iy;
        report.x = static_cast<uint8_t>(static_cast<int8_t>(ix));
        report.y = static_cast<uint8_t>(static_cast<int8_t>(iy));
        client->async_post_report(report);
        mach_wait_until(t0 + toAbs((i + 1) / hz));
      }
      report.x = 0; report.y = 0;
      client->async_post_report(report);
      thread_standard_policy_data_t std_pol = {};
      thread_policy_set(mach_thread_self(), THREAD_STANDARD_POLICY, (thread_policy_t)&std_pol, THREAD_STANDARD_POLICY_COUNT);
    } else if (cmd == "ctrl") {
      // ctrl down|up: hold the left control key (for Ctrl+scroll)
      std::string st; in >> st;
      kd::virtual_hid_device_driver::hid_report::keyboard_input kr;
      if (st == "down") kr.modifiers.insert(kd::virtual_hid_device_driver::hid_report::modifier::left_control);
      client->async_post_report(kr);
    } else if (cmd == "mod") {
      // mod opt|shift|cmd down|up: hold a modifier on the virtual keyboard (screenshot selection tests,
      // Cmd+Space for Spotlight)
      std::string m, st; in >> m >> st;
      using mod = kd::virtual_hid_device_driver::hid_report::modifier;
      auto which = m == "shift" ? mod::left_shift : m == "cmd" ? mod::left_command : mod::left_option;
      if (st == "down") held.modifiers.insert(which); else held.modifiers.erase(which);
      client->async_post_report(held);
    } else if (cmd == "wheel") {
      // wheel <notches> <count> <interval_ms>: one report per notch step
      int w = 1, n = 1, ms = 50; in >> w >> n >> ms;
      for (int i = 0; i < n; ++i) {
        report.vertical_wheel = static_cast<uint8_t>(static_cast<int8_t>(w));
        client->async_post_report(report);
        report.vertical_wheel = 0;
        client->async_post_report(report);
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
      }
    } else if (cmd == "key") {
      // key <usage hex> down|up: hold or release one key (Secure Input tests hold F13 = 0x68)
      std::string hex, st; in >> hex >> st;
      uint16_t u = static_cast<uint16_t>(std::stoul(hex, nullptr, 16));
      if (st == "down") held.keys.insert(u); else held.keys.erase(u);
      client->async_post_report(held);
    } else if (cmd == "button") {
      int b = 1; std::string st; in >> b >> st;
      if (st == "down") report.buttons.insert(b); else report.buttons.erase(b);
      report.x = 0; report.y = 0;
      client->async_post_report(report);
    } else if (cmd == "quit") break;
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    std::cout << "ok" << std::endl;
  }
  client->async_virtual_hid_pointing_terminate();
  client->async_virtual_hid_keyboard_terminate();
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  client = nullptr;
  pqrs::dispatcher::extra::terminate_shared_dispatcher();
  return 0;
}
