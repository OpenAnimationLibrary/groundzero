"""Break each critical guard in a throwaway worktree and prove a test notices.

Usage: python3 ci-scripts/mcp_break_checks.py [--repo DIR] [--guards FILE] [--output DIR]
           [--only ID ...] [--kinds KIND,KIND] [--app APP] [--media-tools DIR]
           [--env NAME=VALUE ...] [--gate COMMAND] [--lanes N] [--resume]
           [--native-build COMMAND --native-app PATH] [--adapter DIR --node PATH]
           [--adapter-build COMMAND] [--check-anchors] [--plan] [--list]

A person runs this; no workflow does. `mcp_break_guards.json` is a table of guards: a file of
the repository, the exact text of the guard and the text that breaks it, and the tests that
must then fail. For each guard the script

1. applies the patch in a throwaway worktree of the repository's HEAD (the checkout is never
   touched; the text to replace must occur exactly once);
2. rebuilds what the patch touches when it patches native code, and runs the guard's tests;
3. expects at least one of them to fail, then restores the file and checks the worktree is
   clean again.

Before any guard is broken, every distinct test runs once unpatched (the baseline): a guard
whose test already fails is reported as an error, not as killed.

A guard whose tests all still pass has survived. Survivors, guards that could not be run, guards
whose patch no longer applies and guards that errored are written to the gaps file
(`break-gaps.md` in the output folder) and make the exit status 1. The output folder also gets
`break-results.json`, `results/<guard>.json` and `logs/<guard>.log`; with `--resume` a run that
was stopped continues, skipping every guard whose result is final.

Parallel lanes: `--lanes` workers each own a worktree and (for native guards) a build tree
configured by `--native-build`; a lane breaks the guards of one file in turn, so it rebuilds
that file's objects once per patch (the compiler cache is shared by the lanes). The number of
lanes is also the number of build trees: `--tree-budget-gb` divided by `--tree-gb` caps it, and
so does the free disk. Trees are removed when a run finishes (`--keep-trees` keeps them).
`--gate` is the slot gate's command: the script puts the weight after it (`--build-slots` for a
build, 1 for a worker, `--gui-slots` for a test that opens the editor window or one whose bound
is on the clock: it runs alone).

Test kinds:
  unit        python unittest modules of ci-scripts/tests, run in the lane's worktree.
  acceptance  NativeAcceptance cases run in the worktree with the app under test, one worker.
  domain      native domain test groups, run by `--automation-worker --test-domains` with
              GROUNDZERO_DOMAIN_TESTS naming the groups.
  gui         an editor-window suite script of ci-scripts (`--executable --stuff --output`).
  live        the live-editor journey (mcp_live.py): the native cases cannot be selected, so the
              journey runs whole and the failure output is searched for the guard's case names.
  static      a script of ci-scripts that exits non-zero when it finds a problem.

A guard with `"native": true` patches C++ and runs on the lane's own rebuilt app (`--native-build`
is a command with {worktree}, {build} and {jobs}; `--native-app` names the app it builds, with
{build}); the other guards run on `--app`, an app built from the HEAD under test. A guard that
patches tools/mcp rebuilds the adapter of its worktree with `--adapter-build`. `--check-anchors`
applies every patch to the text of HEAD and checks that every file, test and case a guard names
exists, without running anything; `--plan` prints the lanes, disk and time of a run.
"""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
import time
from collections import Counter
from pathlib import Path
from typing import Any

from mcp_break_lanes import break_all, install_stop_handlers, plan_run
from mcp_break_store import Outcome, apply_patch, git
from mcp_break_tests import SCRATCH, run_acceptance
from mcp_break_units import (
    ADAPTER_PREFIX,
    ALL_KINDS,
    blocked_reason,
    check_references,
    guard_kinds,
    native_problem,
    select_guards,
)

GUARDS = Path(__file__).with_name("mcp_break_guards.json")
__all__ = ["GUARDS", "Outcome", "apply_patch", "break_all", "check_anchors", "write_report"]


def anchor_problem(repo: Path, guard: dict[str, Any]) -> str:
    """Why a guard's patch does not apply to HEAD's bytes, as break_one reads them, or ''."""
    shown = subprocess.run(
        ["git", "-C", str(repo), "show", f"HEAD:{guard['file']}"], capture_output=True, check=False
    )
    if shown.returncode != 0:
        return f"{guard['file']} is not in HEAD"
    try:
        apply_patch(shown.stdout.decode("utf-8"), guard)
    except ValueError as problem:
        return str(problem)
    return native_problem(guard)


def check_anchors(repo: Path, guards: list[dict[str, Any]]) -> list[Outcome]:
    """Apply every patch to the text of HEAD and check the tests it names, running nothing."""
    references = check_references(repo, guards)
    outcomes = []
    for guard in guards:
        problem = anchor_problem(repo, guard) or references.get(guard["id"], "")
        status = "invalid" if problem else "applies"
        outcomes.append(Outcome(guard["id"], status, problem))
    return outcomes


def write_report(outcomes: list[Outcome], options: argparse.Namespace, guards: list[Any]) -> int:
    """Write the results and the gaps file; return the exit status."""
    options.output.mkdir(parents=True, exist_ok=True)
    commit = git(options.repo, "rev-parse", "HEAD").strip()
    seen = {outcome.guard for outcome in outcomes}
    missing = [guard["id"] for guard in guards if guard["id"] not in seen]
    result = {
        "commit": commit,
        "finished": time.strftime("%Y-%m-%d %H:%M:%S"),
        "expected": len(guards),
        "missing": missing,
        "guards": [outcome.__dict__ for outcome in outcomes],
    }
    (options.output / "break-results.json").write_text(json.dumps(result, indent=1) + "\n")
    gaps = [o for o in outcomes if o.status not in {"killed", "applies"}]
    lines = [f"# Break-check gaps at {commit[:9]}", ""]
    lines += [f"- {o.guard} ({o.status}): {o.detail}" for o in gaps]
    lines += [f"- {name} (missing): the run stopped before this guard finished" for name in missing]
    (options.output / "break-gaps.md").write_text(
        "\n".join(lines if gaps or missing else [*lines, "No gaps."]) + "\n"
    )
    for outcome in outcomes:
        print(f"{outcome.status:9} {outcome.guard} {outcome.killed_by or outcome.detail}")
    blocking = [o for o in gaps if o.status != "not run"]
    return int(bool(blocking or missing))


def format_hours(seconds: float) -> str:
    """Seconds as hours and minutes."""
    return f"{int(seconds // 3600)} h {int(seconds % 3600 // 60):02d} min"


def print_plan(guards: list[dict[str, Any]], options: argparse.Namespace) -> None:
    """Print what a run would do: blocked guards, lanes, build-tree disk and time."""
    blocked = {guard["id"]: blocked_reason(guard, options) for guard in guards}
    ready = [guard for guard in guards if not blocked[guard["id"]]]
    kinds = Counter(kind for guard in ready for kind in guard_kinds(guard))
    print(f"{len(guards)} guards selected, {len(ready)} can run with these options")
    for reason, count in Counter(reason for reason in blocked.values() if reason).items():
        print(f"  not run ({count}): {reason}")
    print("  guards by test kind: " + ", ".join(f"{kind} {kinds[kind]}" for kind in ALL_KINDS))
    if not ready:
        return
    plan = plan_run(ready, options)
    print(f"{plan['units']} units of work on {plan['lanes']} lane(s)")
    print(f"  {plan['native_guards']} native guards, build trees about {plan['build_tree_gb']} GB")
    print(f"  lane work {format_hours(plan['lane_seconds'])}, ", end="")
    print(f"editor-window work {format_hours(plan['exclusive_seconds'])}")
    print(f"  estimated wall time {format_hours(plan['wall_seconds'])} (a guess until timed)")


def comma_list(text: str) -> list[str]:
    """A comma-separated option as a list of its non-empty parts."""
    return [part for part in text.split(",") if part]


def parse_arguments(argv: list[str] | None = None) -> argparse.Namespace:
    """Read the command line."""
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--repo", type=Path, default=Path.cwd())
    parser.add_argument("--guards", type=Path, default=GUARDS)
    parser.add_argument("--output", type=Path, default=SCRATCH / "gzq-break-checks")
    parser.add_argument("--only", nargs="*", default=[])
    parser.add_argument("--kinds", type=comma_list, default=[], help="only guards of these kinds")
    parser.add_argument("--gate", help="the slot gate's command; the weight goes after it")
    parser.add_argument("--env", action="append", default=[], metavar="NAME=VALUE")
    parser.add_argument("--media-tools", type=Path)
    parser.add_argument("--app", type=Path, help="the app built from the HEAD under test")
    parser.add_argument("--native-build", help="build command with {worktree} {build} {jobs}")
    parser.add_argument("--native-app", help="the app that command builds, with {build}")
    parser.add_argument("--adapter", type=Path, help="the built tools/mcp folder of HEAD")
    parser.add_argument("--node", type=Path)
    parser.add_argument("--adapter-build", help="command run in a worktree's tools/mcp")
    parser.add_argument("--lanes", type=int, default=8)
    parser.add_argument("--build-root", type=Path, help="parent of the lanes' build trees")
    parser.add_argument("--lane-prefix", default="break-")
    parser.add_argument("--tree-gb", type=float, default=4.0, help="disk of one build tree")
    parser.add_argument("--tree-budget-gb", type=float, default=60.0)
    parser.add_argument("--build-slots", type=int, default=2)
    parser.add_argument("--gui-slots", type=int, default=16)
    parser.add_argument("--durations", type=Path, help="evidence/durations.json for estimates")
    parser.add_argument("--resume", action="store_true")
    parser.add_argument("--keep-trees", action="store_true")
    parser.add_argument("--check-anchors", action="store_true")
    parser.add_argument("--plan", action="store_true")
    parser.add_argument("--list", action="store_true")
    parser.add_argument("--acceptance-worktree", type=Path, help=argparse.SUPPRESS)
    parser.add_argument(
        "--client", choices=("native", "sdk"), default="native", help=argparse.SUPPRESS
    )
    parser.add_argument("cases", nargs="*", help=argparse.SUPPRESS)
    options = parser.parse_args(argv)
    options.output = options.output.resolve()
    options.build_root = (options.build_root or options.output / "lanes").resolve()
    return options


def check_options(options: argparse.Namespace, guards: list[dict[str, Any]]) -> None:
    """Fail early on options that cannot give every lane its own tree."""
    unknown = [kind for kind in options.kinds if kind not in ALL_KINDS]
    if unknown:
        raise SystemExit(f"break_checks: unknown --kinds {unknown}; the kinds are {ALL_KINDS}")
    for name in ("native_build", "native_app"):
        text = getattr(options, name)
        if text and "{build}" not in text:
            flag = name.replace("_", "-")
            raise SystemExit(f"break_checks: --{flag} must name its tree with {{build}}")
    if any(guard["file"].startswith(ADAPTER_PREFIX) for guard in guards):
        if not options.adapter_build:
            print("break_checks: a guard of tools/mcp needs --adapter-build; it will not run")


def report_anchors(options: argparse.Namespace, guards: list[dict[str, Any]]) -> int:
    """Print whether each guard's patch applies and its tests exist; fail on any that do not."""
    outcomes = check_anchors(options.repo, guards)
    for outcome in outcomes:
        print(f"{outcome.status:8} {outcome.guard} {outcome.detail}")
    return int(any(outcome.status != "applies" for outcome in outcomes))


def main(argv: list[str] | None = None) -> int:
    """Check or break the guards of the table."""
    options = parse_arguments(argv)
    if options.acceptance_worktree:
        names = options.cases
        sdk = (options.adapter, options.node) if options.client == "sdk" else None
        return run_acceptance(
            options.acceptance_worktree, options.app, names, options.media_tools, sdk_client=sdk
        )
    options.repo = Path(git(options.repo, "rev-parse", "--show-toplevel").strip())
    table = json.loads(options.guards.read_text(encoding="utf-8"))
    guards = select_guards(table, options.only, options.kinds)
    if options.list:
        for guard in guards:
            print(f"{guard['id']}: {guard['file']} [{','.join(sorted(guard_kinds(guard)))}]")
        return 0
    if options.check_anchors:
        return report_anchors(options, guards)
    check_options(options, guards)
    if options.plan:
        print_plan(guards, options)
        return 0
    install_stop_handlers()
    return write_report(break_all(guards, options), options, guards)


if __name__ == "__main__":
    sys.exit(main())
