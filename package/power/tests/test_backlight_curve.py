#!/usr/bin/env python3
"""Host checks for the OPD2513 backlight hardware calibration."""

import subprocess
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[3]
HEADER = ROOT / "package" / "power" / "IcelandBacklightCurve.h"


PROGRAM = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "IcelandBacklightCurve.h"

using namespace IcelandBacklightCurve;

static unsigned checks;
static void check(bool ok, const char *message) {
    ++checks;
    if (!ok) {
        fprintf(stderr, "FAIL: %s\n", message);
        exit(1);
    }
}

int main() {
    struct Anchor { uint32_t level, nits; };
    const Anchor anchors[] = {
        { 410, 6 }, { 819, 30 }, { 1228, 74 }, { 1638, 140 }, { 2048, 229 },
        { 2457, 338 }, { 2866, 466 }, { 3276, 612 },
    };
    for (const Anchor &a : anchors) {
        check(levelToMilliNits(a.level) / 1000u == a.nits,
              "official calibration anchor");
    }

    check(levelToMilliNits(410) == 6300, "410 reports 6.300 nits");
    check(levelToMilliNits(1638) == 140900, "1638 reports 140.900 nits");
    check(levelToMilliNits(1723) == 159165, "1723 reports the measured 159.165 nits");
    check(levelToMilliNits(3276) == 612800, "3276 reports 612.800 nits");
    check(levelToMilliNits(kMaxLevel) == kMaxMilliNits,
          "manual ceiling reports 719 nits");

    check(levelToMilliNits(0) == 0, "zero level is off");
    check(levelToMilliNits(1) == kMinMilliNits,
          "nonzero low level uses the display minimum");
    check(milliNitsToLevel(0) == 0, "zero nits is off");
    check(milliNitsToLevel(1) == kMinLevel, "tiny positive request stays visible");
    check(milliNitsToLevel(kMinMilliNits) == kMinLevel,
          "minimum product luminance uses the minimum visible level");
    check(milliNitsToLevel(kMaxMilliNits) == kMaxLevel,
          "maximum request reaches the manual ceiling");
    check(milliNitsToLevel(kMaxMilliNits + 100000u) == kMaxLevel,
          "oversized request clamps to the manual ceiling");

    uint32_t previous = 0;
    for (uint32_t level = 1; level <= kMaxLevel; ++level) {
        const uint32_t milli = levelToMilliNits(level);
        check(milli >= previous, "level-to-nits is monotonic");
        previous = milli;
    }
    previous = 0;
    for (uint32_t milli = 1; milli <= kMaxMilliNits + 10000u; milli += 17u) {
        const uint32_t level = milliNitsToLevel(milli);
        check(level >= previous, "nits-to-level is monotonic");
        previous = level;
        if (milli >= kMinMilliNits && milli <= kMaxMilliNits) {
            check(levelToMilliNits(level) >= milli,
                  "inverse never selects a dimmer level than requested");
        }
    }
    for (uint32_t level = kMinLevel; level <= kMaxLevel; ++level) {
        const uint32_t roundtrip = milliNitsToLevel(levelToMilliNits(level));
        check(abs((int)roundtrip - (int)level) <= 1,
              "level roundtrip is within one hardware step");
    }

    check(kMarketingSampleCount == 17u, "17-point CoreBrightness marketing table");
    check(marketingSampleLevel(0) == kMinLevel, "marketing table starts at visible minimum");
    check(marketingSampleLevel(16) == kMaxLevel, "marketing table ends at manual ceiling");
    check(marketingSampleMilliNits(0) == kMinMilliNits, "first marketing sample is 2 nits");
    check(marketingSampleMilliNits(16) == kMaxMilliNits, "last marketing sample is 719 nits");
    check(marketingSampleMilliNits(8) / 1000u == kMidNits,
          "middle marketing sample agrees with kMidNits");
    previous = 0;
    for (uint32_t i = 0; i < kMarketingSampleCount; ++i) {
        const uint32_t milli = marketingSampleMilliNits(i);
        check(milli > previous, "marketing samples strictly increase");
        previous = milli;
    }

    printf("PASS: %u backlight curve checks\n", checks);
    return 0;
}
"""


class BacklightCurveTests(unittest.TestCase):
    def test_calibration_curve_and_inverse(self):
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / "curve.cpp"
            binary = Path(tmp) / "curve"
            source.write_text(PROGRAM)
            subprocess.run(
                [
                    "c++",
                    "-std=c++17",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    "-fsanitize=address,undefined",
                    "-I",
                    str(HEADER.parent),
                    str(source),
                    "-o",
                    str(binary),
                ],
                check=True,
            )
            result = subprocess.run(
                [str(binary)], check=True, capture_output=True, text=True
            )
            self.assertIn("PASS:", result.stdout)


if __name__ == "__main__":
    unittest.main()
