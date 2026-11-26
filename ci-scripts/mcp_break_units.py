"""Size a break-check run: which guards can run here, how long they take, how they split up.

Nothing in this module starts a test, a build or a worker. `mcp_break_checks.py --plan` prints
what it computes and `--check-anchors` uses `check_references` and `apply_patch`'s inputs.
"""

from __future__ import annotations

import fnmatch
import re
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Any

ALL_KINDS = ("unit", "static", "acceptance", "domain", "gui", "live")
# These take the whole machine (the editor window), so one runs at a time.
EXCLUSIVE_KINDS = ("gui", "live")
APP_KINDS = ("acceptance", "domain", "gui", "live")
ADAPTER_PREFIX = "tools/mcp/"
# Seconds, used where evidence/durations.json has no recorded duration. Medians of the W7 close's
# full run (682 guards, 8 lanes, 414ed6bf6): a guard's tests by kind, a one-case acceptance
# guard (27 s) less the worker start, a native rebuild with a warm cache and a lane's first
# (seed) build. live was not measured there (its baseline failed under load); it stays a guess.
ESTIMATES = {
    "unit": 1.5,
    "static": 14.0,
    "acceptance_start": 8.0,
    "acceptance_case": 19.0,
    "domain": 15.5,
    "gui": 15.0,
    "live": 300.0,
    "build": 11.0,
    "seed": 90.0,
}
# Guards of one file that one lane breaks in turn, so its objects are rebuilt once per run of
# patches; a larger file is split so that several lanes share it (ccache makes that cheap).
CHUNK = 12
DOMAIN_REGISTRY = "toonz/sources/toonz/automation.cpp"
DOMAIN_NAME = re.compile(r'\{"(Automation\w+Tests)"')
LIVE_SEARCH = ("toonz/sources/toonz/tests", "tools/mcp/fixtures", "ci-scripts")
LIST_ACCEPTANCE = (
    "import sys, unittest; sys.path.insert(0, sys.argv[1]); import mcp_acceptance;"
    "print('\\n'.join(unittest.defaultTestLoader.getTestCaseNames("
    "mcp_acceptance.NativeAcceptance)))"
)


@dataclass(frozen=True)
class Unit:
    """Guards of one file that a lane breaks one after another."""

    file: str
    guards: tuple[dict[str, Any], ...]
    seconds: float
    exclusive_seconds: float


def guard_kinds(guard: dict[str, Any]) -> set[str]:
    """The kinds of test a guard names."""
    return {test["kind"] for test in guard["tests"]}


def select_guards(
    guards: list[dict[str, Any]], only: list[str], kinds: list[str]
) -> list[dict[str, Any]]:
    """The guards named by --only whose every test is one of --kinds (all when both are empty)."""
    chosen = [guard for guard in guards if not only or guard["id"] in only]
    if kinds:
        chosen = [guard for guard in chosen if guard_kinds(guard) <= set(kinds)]
    return chosen


def test_seconds(test: dict[str, Any], durations: dict[str, float]) -> float:
    """Estimated seconds of one group of tests; acceptance cases use recorded durations."""
    if test["kind"] != "acceptance":
        return ESTIMATES[test["kind"]]
    cases = sum(
        durations.get(f"test_{name}", ESTIMATES["acceptance_case"]) for name in test["names"]
    )
    return ESTIMATES["acceptance_start"] + cases


def guard_cost(guard: dict[str, Any], durations: dict[str, float]) -> tuple[float, float]:
    """Seconds a guard keeps one lane busy and seconds it holds the whole machine."""
    lane = ESTIMATES["build"] if guard.get("native") else 0.0
    exclusive = 0.0
    for test in guard["tests"]:
        seconds = test_seconds(test, durations)
        if test["kind"] in EXCLUSIVE_KINDS:
            exclusive += seconds
        else:
            lane += seconds
    return lane, exclusive


def make_units(
    guards: list[dict[str, Any]], durations: dict[str, float], chunk: int = CHUNK
) -> list[Unit]:
    """Group guards by file, cut groups into chunks, and order the chunks for the queue.

    Chunks that need no exclusive test come first, the longest first, so the lanes stay full
    while the exclusive ones wait their turn at the end.
    """
    by_file: dict[str, list[dict[str, Any]]] = {}
    for guard in guards:
        by_file.setdefault(guard["file"], []).append(guard)
    units = []
    for file, members in by_file.items():
        for start in range(0, len(members), chunk):
            part = tuple(members[start : start + chunk])
            costs = [guard_cost(guard, durations) for guard in part]
            lane = sum(cost[0] for cost in costs)
            units.append(Unit(file, part, lane, sum(cost[1] for cost in costs)))
    return sorted(units, key=lambda unit: (unit.exclusive_seconds > 0, -unit.seconds, unit.file))


def choose_lanes(
    requested: int, units: int, tree_gb: float, budget_gb: float, free_gb: float, reserve_gb: float
) -> int:
    """How many lanes fit the build-tree budget and the free disk; at least one."""
    by_budget = int(budget_gb // tree_gb)
    by_disk = int(max(free_gb - reserve_gb, 0.0) // tree_gb)
    return max(1, min(requested, by_budget, by_disk, units))


def estimate(units: list[Unit], lanes: int, seeding: bool) -> dict[str, float]:
    """Seconds of lane work, of exclusive work and the wall time they add up to."""
    parallel = sum(unit.seconds for unit in units)
    exclusive = sum(unit.exclusive_seconds for unit in units)
    seed = ESTIMATES["seed"] if seeding else 0.0
    return {
        "lane_seconds": parallel,
        "exclusive_seconds": exclusive,
        "wall_seconds": seed + parallel / max(lanes, 1) + exclusive,
    }


def blocked_reason(guard: dict[str, Any], options: Any) -> str:
    """Why a guard cannot run with these options, or the empty string."""
    unknown = guard_kinds(guard) - set(ALL_KINDS)
    if unknown:
        return f"has no runner for the test kind(s) {', '.join(sorted(unknown))}"
    kinds = guard_kinds(guard) & set(APP_KINDS)
    if guard.get("native") and not (options.native_build and options.native_app):
        return "patches native code; needs --native-build and --native-app"
    if kinds and not options.app:
        return f"runs {', '.join(sorted(kinds))} tests; needs --app"
    if "live" in kinds and not (options.adapter and options.node):
        return "runs the live journey; needs --adapter and --node"
    if guard["file"].startswith(ADAPTER_PREFIX) and not options.adapter_build:
        return "patches the adapter; needs --adapter-build"
    return ""


def acceptance_test_names(repo: Path) -> set[str]:
    """Every test of NativeAcceptance in the checkout, loaded the way unittest loads them."""
    command = [sys.executable, "-I", "-c", LIST_ACCEPTANCE, str(repo / "ci-scripts")]
    done = subprocess.run(command, capture_output=True, text=True, check=False)
    if done.returncode != 0:
        raise RuntimeError(f"cannot list the acceptance tests: {done.stderr[-400:]}")
    return set(done.stdout.split())


def registered_domain_tests(repo: Path) -> set[str]:
    """The names the worker's domain-test list registers."""
    text = (repo / DOMAIN_REGISTRY).read_text(encoding="utf-8")
    return set(DOMAIN_NAME.findall(text))


def live_corpus(repo: Path) -> dict[str, str]:
    """The text of every file a live case name may be found in, by repository path."""
    corpus = {}
    for folder in LIVE_SEARCH:
        for path in sorted((repo / folder).glob("*")):
            if path.is_file() and path.suffix in {".cpp", ".mjs", ".py", ".h", ".ts"}:
                corpus[path.relative_to(repo).as_posix()] = path.read_text(
                    encoding="utf-8", errors="replace"
                )
    return corpus


def live_case(name: str) -> str:
    """The case a live guard names: the part after `file::`, up to the first space."""
    return name.rpartition("::")[2].split(" ")[0]


def missing_live_name(name: str, corpus: dict[str, str]) -> str:
    """Why a live case name matches nothing in the sources, or the empty string."""
    holder = name.rpartition("::")[0]
    texts = [text for path, text in corpus.items() if not holder or path.endswith("/" + holder)]
    if holder and not texts:
        return f"no file named {holder}"
    if not any(live_case(name) in text for text in texts):
        return "the case appears in no live test source"
    return ""


class Sources:
    """What the guards' tests are looked up in; each source is read only if a guard needs it."""

    def __init__(self, repo: Path, acceptance: set[str] | None = None) -> None:
        self.repo = repo
        self._acceptance = acceptance
        self._domain: set[str] | None = None
        self._corpus: dict[str, str] | None = None

    def has(self, kind: str, name: str) -> bool:
        """Whether a named acceptance case, domain test group or live case exists."""
        if kind == "acceptance":
            if self._acceptance is None:
                self._acceptance = acceptance_test_names(self.repo)
            return f"test_{name}" in self._acceptance
        if kind == "domain":
            if self._domain is None:
                self._domain = registered_domain_tests(self.repo)
            return name in self._domain
        if self._corpus is None:
            self._corpus = live_corpus(self.repo)
        return not missing_live_name(name, self._corpus)


def missing_test(test: dict[str, Any], sources: Sources) -> str:
    """Why one group of a guard's tests names nothing that exists, or the empty string."""
    kind = test["kind"]
    tests_folder = sources.repo / "ci-scripts/tests"
    if kind == "unit":
        listed = [path.name for path in tests_folder.glob("*.py")]
        found = fnmatch.filter(listed, test["pattern"])
        return "" if found else f"no unit test file matches {test['pattern']}"
    if kind in ("static", "gui"):
        script = sources.repo / "ci-scripts" / f"{test['script']}.py"
        return "" if script.is_file() else f"ci-scripts/{test['script']}.py does not exist"
    problems = [name for name in test["names"] if not sources.has(kind, name)]
    return f"{kind} test(s) not found: {', '.join(problems)}" if problems else ""


def check_references(
    repo: Path, guards: list[dict[str, Any]], acceptance: set[str] | None = None
) -> dict[str, str]:
    """Guard id to the reason a file or a test it names does not exist in the checkout.

    Args:
        repo: The checkout to read.
        guards: The table's guards.
        acceptance: The names of NativeAcceptance tests, listed from the checkout when needed
            and omitted.
    """
    sources = Sources(repo, acceptance)
    problems = {}
    for guard in guards:
        found = [] if (repo / guard["file"]).is_file() else [f"{guard['file']} does not exist"]
        found += [missing_test(test, sources) for test in guard["tests"]]
        found = [text for text in found if text]
        if found:
            problems[guard["id"]] = "; ".join(found)
    return problems


NATIVE_SOURCES = "toonz/sources/"
# Tests that run the built app: a guard of native code they judge must rebuild it first.
APP_KINDS = ("acceptance", "domain", "gui", "live")


def native_problem(guard: dict[str, Any]) -> str:
    """Why a guard of native code would be judged on the unpatched app, or the empty string."""
    if not guard["file"].startswith(NATIVE_SOURCES) or guard.get("native"):
        return ""
    kinds = sorted({test["kind"] for test in guard["tests"] if test["kind"] in APP_KINDS})
    if not kinds:
        return ""
    return (
        f"{guard['file']} is native code and its {', '.join(kinds)} tests run the app, "
        'but the guard has no "native": true, so they would run on the unpatched build'
    )
