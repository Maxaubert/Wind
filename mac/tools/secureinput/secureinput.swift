// Copyright (c) 2026 Max Aubert. All rights reserved.
// Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
// secureinput: turns macOS Secure Event Input on, as a focused password field does (Bitwarden's
// unlock window, Terminal's Secure Keyboard Entry), prints "on", and turns it off on "off" or EOF
// from stdin. For scripts/e2e_secure.py. Build: swiftc -O secureinput.swift -o <out>.
import Carbon

EnableSecureEventInput()
print(IsSecureEventInputEnabled() ? "on" : "failed"); fflush(stdout)
while let line = readLine(), line != "off" {}
DisableSecureEventInput()
print("off"); fflush(stdout)
