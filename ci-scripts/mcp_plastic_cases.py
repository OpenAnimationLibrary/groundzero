"""Plastic meshes, rigidity and skeletons (contract w6-deformers R6) and their render check."""

from __future__ import annotations

import sys
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_runtime_cases import _environment, _use_worker

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance


def _plastic_render(case: NativeAcceptance, *probes: str) -> dict[str, Any]:
    params = {"probes": list(probes)} if probes else {}
    return case.success("runtime.inspect", params)["graphics"]["plastic_render"]


@acceptance_case
def plastic_render_is_checked_inside_the_worker(case: NativeAcceptance) -> None:
    """Report PA-2's in-worker Plastic render check: not run, then qualified, cached.

    render.capabilities carries the same verdict. Under Qt's offscreen platform on macOS,
    which has no OpenGL, the check is unavailable.
    """
    case.assertEqual(
        _plastic_render(case), {"status": "not_run", "reason": "probe_not_run", "elapsed_ms": 0}
    )
    checked = _plastic_render(case, "graphics")
    case.assertEqual((checked["status"], checked["reason"]), ("qualified", None), checked)
    case.assertEqual(_plastic_render(case), checked)
    capabilities = case.success("render.capabilities", {})
    case.assertEqual(capabilities["graphics"]["plastic_render"], checked)
    if sys.platform != "darwin":
        return
    with _environment(QT_QPA_PLATFORM="offscreen"):
        _use_worker(case, "offscreen")
        unavailable = _plastic_render(case, "graphics")
    case.assertEqual(unavailable["status"], "unavailable", unavailable)
    case.assertIn(unavailable["reason"], {"render_failed", "cleared_tile"}, unavailable)
