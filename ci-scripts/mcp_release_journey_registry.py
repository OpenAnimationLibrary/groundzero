"""The release journeys J01 to J18: which apply to the release, and what carries each one.

`mcp_release_journeys.json` lists, for every journey, whether it applies to this release (`yes`,
`partly` or `no`) and why, the census outcomes it exercises, and its carriers: the acceptance
cases, journey-script steps, installed-fault cases or live-editor journey whose recorded results
decide it. The census decides applicability: a journey that applies lists only released
(implemented) outcomes, one that applies in part lists released and unreleased ones, one that does
not apply lists none that are released.

Carriers run against the installed archive (`mcp_release_journeys.py`). The installed build is
made without the test options of the acceptance suite, so a case that needs one cannot be a
carrier; the check refuses it. The check also fails when a script, a step name, a case or a fault
case named here does not exist, so the registry cannot drift from the scripts it cites.
"""

from __future__ import annotations

import ast
import json
from collections.abc import Callable, Iterable
from pathlib import Path
from typing import Any

SCRIPTS_DIR = Path(__file__).resolve().parent
REGISTRY_PATH = SCRIPTS_DIR / "mcp_release_journeys.json"
JOURNEY_IDS = tuple(f"J{number:02d}" for number in range(1, 19))
APPLIES = ("yes", "partly", "no")
CARRIER_KINDS = ("case", "journey", "faults", "live")
MINIMUM_WHY = 40
JOURNEY_FIELDS = ("title", "why", "outcomes", "carriers")
ACCEPTANCE = "ci-scripts/mcp_acceptance.py"
TEST_OPTION_PREFIX = "--test-"
TEST_ENVIRONMENT = "GROUNDZERO_TEST"
# The journey scripts the close runs, how each is called and where it writes its report. `flag`:
# the script takes --installed and leaves out the steps that need a test option of the worker.
SCRIPTS: dict[str, dict[str, Any]] = {
    "mcp_shot.py": {"modes": ("worker",), "report": "proof.json", "flag": False},
    "mcp_drawing_journey.py": {"modes": ("worker", "sdk"), "report": "report.json", "flag": True},
    "mcp_w6_journey.py": {"modes": ("worker", "sdk"), "report": "report.json", "flag": False},
    "mcp_w7_journey.py": {"modes": ("worker", "sdk"), "report": "report.json", "flag": True},
    "mcp_w7_fx_journey.py": {"modes": ("worker", "sdk"), "report": "report.json", "flag": True},
}
FAULTS_SCRIPT = "mcp_installed_faults.py"


def load_registry(path: Path = REGISTRY_PATH) -> dict[str, Any]:
    """Read the registry data file."""
    return json.loads(path.read_text(encoding="utf-8"))


def needs_test_hook(strings: Iterable[str]) -> bool:
    """Whether a case's literals show it passes a test option or reads a test environment.

    Args:
        strings: Every string literal a case reaches (`mcp_drawing_matrix_evidence.Reach`).
    """
    return any(text.startswith(TEST_OPTION_PREFIX) or TEST_ENVIRONMENT in text for text in strings)


def _constants(path: Path) -> set[str]:
    tree = ast.parse(path.read_text(encoding="utf-8"))
    return {
        node.value
        for node in ast.walk(tree)
        if isinstance(node, ast.Constant) and isinstance(node.value, str)
    }


def fault_names(scripts: Path = SCRIPTS_DIR) -> set[str]:
    """The names of the installed-fault cases, read from the rows of `FAULTS`."""
    tree = ast.parse((scripts / FAULTS_SCRIPT).read_text(encoding="utf-8"))
    names: set[str] = set()
    for node in ast.walk(tree):
        if not (isinstance(node, ast.Call) and isinstance(node.func, ast.Name)):
            continue
        first = node.args[0] if node.args else None
        if node.func.id == "Fault" and isinstance(first, ast.Constant):
            if isinstance(first.value, str):
                names.add(first.value)
    return names


def carriers_of(registry: dict[str, Any], kind: str) -> list[dict[str, Any]]:
    """Every carrier of a kind, in journey order."""
    return [
        carrier
        for journey in registry["journeys"].values()
        for carrier in journey["carriers"]
        if carrier["kind"] == kind
    ]


def carrier_cases(registry: dict[str, Any]) -> list[str]:
    """The acceptance case ids the journeys carry, once each, in journey order."""
    return list(dict.fromkeys(carrier["id"] for carrier in carriers_of(registry, "case")))


def carrier_scripts(registry: dict[str, Any]) -> list[str]:
    """The journey scripts the journeys carry, once each, in journey order."""
    return list(dict.fromkeys(carrier["script"] for carrier in carriers_of(registry, "journey")))


def _outcome_problems(name: str, journey: dict[str, Any], census: dict[str, Any]) -> list[str]:
    released = {
        outcome["id"]: outcome["disposition"]["kind"] == "implemented"
        for outcome in census["outcomes"]
    }
    listed = journey.get("outcomes", [])
    found = [
        f"{name}: names outcome {item}, which the census lacks"
        for item in listed
        if item not in released
    ]
    states = [released[item] for item in listed if item in released]
    if not listed:
        return [*found, f"{name}: names no census outcome"]
    wanted = {"yes": (True,), "partly": (True, False), "no": (False,)}[journey["applies"]]
    if set(states) != set(wanted):
        found.append(
            f"{name}: applies={journey['applies']!r} but its outcomes are "
            f"{'released' if all(states) else 'not all released'}: the census decides"
        )
    return found


def _carrier_problems(
    name: str, carrier: dict[str, Any], reach_of: Callable[[str], Any]
) -> list[str]:
    kind = carrier.get("kind")
    if kind not in CARRIER_KINDS:
        return [f"{name}: unknown carrier kind {kind!r}"]
    if kind == "case":
        return _case_problems(name, carrier["id"], reach_of)
    if kind == "journey":
        return _script_problems(name, carrier)
    if kind == "faults":
        unknown = sorted(set(carrier["cases"]) - fault_names())
        return [f"{name}: {FAULTS_SCRIPT} has no case {item}" for item in unknown]
    return []


def _case_problems(name: str, case_id: str, reach_of: Callable[[str], Any]) -> list[str]:
    reach = reach_of(case_id)
    if reach is None:
        return [f"{name}: case {case_id} does not exist"]
    if needs_test_hook(reach.strings):
        return [f"{name}: case {case_id} needs a test option the installed build refuses"]
    return []


def _script_problems(name: str, carrier: dict[str, Any]) -> list[str]:
    script = carrier["script"]
    row = SCRIPTS.get(script)
    if row is None:
        return [f"{name}: {script} is not a journey script the close runs (see SCRIPTS)"]
    found = [
        f"{name}: {script} has no {mode} mode"
        for mode in carrier["modes"]
        if mode not in row["modes"]
    ]
    known = _constants(SCRIPTS_DIR / script)
    found += [
        f"{name}: {script} has no step {step!r}" for step in carrier["steps"] if step not in known
    ]
    return found


def check_registry(
    registry: dict[str, Any], census: dict[str, Any], reach_of: Callable[[str], Any]
) -> list[str]:
    """Every way the registry does not describe the journeys, the census and the scripts.

    Args:
        registry: The registry data.
        census: The capability census.
        reach_of: Maps a case id to what it reaches, or none when it does not exist.
    """
    found = [] if registry.get("schema_version") == 1 else ["journeys: schema_version differs"]
    journeys = registry["journeys"]
    if tuple(journeys) != JOURNEY_IDS:
        found.append(f"journeys: the ids must be {JOURNEY_IDS[0]} to {JOURNEY_IDS[-1]} in order")
    for name, journey in journeys.items():
        found += _journey_problems(name, journey, census, reach_of)
    return found


def _journey_problems(
    name: str, journey: dict[str, Any], census: dict[str, Any], reach_of: Callable[[str], Any]
) -> list[str]:
    if journey.get("applies") not in APPLIES:
        return [f"{name}: applies must be one of {APPLIES}"]
    found = [f"{name}: no {field}" for field in JOURNEY_FIELDS if field not in journey]
    if found:
        return found
    if len(journey["why"].strip()) < MINIMUM_WHY:
        found.append(f"{name}: say why it applies or does not")
    found += _outcome_problems(name, journey, census)
    found += _carrier_count_problems(name, journey)
    for carrier in journey["carriers"]:
        found += _carrier_problems(name, carrier, reach_of)
    return found


def _carrier_count_problems(name: str, journey: dict[str, Any]) -> list[str]:
    if journey["applies"] == "no" and journey["carriers"]:
        return [f"{name}: a journey that does not apply has no carrier"]
    if journey["applies"] != "no" and not journey["carriers"]:
        return [f"{name}: a journey that applies needs a carrier"]
    return []
