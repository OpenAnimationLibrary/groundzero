"""Hook tracking (rigging R5) and the in-worker offscreen GL check its vector frames need."""

from __future__ import annotations

import sys
from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_runtime_cases import _environment, _use_worker

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance


def _offscreen_gl(case: NativeAcceptance, *probes: str) -> dict[str, Any]:
    params = {"probes": list(probes)} if probes else {}
    return case.success("runtime.inspect", params)["graphics"]["offscreen_gl"]


@acceptance_case
def offscreen_gl_is_checked_inside_the_worker(case: NativeAcceptance) -> None:
    """Report P10's in-worker TOfflineGL check: not run, then qualified, cached.

    Under Qt's offscreen platform on macOS, which has no OpenGL, it is unavailable.
    """
    case.assertEqual(
        _offscreen_gl(case), {"status": "not_run", "reason": "probe_not_run", "elapsed_ms": 0}
    )
    checked = _offscreen_gl(case, "graphics")
    case.assertEqual((checked["status"], checked["reason"]), ("qualified", None), checked)
    case.assertEqual(_offscreen_gl(case), checked)
    if sys.platform != "darwin":
        return
    with _environment(QT_QPA_PLATFORM="offscreen"):
        _use_worker(case, "offscreen")
        unavailable = _offscreen_gl(case, "graphics")
    case.assertEqual(
        (unavailable["status"], unavailable["reason"]), ("unavailable", "no_context"), unavailable
    )
