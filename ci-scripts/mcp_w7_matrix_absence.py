"""The absence check of the W7 parity matrix.

Two things are held back:

- every tool of a W7 family (`audio.`, `storyboard.`, `lipsync.`, `library.`, `cast.`,
  `reference.`, `recovery.`, `export.`) is advertised only with a parity row: a lane that adds
  a tool of a family cannot leave the tool without its proofs listed, even if the matrix scope
  data would not reach it;
- no tool of these families declares undo (`effects.undo`), has an undo or redo name or describes
  itself as undoable or reversible: the detached worker keeps no history, and the inverse of an
  edit is a sequence of operations built from what each call returned. No tool plays sound on
  an output device: the mix is offline.

`mcp_w7_matrix.json` records each capability as `absent` or `proven`, as the other matrices do.
Each rule reads a tool descriptor as `automation.capabilities` lists it; handed only names, as
the static check is, a rule can still match on the name.
"""

from __future__ import annotations

import re
from collections.abc import Callable
from typing import Any

import mcp_drawing_matrix_absence as drawing_absence
from mcp_drawing_matrix_evidence import Reach
from mcp_rig_matrix_absence import UNDO_NAME, claims_undo, is_live

FAMILIES = (
    "audio.",
    "storyboard.",
    "lipsync.",
    "library.",
    "cast.",
    "reference.",
    "recovery.",
    "export.",
)
DEVICE_NAME = re.compile(r"^audio\.(play|playback|monitor|device|output_device)\b")

Descriptors = dict[str, dict[str, Any]]


def w7_undo(tools: Descriptors, scope: set[str]) -> list[str]:
    """Tools of the matrix's scope that declare or describe undo, or are named for it."""
    return sorted(
        name
        for name, tool in tools.items()
        if name in scope and (UNDO_NAME.search(name) or claims_undo(tool))
    )


def output_device_tool(tools: Descriptors, _scope: set[str]) -> list[str]:
    """A tool that plays or monitors sound on an output device."""
    return sorted(name for name in tools if DEVICE_NAME.search(name))


RULES: dict[str, Callable[[Descriptors, set[str]], list[str]]] = {
    "w7_undo": w7_undo,
    "audio_output_device": output_device_tool,
}


def family_tools(tools: dict[str, Any]) -> list[str]:
    """The tools of the W7 families, as the census or the live catalog names them."""
    return sorted(name for name in tools if name.startswith(FAMILIES) and not is_live(name))


def check_families(data: dict[str, Any], tools: dict[str, Any]) -> list[str]:
    """Every tool of a W7 family must have a parity row."""
    return [
        f"{name} is advertised and belongs to a W7 family ({', '.join(FAMILIES)}) but has no "
        "parity row in mcp_w7_matrix.json: run mcp_w7_matrix.py --update, then fill its cells "
        "or leave them as gaps"
        for name in family_tools(tools)
        if name not in data["rows"]
    ]


def check_capabilities(
    data: dict[str, Any],
    census: dict[str, Any],
    tools: Descriptors | None,
    reach_of: Callable[[str], Reach | None],
    scope: set[str],
) -> list[str]:
    """Every capability must be recorded, no absent one may be advertised, no tool of the
    families may claim undo and none may lack a row.

    Args:
        data: The W7 matrix data.
        census: The capability census.
        tools: The live descriptors by name, or none when only the census is at hand.
        reach_of: What a cited case can show.
        scope: The names of the tools in the matrix scope.
    """
    bound = {name: _bind(rule, scope) for name, rule in RULES.items()}
    found = drawing_absence.check_capabilities(
        data, census, tools, reach_of, bound, "mcp_w7_matrix_absence.py"
    )
    names = tools if tools is not None else census["tools"]
    return found + check_families(data, names)


def _bind(
    rule: Callable[[Descriptors, set[str]], list[str]], scope: set[str]
) -> Callable[[Descriptors], list[str]]:
    return lambda tools: rule(tools, scope)
