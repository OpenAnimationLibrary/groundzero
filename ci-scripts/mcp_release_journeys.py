"""Run the release journeys and the deciding cases against an installed release archive.

Usage:
  mcp_release_journeys.py --archive GroundZero-<version>-<platform>.<dmg|zip> --media-tools DIR
      --output DIR [--adapter-source TOOLS_MCP] [--fixtures DIR] [--fake-rhubarb PATH]
      [--shards N] [--only cases,journeys,faults] [--journey SCRIPT ...] [--keep]
  mcp_release_journeys.py --list

The archive is the one mcp_release_package.py made (the disk image on macOS, the zip on Windows).
It is installed the way a person does, into a new folder, and everything runs as a person with a
home folder of their own, on the installed application, the installed Node.js and the installed
adapter (mcp_install_cases.py installs and sets the environment). Three phases write into the
output folder:

  cases     the acceptance cases that decide the release matrix (`mcp_release_matrix.py --cases`):
            the first case of each tool that needs no test option, and the journeys' case
            carriers. They run twice, through the raw worker and through the MCP SDK client
            against the staged installed adapter (mcp_release_stage.py), in shards. The test-only
            programs some cases copy (mcp_fake_rhubarb, mcp_ffprobe_fixture) are not in the
            archive and there is no build tree above the unpacked application, so the run names
            the build's `mcp-fixtures` folder (`--fixtures`; the folder of `--fake-rhubarb`
            when that is given alone).
  journeys  each journey script that carries a release journey (mcp_release_journey_registry.py
            SCRIPTS), in both client modes; `--installed` leaves out the steps that need a test
            option, which the shipped worker refuses.
  faults    the installed-fault matrix (mcp_installed_faults.py), which carries J18.

`run.json` holds the identity the installed worker reports, the archive and its release record,
the result of each case in each mode, the status and steps of each journey and each fault case.
Record it with `mcp_release_matrix.py record --run OUTPUT/run.json --reason WHY`; a subset run is
recorded as it is and leaves what it did not run unverified. The live-editor journey (J16) cannot
run on the installed build: mcp_live.py runs native cases inside the window of a test build.

The SDK mode needs a POSIX host: the client is a Node script run through its shebang. On Windows
the client mode is left out and its results stay unverified.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import traceback
from pathlib import Path
from typing import Any

import mcp_census
import mcp_drawing_matrix_record as identity_record
import mcp_release_journey_registry as registry_module
import mcp_release_matrix as matrix
import mcp_release_stage as stage
import mcp_shards
from mcp_acceptance import timed_test_names
from mcp_install_cases import (
    adapter,
    editor_program,
    make_writable,
    node_program,
    require,
    unpack,
)
from mcp_release_package import sha256_file
from mcp_worker import SDK_CLIENT, Worker

SCRIPTS = Path(__file__).resolve().parent
DEFAULT_ADAPTER_SOURCE = SCRIPTS.parent / "tools" / "mcp"
PHASES = ("cases", "journeys", "faults")
JOURNEY_SECONDS = 3 * 3600
FAULT_SECONDS = 3 * 3600
SDK_SUPPORTED = sys.platform != "win32"
ACCEPTANCE = SCRIPTS / "mcp_acceptance.py"
NEEDS_MEDIA = ("mcp_w7_journey.py", "mcp_w7_fx_journey.py", "mcp_shot.py")


def read_release(app: Path) -> dict[str, Any]:
    """The release record of an unpacked application."""
    return json.loads((adapter(app) / "release.json").read_text(encoding="utf-8"))


def read_identity(executable: Path, work: Path, media_tools: Path) -> dict[str, str]:
    """Start the installed worker and read what it says it is (`runtime.inspect`)."""
    folder = work / "identity"
    for name in ("workspace", "inputs"):
        (folder / name).mkdir(parents=True)
    worker = Worker(
        executable,
        folder / "workspace",
        folder / "inputs",
        folder / "worker.log",
        media_tools=media_tools,
    )
    try:
        return identity_record.identity_of(worker)
    finally:
        worker.close()


def run_mode_cases(
    names: list[str],
    executable: Path,
    output: Path,
    shards: int,
    *,
    media_tools: Path,
    fixtures: Path,
) -> dict[str, Any]:
    """Run the named acceptance tests in shards against one executable and read their results.

    The tests marked timed run after the shards, alone, and are read from the same folder.

    Args:
        names: The test method names.
        executable: The installed editor, or the staged SDK client.
        output: A new folder for the shards.
        shards: How many shards run at once.
        media_tools: The directory of ffmpeg and ffprobe.
        fixtures: The folder of the test-only programs (mcp_fake_rhubarb, mcp_ffprobe_fixture).
    """
    command = [
        sys.executable,
        str(ACCEPTANCE),
        "--executable",
        str(executable),
        "--media-tools",
        str(media_tools),
        "--fixtures",
        str(fixtures),
    ]
    output.mkdir(parents=True)
    mcp_shards.run(names, shards, output, command, timed_test_names())
    return stage.case_record(stage.read_results(output))


def run_cases(
    names: list[str],
    context: dict[str, Any],
    output: Path,
    shards: int,
) -> dict[str, Any]:
    """Run the deciding cases in both client modes."""
    inputs = {"media_tools": context["media_tools"], "fixtures": context["fixtures"]}
    cases = {
        "worker": run_mode_cases(names, context["executable"], output / "worker", shards, **inputs)
    }
    if not SDK_SUPPORTED:
        cases["sdk"] = stage.case_record({})
        return cases
    client = context["adapter"] / "fixtures" / SDK_CLIENT
    saved = dict(os.environ)
    os.environ["GROUNDZERO_NATIVE_EXECUTABLE"] = str(context["executable"])
    folders = [str(context["node"].parent), *filter(None, [saved.get("PATH")])]
    os.environ["PATH"] = os.pathsep.join(folders)
    try:
        cases["sdk"] = run_mode_cases(names, client, output / "sdk", shards, **inputs)
    finally:
        os.environ.clear()
        os.environ.update(saved)
    return cases


def journey_command(script: str, context: dict[str, Any], output: Path) -> list[str]:
    """The command line of one journey script against the installed application."""
    row = registry_module.SCRIPTS[script]
    command = [sys.executable, str(SCRIPTS / script), "--executable", str(context["executable"])]
    command += ["--output", str(output)]
    if script == "mcp_shot.py":
        return [*command, "--media-tools", str(context["media_tools"])]
    modes = ",".join(mode for mode in row["modes"] if mode == "worker" or SDK_SUPPORTED)
    command += ["--node", str(context["node"]), "--adapter", str(context["adapter"])]
    command += ["--modes", modes]
    if script in NEEDS_MEDIA:
        command += ["--media-tools", str(context["media_tools"])]
    if script == "mcp_w7_journey.py" and context["fake_rhubarb"]:
        command += ["--fake-rhubarb", str(context["fake_rhubarb"])]
    if row["flag"]:
        command.append("--installed")
    return command


def run_journey(script: str, context: dict[str, Any], output: Path) -> dict[str, Any]:
    """Run one journey script and condense its report; a script that wrote none is an error."""
    output.parent.mkdir(parents=True, exist_ok=True)
    started = time.monotonic()
    try:
        subprocess.run(
            journey_command(script, context, output),
            timeout=JOURNEY_SECONDS,
            check=False,
            stdin=subprocess.DEVNULL,
        )
    except subprocess.TimeoutExpired:
        pass
    report_file = output / registry_module.SCRIPTS[script]["report"]
    seconds = round(time.monotonic() - started, 1)
    if not report_file.is_file():
        return {"modes": {}, "error": f"{script} wrote no {report_file.name}", "seconds": seconds}
    report = json.loads(report_file.read_text(encoding="utf-8"))
    return {**stage.condense_journey(script, report), "seconds": seconds}


def run_faults(archive: Path, output: Path) -> dict[str, str]:
    """Run the installed-fault matrix on the archive and read the status of each case."""
    subprocess.run(
        [sys.executable, str(SCRIPTS / registry_module.FAULTS_SCRIPT)]
        + ["--archive", str(archive), "--output", str(output)],
        timeout=FAULT_SECONDS,
        check=False,
        stdin=subprocess.DEVNULL,
    )
    report_file = output / "report.json"
    if not report_file.is_file():
        return {}
    report = json.loads(report_file.read_text(encoding="utf-8"))
    return {name: row["status"] for name, row in report["cases"].items()}


def start_context(arguments: argparse.Namespace, work: Path) -> dict[str, Any]:
    """Unpack the archive and gather what every phase needs."""
    app = unpack(arguments.archive, work / "installed")
    context: dict[str, Any] = {
        "app": app,
        "executable": editor_program(app),
        "node": node_program(app),
        "media_tools": arguments.media_tools,
        "fake_rhubarb": arguments.fake_rhubarb,
        "fixtures": arguments.fixtures,
        "release": read_release(app),
    }
    if SDK_SUPPORTED and {"cases", "journeys"} & set(arguments.only):
        context["adapter"] = stage.stage_adapter(app, arguments.adapter_source, work / "sdk")
    return context


def execute(arguments: argparse.Namespace, work: Path) -> dict[str, Any]:
    """Run the chosen phases and return the run record."""
    home = work / "home"
    home.mkdir()
    context = start_context(arguments, work)
    release = context["release"]
    output = arguments.output
    run: dict[str, Any] = {
        "platform": identity_record.PLATFORMS[sys.platform],
        "recorded": time.strftime("%Y-%m-%d %H:%M:%S"),
        "build": {
            "digest": release["build_digest"],
            "version": release["version"],
            "archive": arguments.archive.name,
            "archive_sha256": sha256_file(arguments.archive),
            "executable_sha256": sha256_file(context["executable"]),
            "source_commit": mcp_census.source_revision(),
        },
        "cases": {"worker": stage.case_record({}), "sdk": stage.case_record({})},
        "journeys": {},
        "faults": {},
    }
    with stage.as_person(home):
        run["identity"] = read_identity(context["executable"], work, arguments.media_tools)
        require(
            release["build_digest"] in run["identity"]["build"],
            "release.json does not name the build the installed worker reports",
        )
        if "cases" in arguments.only:
            names = [
                case.partition("::")[2]
                for case in matrix.required_cases(
                    mcp_census.load_census(), registry_module.load_registry()
                )
            ]
            run["cases"] = run_cases(names, context, output / "cases", arguments.shards)
        if "journeys" in arguments.only:
            for script in arguments.scripts:
                run["journeys"][script] = run_journey(
                    script, context, output / "journeys" / Path(script).stem
                )
    if "faults" in arguments.only:
        run["faults"] = run_faults(arguments.archive, output / "faults")
    return run


def summarize(run: dict[str, Any]) -> list[str]:
    """One line per phase: how many passed of how many results."""
    lines = []
    for mode, record in run["cases"].items():
        total = len(record["passed"]) + len(record["failed"]) + len(record["skipped"])
        lines.append(
            f"cases ({mode}): {len(record['passed'])} passed, {len(record['failed'])} failed, "
            f"{len(record['skipped'])} skipped of {total}"
        )
    for script, recorded in run["journeys"].items():
        modes = ", ".join(f"{mode} {entry['status']}" for mode, entry in recorded["modes"].items())
        lines.append(f"journey {script}: {modes or recorded.get('error', 'no report')}")
    for name, status in run["faults"].items():
        lines.append(f"fault {name}: {status}")
    return lines


def passed_everything(run: dict[str, Any]) -> bool:
    """Whether every result the run holds is a pass."""
    cases = all(not record["failed"] for record in run["cases"].values())
    journeys = all(
        entry["status"] == "passed"
        for recorded in run["journeys"].values()
        for entry in recorded["modes"].values()
    ) and all(recorded["modes"] for recorded in run["journeys"].values())
    return cases and journeys and all(status == "passed" for status in run["faults"].values())


def print_registry() -> None:
    """Print each release journey with whether it applies and what carries it."""
    registry = registry_module.load_registry()
    for name, journey in registry["journeys"].items():
        print(f"{name} {journey['title']}: {journey['applies']}\n  {journey['why']}")
        for carrier in journey["carriers"]:
            print(f"  carried by {json.dumps(carrier)}")


def parse_arguments(argv: list[str] | None) -> argparse.Namespace:
    """Parse the command line."""
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("--list", action="store_true")
    parser.add_argument("--archive", type=Path)
    parser.add_argument("--media-tools", type=Path)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--adapter-source", type=Path, default=DEFAULT_ADAPTER_SOURCE)
    parser.add_argument(
        "--fixtures", type=Path, help="the build's mcp-fixtures folder, which the cases need"
    )
    parser.add_argument("--fake-rhubarb", type=Path)
    parser.add_argument("--shards", type=int, default=4)
    parser.add_argument("--only", default=",".join(PHASES))
    parser.add_argument("--journey", action="append", dest="scripts")
    parser.add_argument("--keep", action="store_true", help="keep the working folder")
    arguments = parser.parse_args(argv)
    if arguments.list:
        return arguments
    for name in ("archive", "media_tools", "output"):
        if getattr(arguments, name) is None:
            parser.error(f"--{name.replace('_', '-')} is required")
    arguments.only = [phase for phase in arguments.only.split(",") if phase]
    if not arguments.only or not set(arguments.only) <= set(PHASES):
        parser.error(f"--only takes {','.join(PHASES)}")
    known = registry_module.carrier_scripts(registry_module.load_registry())
    arguments.scripts = arguments.scripts or known
    if not set(arguments.scripts) <= set(known):
        parser.error(f"--journey takes {', '.join(known)}")
    for name in ("archive", "media_tools", "adapter_source"):
        setattr(arguments, name, getattr(arguments, name).resolve(strict=True))
    resolve_fixtures(parser, arguments)
    return arguments


def resolve_fixtures(parser: argparse.ArgumentParser, arguments: argparse.Namespace) -> None:
    """Default --fixtures to the folder of --fake-rhubarb; the cases phase cannot run without it."""
    if arguments.fixtures is None and arguments.fake_rhubarb is not None:
        arguments.fixtures = arguments.fake_rhubarb.parent
    if "cases" in arguments.only and arguments.fixtures is None:
        parser.error("the cases need --fixtures (the build's mcp-fixtures folder)")
    if arguments.fixtures is not None:
        arguments.fixtures = arguments.fixtures.resolve(strict=True)


def main(argv: list[str] | None = None) -> int:
    """Run the phases against an archive and write run.json."""
    arguments = parse_arguments(argv)
    if arguments.list:
        print_registry()
        return 0
    arguments.output = arguments.output.resolve()
    arguments.output.mkdir(parents=True, exist_ok=False)
    parent = None if sys.platform == "win32" else "/tmp"
    work = Path(tempfile.mkdtemp(prefix="gzr-", dir=parent)).resolve()
    try:
        run = execute(arguments, work)
    except Exception:  # noqa: BLE001 (the report keeps the traceback of what stopped the run)
        (arguments.output / "error.txt").write_text(traceback.format_exc(), encoding="utf-8")
        raise
    finally:
        make_writable(work)
        if not arguments.keep:
            shutil.rmtree(work, ignore_errors=True)
    (arguments.output / "run.json").write_text(json.dumps(run, indent=1) + "\n", encoding="utf-8")
    print("\n".join(summarize(run)))
    return 0 if passed_everything(run) else 1


if __name__ == "__main__":
    raise SystemExit(main())
