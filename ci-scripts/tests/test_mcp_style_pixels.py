"""Guard the macOS bicolor rounding boundary and keep coverage exact."""

import sys
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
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
