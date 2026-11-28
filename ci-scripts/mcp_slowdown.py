"""Say how much slower the machine ran the app during a live run than it runs it idle.

The live suite times a fixed calibration workload inside the app at its start and at its end
(tests/mcp_live_calibration.cpp). This module takes the idle reference of the same workload
from the same executable, before the load starts, and turns each run's two timings into
factors. A factor is a reading of the machine, never a verdict: no budget moves with it.
"""

from __future__ import annotations

import json
import statistics
import subprocess
from pathlib import Path
from typing import Any

CALIBRATION_OPTION = "--test-live-calibration"
LAUNCHES = 3


def run_calibration(executable: Path) -> dict[str, Any]:
    """Run the app's calibration probe once.

    Args:
        executable: The application's main executable.

    Returns:
        The probe's record: samples_ms, median_ms, checksum and, on macOS, qos.
    """
    result = subprocess.run(
        [str(executable), CALIBRATION_OPTION],
        stdin=subprocess.DEVNULL,
        capture_output=True,
        timeout=60,
        check=True,
    )
    return json.loads(result.stdout.decode("utf-8").splitlines()[-1])


def idle_reference(executable: Path, launches: int = LAUNCHES) -> dict[str, Any]:
    """Time the calibration workload before any load starts.

    Args:
        executable: The application's main executable.
        launches: How many times to launch the probe; the fastest launch is the reference, so
            a background blip during one launch does not lower every factor.

    Returns:
        reference_ms (the fastest launch's median), the checksum every timing must carry, and
        each launch's median_ms and qos.
    """
    records = [run_calibration(executable) for _ in range(launches)]
    if len({record["checksum"] for record in records}) != 1:
        raise AssertionError("The calibration probe computed different results across launches")
    return {
        "reference_ms": min(record["median_ms"] for record in records),
        "checksum": records[0]["checksum"],
        "launch_medians_ms": [record["median_ms"] for record in records],
        "qos": sorted({record["qos"] for record in records if "qos" in record}),
    }


def slowdown(reference: dict[str, Any], native: dict[str, Any]) -> dict[str, Any]:
    """Turn one run's start and end calibration into factors over the idle reference.

    Args:
        reference: The idle_reference record of this stage.
        native: The run's native.json evidence, which carries the calibration record.

    Returns:
        reference_ms, the start and end timings and factors, qos (the app thread's class) and
        factor, the larger of the two. A run that wrote no calibration says so in `error`.
    """
    calibration = native.get("calibration") or {}
    points = {"start": calibration.get("start"), "end": calibration.get("end")}
    found = {name: point for name, point in points.items() if point}
    if not found:
        return {"error": "The run wrote no calibration record"}
    result: dict[str, Any] = {"reference_ms": reference["reference_ms"]}
    for name, point in found.items():
        if point["checksum"] != reference["checksum"]:
            return {"error": f"The {name} calibration did not time the reference workload"}
        result[f"{name}_ms"] = point["median_ms"]
        result[f"{name}_factor"] = round(point["median_ms"] / reference["reference_ms"], 2)
    if "qos" in found.get("start", {}):
        result["qos"] = found["start"]["qos"]
    result["factor"] = max(result[f"{name}_factor"] for name in found)
    return result


def run_slowdown(reference: dict[str, Any] | None, fixture: Path) -> dict[str, Any] | None:
    """Read the factors of one finished run from its retained native evidence.

    Args:
        reference: The idle reference, or None when no load was requested.
        fixture: The run's evidence folder, which holds native.json when the app wrote it.

    Returns:
        The slowdown record, or None when no reference was taken. A missing or unreadable
        native.json yields an `error` record: the factors explain a failure and must not hide it.
    """
    if reference is None:
        return None
    try:
        native = json.loads((fixture / "native.json").read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        return {"error": f"No native evidence to read the calibration from: {error}"}
    return slowdown(reference, native)


def describe(record: dict[str, Any] | None) -> str:
    """Give one run's slowdown as a short sentence for logs and annotations.

    Args:
        record: A slowdown record, or None.

    Returns:
        The factors at the start and end of the run, or why there are none.
    """
    if record is None:
        return ""
    if "error" in record:
        return f"slowdown unknown: {record['error']}"
    parts = [
        f"{name} {record[f'{name}_factor']:.2f}x"
        for name in ("start", "end")
        if f"{name}_factor" in record
    ]
    if "qos" in record:
        parts.append(f"app thread {record['qos']}")
    return "slowdown " + ", ".join(parts)


def summarize(reference: dict[str, Any] | None, reports: list[dict[str, Any]]) -> dict[str, Any]:
    """Collect the runs of a --repeat series and the spread of their factors.

    Args:
        reference: The idle reference, or None when no load was requested.
        reports: Each run's report in run order.

    Returns:
        passed, failed, the idle reference and, per run, its number, status and slowdown, and
        the lowest, median and highest factor seen when any run recorded one.
    """
    runs: list[dict[str, Any]] = [
        {"run": number, "status": report["status"], "slowdown": report.get("slowdown")}
        for number, report in enumerate(reports, start=1)
    ]
    summary: dict[str, Any] = {
        "passed": sum(report["status"] == "passed" for report in reports),
        "failed": sum(report["status"] != "passed" for report in reports),
        "reference": reference,
        "runs": runs,
    }
    factors = [
        run["slowdown"]["factor"] for run in runs if run["slowdown"] and "factor" in run["slowdown"]
    ]
    if factors:
        summary["factor_range"] = {
            "lowest": min(factors),
            "median": statistics.median(factors),
            "highest": max(factors),
        }
    return summary
