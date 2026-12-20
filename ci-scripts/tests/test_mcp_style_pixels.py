"""Guard the macOS rounding boundaries for rendered previews."""

import sys
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from mcp_group_cases import _check_reopened_pixels
from mcp_style_type_cases import _check_style_pixels


class StylePixels(unittest.TestCase):
    @patch.object(sys, "platform", "darwin")
    def test_bicolor_rounding(self):
        pixel = (50, 55, 201, 208)
        adjacent = (51, 55, 201, 208)
        _check_style_pixels(self, "bicolor", [pixel], [adjacent])
        for kind, values in [
            ("bicolor", [(52, 55, 201, 208)]),
            ("bicolor", [(50, 55, 201, 209)]),
            ("bicolor", [adjacent, adjacent]),
            ("solid", [adjacent]),
        ]:
            with self.subTest(kind=kind, values=values), self.assertRaises(AssertionError):
                _check_style_pixels(self, kind, [pixel] * len(values), values)

    @patch.object(sys, "platform", "win32")
    def test_other_platforms_are_exact(self):
        with self.assertRaises(AssertionError):
            _check_style_pixels(self, "bicolor", [(50, 55, 201, 208)], [(51, 55, 201, 208)])

    @patch.object(sys, "platform", "darwin")
    def test_overlap_rounding(self):
        for alpha in (127, 143, 191):
            low, high = (0, 0, 0, alpha), (0, 0, 0, alpha + 1)
            _check_reopened_pixels(self, "overlap-order", [low, high], [high, low])
        for red, green, blue in [(52, 10, 15), (157, 30, 45)]:
            a, b = (red, green, blue, 255), (red + 1, green, blue, 255)
            _check_reopened_pixels(self, "overlap-order", [a, b], [b, a])
        for old, new in [
            ((52, 10, 15, 255), (54, 10, 15, 255)),
            ((52, 10, 15, 255), (53, 11, 15, 255)),
            ((210, 40, 60, 255), (209, 40, 60, 255)),
            ((0, 0, 0, 127), (0, 0, 0, 129)),
            ((0, 0, 0, 127), (1, 0, 0, 128)),
            ((1, 0, 0, 127), (1, 0, 0, 128)),
            ((0, 0, 0, 1), (0, 0, 0, 0)),
            ((0, 0, 0, 254), (0, 0, 0, 255)),
        ]:
            with self.subTest(old=old, new=new), self.assertRaises(AssertionError):
                _check_reopened_pixels(self, "overlap-order", [old], [new])
        with self.assertRaises(AssertionError):
            _check_reopened_pixels(self, "whole-boundary", [low], [high])

    @patch.object(sys, "platform", "darwin")
    def test_artistic_solid_rounding(self):
        a, b = (9, 0, 2, 136), (9, 0, 2, 137)
        _check_style_pixels(self, "artistic_solid", [a], [b])
        for values in [[b, b], [(9, 0, 2, 138)], [(10, 0, 2, 137)]]:
            with self.assertRaises(AssertionError):
                _check_style_pixels(self, "artistic_solid", [a] * len(values), values)

    @patch.object(sys, "platform", "linux")
    def test_alpha_rounding_is_mac_only(self):
        a, b = (0, 0, 0, 127), (0, 0, 0, 128)
        with self.assertRaises(AssertionError):
            _check_reopened_pixels(self, "overlap-order", [a], [b])
        with self.assertRaises(AssertionError):
            _check_style_pixels(self, "artistic_solid", [a], [b])
