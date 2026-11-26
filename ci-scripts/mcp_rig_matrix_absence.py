"""The absence check of the rig parity matrix.

Three things are held back until they are proven:

- every tool of a W6 family (`control.`, `rig.pin.`, `deformer.`, `pose.`, `subxsheet.` and the
  rest of `FAMILIES`) is advertised only with a parity row, in this matrix or, for the drawing
  families, in `mcp_drawing_matrix.json`: a lane that adds a tool of a family cannot leave the
  tool without its proofs listed, even if it also leaves the matrix scope data alone;
- no rig, animation or timing tool declares undo (`effects.undo`), has an undo or redo name or
  describes itself as undoable or reversible: the detached worker keeps no history (D-W6R-1);
- capabilities a contract keeps out are recorded as `absent` and no tool advertises them until
  their row is proven: a solver tool beside `rig.ik.apply` (RA-9), pose file exchange (RA-10,
  W7:15), and mapping a rig onto another mechanism or compensating for its proportions, which
  `retarget.propose` and `retarget.apply` do not do (RA-14, DRW-21 F2).

`mcp_rig_matrix.json` records each capability as `absent` or `proven`, as the drawing matrix does.
Each rule reads a tool descriptor as `automation.capabilities` lists it; handed only names, as the
static check is, a rule can still match on the name.
"""

from __future__ import annotations

import json
import re
from collections.abc import Callable
from pathlib import Path
from typing import Any

import mcp_drawing_matrix_absence as drawing_absence
from mcp_drawing_matrix_evidence import Reach

ROOT = Path(__file__).resolve().parents[1]
DRAWING_DATA_PATH = ROOT / "ci-scripts" / "mcp_drawing_matrix.json"
FAMILIES = (
    "control.",
    "rig.pin.",
    "rig.ik.",
    "rig.skeleton.",
    "deformer.",
    "tracker.",
    "plastic.",
    "pose.",
    "retarget.",
    "inbetween.",
    "subxsheet.",
    "expression.",
    "note.",
    "annotation_column.",
    "cell_mark.",
    "curve_data.",
)
RETARGET_TOOLS = frozenset({"retarget.propose", "retarget.apply"})
OTHER_MECHANISM = re.compile(r"mechanism|skeleton|plastic|deformer", re.I)
PROPORTION = re.compile(r"proportion|compensat|limb|bone_length|rest_length", re.I)
UNDO_NAME = re.compile(r"(^|\.)(undo|redo)(\.|$)")
UNDO_WORD = re.compile(r"\b(undo|undone|undoable|redo|reversible)\b", re.I)
NEGATION = re.compile(r"\b(no|not|never|cannot|without|none)\b|n't", re.I)
SENTENCE = re.compile(r"(?<=[.!?])\s+")

Descriptors = dict[str, dict[str, Any]]


def is_live(tool: str) -> bool:
    """Whether a tool is a live editor variant, which carries its own undo."""
    return tool.startswith("live.")


def claims_undo(tool: dict[str, Any]) -> bool:
    """Whether a descriptor declares undo or has a sentence that offers it.

    A sentence that denies undo ("no undo", "is not undoable") is not a claim.
    """
    if tool.get("effects", {}).get("undo", "none") != "none":
        return True
    for sentence in SENTENCE.split(tool.get("description", "")):
        if UNDO_WORD.search(sentence) and not NEGATION.search(sentence):
            return True
    return False


def rig_undo(tools: Descriptors, scope: set[str]) -> list[str]:
    """Tools of the rig matrix's scope that declare or describe undo, or are named for it."""
    return sorted(
        name
        for name, tool in tools.items()
        if name in scope and (UNDO_NAME.search(name) or claims_undo(tool))
    )


def solver_tool(tools: Descriptors, _scope: set[str]) -> list[str]:
    """A tool that solves inverse kinematics without writing: `rig.ik.apply` is the only IK tool."""
    return sorted(name for name in tools if name == "rig.ik.solve")


def pose_file_exchange(tools: Descriptors, _scope: set[str]) -> list[str]:
    """Pose import and export tools, which are W7:15 (RA-10)."""
    return sorted(name for name in tools if name in {"pose.import", "pose.export"})


def _retarget_inputs(tools: Descriptors) -> dict[str, str]:
    """The input schema of each retarget tool as text; empty for a tool known only by name."""
    return {
        name: json.dumps(tool.get("inputSchema", {}), sort_keys=True)
        for name, tool in tools.items()
        if name.startswith("retarget.")
    }


def cross_mechanism_mapping(tools: Descriptors, _scope: set[str]) -> list[str]:
    """A retarget tool beyond propose and apply, or a retarget input that names another mechanism.

    The two tools pair and copy stage-object channels between rigs of pegbars and columns, as the
    editor's Rig Mapping does; a Plastic skeleton, an IK chain or a deformer is not a rig they
    map onto.
    """
    return sorted(
        name
        for name, inputs in _retarget_inputs(tools).items()
        if name not in RETARGET_TOOLS or OTHER_MECHANISM.search(inputs)
    )


def proportion_compensation(tools: Descriptors, _scope: set[str]) -> list[str]:
    """A retarget tool or input that rescales a motion to the target rig's proportions.

    `retarget.apply` copies each value as an offset, a ratio (scales) or as it is, and never
    reads a limb length.
    """
    return sorted(
        name
        for name, inputs in _retarget_inputs(tools).items()
        if PROPORTION.search(name) or PROPORTION.search(inputs)
    )


RULES: dict[str, Callable[[Descriptors, set[str]], list[str]]] = {
    "rig_undo": rig_undo,
    "ik_solver_tool": solver_tool,
    "pose_file_exchange": pose_file_exchange,
    "cross_mechanism_rig_mapping": cross_mechanism_mapping,
    "proportion_compensation": proportion_compensation,
}


def family_tools(tools: dict[str, Any]) -> list[str]:
    """The tools of the W6 families, as the census or the live catalog names them."""
    return sorted(name for name in tools if name.startswith(FAMILIES) and not is_live(name))


def drawing_rows() -> set[str]:
    """The tools that have a row in the drawing parity matrix."""
    return set(json.loads(DRAWING_DATA_PATH.read_text(encoding="utf-8"))["rows"])


def check_families(data: dict[str, Any], tools: dict[str, Any]) -> list[str]:
    """Every tool of a W6 family must have a parity row in the rig or the drawing matrix."""
    rows = set(data["rows"]) | drawing_rows()
    return [
        f"{name} is advertised and belongs to a W6 family ({', '.join(FAMILIES)}) but has no "
        "parity row in mcp_rig_matrix.json or mcp_drawing_matrix.json: run "
        "mcp_rig_matrix.py --update, then fill its cells or leave them as gaps"
        for name in family_tools(tools)
        if name not in rows
    ]


def check_capabilities(
    data: dict[str, Any],
    census: dict[str, Any],
    tools: Descriptors | None,
    reach_of: Callable[[str], Reach | None],
    scope: set[str],
) -> list[str]:
    """Every capability must be recorded, no absent one may be advertised and no rig tool may
    claim undo.

    Args:
        data: The rig matrix data.
        census: The capability census.
        tools: The live descriptors by name, or none when only the census is at hand.
        reach_of: What a cited case can show.
        scope: The names of the tools in the matrix scope.
    """
    bound = {name: _bind(rule, scope) for name, rule in RULES.items()}
    found = drawing_absence.check_capabilities(
        data, census, tools, reach_of, bound, "mcp_rig_matrix_absence.py"
    )
    names = tools if tools is not None else census["tools"]
    return found + check_families(data, names)


def _bind(
    rule: Callable[[Descriptors, set[str]], list[str]], scope: set[str]
) -> Callable[[Descriptors], list[str]]:
    return lambda tools: rule(tools, scope)
