# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise the shared ABI through its offline renderer and independent PCM oracle."""
import ctypes
import sys
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from check_api_pcm import check


class PublicApiTests(unittest.TestCase):
    def test_historical_pcm_through_shared_library(self):
        report = check(ROOT / 'build/render_api')
        for case in report['cases']:
            with self.subTest(text=case['text'], rate=case['rate'], pitch=case['pitch']):
                self.assertTrue(case['match'], case)


class SharedCalibrationTests(unittest.TestCase):
    def test_levels_match_former_nvda_formula(self):
        """NVDA used to compute levels in Python: the shared C code must agree
        for every NVDA percentage, so NVDA sounds exactly as before."""
        lib = ctypes.CDLL(str(ROOT / 'build/libsynthe3.so'))
        lib.s3_api_levels.argtypes = [ctypes.c_int32, ctypes.c_int32,
                                      ctypes.POINTER(ctypes.c_int32), ctypes.POINTER(ctypes.c_int32)]
        for percent in range(101):
            value = 2 * percent - 100
            if value <= 0:
                speed = round(4 + value * 4 / 100)
            else:
                calibrated = value * 80 / 54 if value <= 54 else 80 + (value - 54) * 20 / 46
                speed = round(4 + calibrated * 11 / 100)
            height = round(5 + value * (5 if value < 0 else 10) / 100)
            rate, pitch = ctypes.c_int32(), ctypes.c_int32()
            self.assertEqual(lib.s3_api_levels(value, value, ctypes.byref(rate), ctypes.byref(pitch)), 0)
            self.assertEqual((rate.value, pitch.value), (speed, height), percent)
