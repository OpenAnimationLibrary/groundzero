"""META assistants and replicators (w5-styles-raster item 20, slices M1 to M4).

A META level (`.tzm`) holds assistant and replicator objects per drawing. These cases check
the type catalog, the objects as drawing content (create, inspect, edit, save, reopen and the
editor's own loader), the lifecycle of META levels and the refusal of foreign files.
"""

from __future__ import annotations

from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

ASSISTANTS = (
    "assistantEllipse",
    "assistantFisheye",
    "assistantLine",
    "assistantPerspective",
    "assistantVanishingPoint",
)
REPLICATORS = (
    "replicatorAffine",
    "replicatorGrid",
    "replicatorJitter",
    "replicatorMirror",
    "replicatorStar",
)


def _types(case: NativeAcceptance) -> dict[str, dict[str, Any]]:
    catalog = case.success("assistants.types", {})
    case.assertEqual(catalog["profile"], "assistants-v1")
    case.assertEqual(catalog["multiplier_limit"], 256)
    return {row["type"]: row for row in catalog["types"]}


def _names(rows: list[dict[str, Any]]) -> set[str]:
    return {row["name"] for row in rows}


@acceptance_case
def assistant_types_list_every_registered_type(case: NativeAcceptance) -> None:
    """List the five assistants and five replicators with their controls; jitter is refused.

    Args:
        case: A fresh native worker acceptance fixture.
    """
    types = _types(case)
    case.assertEqual(sorted(types), sorted(ASSISTANTS + REPLICATORS))
    for name, row in types.items():
        properties = _names(row["properties"])
        case.assertNotIn("enabled", properties, name)
        expected = {"skipFirst", "skipLast"} if name in REPLICATORS else {"magnetism"}
        case.assertLessEqual(expected, properties, name)
        jitter = name == "replicatorJitter"
        case.assertEqual(row["creatable"], not jitter, name)
        case.assertEqual(row["refusal"], "nondeterministic" if jitter else None, name)
    case.assertEqual(_names(types["assistantLine"]["points"]), {"a", "b", "grid0", "grid1"})
    case.assertEqual(_names(types["replicatorMirror"]["points"]), {"a", "b"})
    count = next(row for row in types["replicatorStar"]["properties"] if row["name"] == "count")
    case.assertEqual(count["type"], "int")
    case.assertIsNotNone(count["maximum"])
    magnetism = next(
        row for row in types["assistantLine"]["properties"] if row["name"] == "magnetism"
    )
    case.assertEqual((magnetism["type"], magnetism["minimum"]), ("double", 0))
    case.assertEqual(case.success("assistants.types", {})["types"], list(types.values()))
