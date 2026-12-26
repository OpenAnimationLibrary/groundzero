"""Check the source and Windows results before reusing a Release run's archive."""

import json
import os
import re
import subprocess
import sys


REPOSITORY = "OpenAnimationLibrary/groundzero"
REGRESSION_JOBS = (
    "Windows Build / CadmiumRuntime / windows-runtime",
    "Windows Build / Windows",
    "Windows Build / InstalledApplication / windows installed application",
    "SeExpr Windows interpreter",
    "SeExpr Windows LLVM 14",
)


def request(endpoint, *, pages=False):
    args = ["gh", "api", endpoint]
    if pages:
        args.extend(["--paginate", "--slurp"])
    return json.loads(subprocess.check_output(args, text=True))


def qualify(repo, run_id, sha):
    if repo != REPOSITORY or not re.fullmatch(r"[1-9][0-9]*", run_id):
        raise ValueError("Expected a positive Release run ID in the Groundzero repository")
    if not re.fullmatch(r"[0-9a-f]{40}", sha):
        raise ValueError("Provide the full source commit SHA for the Windows archive")

    endpoint = f"repos/{repo}/actions/runs/{run_id}"
    run = request(endpoint)
    if (run["id"] != int(run_id) or run["repository"]["full_name"] != repo
            or (run.get("head_repository") or {}).get("full_name") != repo
            or run["path"] != ".github/workflows/release.yml"
            or run["event"] != "workflow_dispatch" or run["head_branch"] != "edition"
            or run["head_sha"] != sha or run["status"] != "completed"):
        raise ValueError("Expected a completed manual Release run on edition at the supplied SHA")

    # A legacy run can have failed or unassigned jobs on other platforms.
    pages = request(f"{endpoint}/jobs?filter=latest&per_page=100", pages=True)
    jobs = [job for page in pages for job in page["jobs"]]
    prefix = "Windows regression / "
    if not any(job["name"].startswith(prefix) for job in jobs):
        prefix = "Full regression / "
    for name in ["Windows x64 archive", *(prefix + suffix for suffix in REGRESSION_JOBS)]:
        matches = [job for job in jobs if job["name"] == name]
        if (len(matches) != 1 or matches[0]["status"] != "completed"
                or matches[0]["conclusion"] != "success"
                or matches[0]["run_id"] != run["id"] or matches[0]["head_sha"] != sha):
            raise ValueError(f"Missing or unsuccessful Windows qualification job: {name}")

    name = f"groundzero-release-win-x64-{sha}"
    pages = request(f"{endpoint}/artifacts?name={name}&per_page=100", pages=True)
    archives = [a for page in pages for a in page["artifacts"] if a["name"] == name]
    if (len(archives) != 1 or archives[0]["expired"] or archives[0]["size_in_bytes"] <= 0
            or archives[0]["workflow_run"]["id"] != run["id"]
            or archives[0]["workflow_run"]["head_sha"] != sha):
        raise ValueError(f"Expected a single available Windows archive for this run: {name}")


if __name__ == "__main__":
    try:
        qualify(os.environ["GH_REPO"], os.environ["SOURCE_RUN_ID"], os.environ["SOURCE_SHA"])
    except (KeyError, TypeError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f"Windows archive qualification failed: {error}")
