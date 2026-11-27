"""The live FX oracles' canonical form ignores only the native writer's address order."""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from mcp_live_fx_canonical import sorted_internal

BLUR = "<fxnode> <blur id='{a}'> <fxId> Blur01 </fxId> </blur> </fxnode>"
TWIN = (
    "<fxnode> <blur id='{b}'> <paramsLinkedTo> <blur id='{a}'/> </paramsLinkedTo>"
    " <fxId> Blur02 </fxId> </blur> </fxnode>"
)


def scene(first: str, second: str, a: int, b: int, terminal: str) -> str:
    internal = " ".join(part.format(a=a, b=b) for part in (first, second))
    return f"<internal>{internal}</internal> <terminal>{terminal.format(a=a, b=b)}</terminal>"


class SortedInternalTest(unittest.TestCase):
    def test_address_order_and_its_ids_do_not_matter(self) -> None:
        both = "<fxnode> <blur id='{a}'/> </fxnode> <fxnode> <blur id='{b}'/> </fxnode>"
        swapped = "<fxnode> <blur id='{b}'/> </fxnode> <fxnode> <blur id='{a}'/> </fxnode>"
        written = scene(BLUR, TWIN, 4, 5, both)
        reordered = scene(TWIN, BLUR, 5, 4, swapped)
        self.assertEqual(sorted_internal(written), sorted_internal(reordered))

    def test_the_member_that_writes_the_shared_params_does_not_matter(self) -> None:
        first = (
            "<fxnode> <blur id='{a}'> <params> <v> 7 </v> </params> <fxId> Blur01 </fxId>"
            " </blur> </fxnode>"
        )
        second = (
            "<fxnode> <blur id='{b}'> <paramsLinkedTo> <blur id='{a}'/> </paramsLinkedTo>"
            " <fxId> Blur02 </fxId> </blur> </fxnode>"
        )
        swapped_first = first.replace("Blur01", "Blur02")
        swapped_second = second.replace("Blur02", "Blur01")
        written = scene(first, second, 4, 5, "")
        rewritten = scene(swapped_first, swapped_second, 4, 5, "")
        self.assertEqual(sorted_internal(written), sorted_internal(rewritten))
        changed = scene(first.replace("7", "8"), second, 4, 5, "")
        self.assertNotEqual(sorted_internal(written), sorted_internal(changed))

    def test_an_effect_first_written_inside_a_port_is_the_same_effect(self) -> None:
        blur = "<blur id='{n}'> <v> 20 </v> <fxId> Blur01 </fxId> </blur>"
        glow = "<glow id='{n}'> <ports> <Source> {source} </Source> </ports> <fxId> Glow01 </fxId>"
        inline = (
            f"<internal><fxnode> {glow.format(n=3, source=blur.format(n=4))} </glow> </fxnode>"
            " <fxnode> <blur id='4'/> </fxnode></internal>"
        )
        reference = "<blur id='3'/>"
        apart = (
            f"<internal><fxnode> {blur.format(n=3)} </fxnode>"
            f" <fxnode> {glow.format(n=4, source=reference)} </glow> </fxnode></internal>"
        )
        self.assertEqual(sorted_internal(inline), sorted_internal(apart))
        self.assertNotEqual(sorted_internal(inline), sorted_internal(apart.replace("20", "21")))

    def test_a_link_to_another_effect_still_differs(self) -> None:
        linked = scene(BLUR, TWIN, 4, 5, "")
        relinked = linked.replace("<paramsLinkedTo> <blur id='4'/>", "<paramsLinkedTo> <x id='9'/>")
        self.assertNotEqual(sorted_internal(linked), sorted_internal(relinked))

    def test_a_changed_value_still_differs(self) -> None:
        written = scene(BLUR, TWIN, 4, 5, "")
        self.assertNotEqual(
            sorted_internal(written), sorted_internal(written.replace("Blur02", "Blur03"))
        )


if __name__ == "__main__":
    unittest.main()
