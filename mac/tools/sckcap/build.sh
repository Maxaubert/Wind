#!/bin/zsh
# Copyright (c) 2026 Max Aubert. All rights reserved.
# Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
# Builds tools/sckcap/sckcap: pixel truth for the REAL cursor on screen (two ScreenCaptureKit streams, with and
# without the cursor, paired by frame). Needs Screen Recording for the terminal. Calibrated 2026-12-23: the real
# cursor at 1x in 93 of 93 pairs, none while zoomed with Wind's cursor. Used by scripts/health_truth.py.
set -euo pipefail
cd "${0:A:h}"
swiftc -O -swift-version 5 sckcap.swift -o sckcap
echo "built tools/sckcap/sckcap"
