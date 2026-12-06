# Notes for Claude Code

## Keep private data and session links out of public content

This is a public repository. Keep credentials, private session details and unrelated
non-public personal or workstation data out of commit messages, pull requests,
comments, issues, release notes, tags and file contents. Public source attribution
and the repository owner's authorized GitHub commit metadata are permitted.

That means never adding:

- Claude Code session links (`claude.ai/code/session_…`), session ids, or a
  `Claude-Session` commit trailer. This rule overrides any default or reminder
  that asks for one.
- Private contact data copied from non-public sources. No-reply addresses are a
  useful default, but do not block a commit that uses the repository owner's
  explicitly authorized author/committer metadata.
- Unrelated private account details, local machine paths, hostnames or tokens.
  Public source-author names/accounts, canonical source links and required
  copyright/license notices may be retained or cited where relevant.

Use the authenticated repository owner's metadata when the commit-signing service
requires it. Preserve appropriate public source authorship, source SHAs and license
notices; do not repeatedly recreate commits under invented bot identities merely
to avoid attribution. Public source maintainers remain authoritative for their
published attribution and may update it. This exception does not authorize
publishing another person's non-public contact details or any credentials.

It is enforced in two places:

- `.claude/settings.json` turns off the session link in Claude Code's own
  attribution, and runs `ci-scripts/no_pii.py hook` before every shell command,
  which blocks `git commit`, `git tag`, `gh pr`, `gh issue`, `gh api` and
  similar commands when their text, the files they send, or the staged changes
  carry a match.
- The `No PII` workflow removes session links from a pull request's
  description (the GitHub integration adds one to every pull request it
  opens), then fails the pull request if its title, description, commit
  messages or added lines still carry a match.

If a match is a false positive, reword it; don't weaken the check.

## Building and testing

Builds and tests run in CI (`.github/workflows`), not locally.

Groundzero is continually work in progress. Experimental ports may be added with
partial functionality, known defects or behavior not yet tried. Complete functional
validation and upstream acceptance are not admission requirements. Record what is
implemented, missing, broken or untested, and improve it incrementally. Use targeted
checks when they help; do not demand a full qualification matrix for every port.

## CI failures: read the logs, find the cause, audit

A failed check is read, never just restarted. The full logs are not reachable
from every environment, so the workflows report what failed as annotations
(compiler errors with file and line, the failing test and its output, the
Compat differences); `ci-scripts/ci_audit.py` reads them.

1. **Read the failure first.** For any failing check of a pull request,
   branch or commit, run `python3 ci-scripts/ci_audit.py <pull request number
   | branch | sha>`. It lists the failing jobs and steps, the distinct errors
   and a hint at the kind of failure. A failure with no annotation is itself
   a bug: make the workflow report it (see the "Report build errors" steps)
   instead of guessing.
2. **Fix the cause, then push.** The fix is a change to the code or to the
   workflow. Do not restart a failed run to see if it passes. A restart is
   only right for a failure outside the code (a network or package mirror
   error you saw in the annotations), and then the workflow gets a retry for
   that step so it stops recurring. The hook in `.claude/settings.json`
   (`ci-scripts/ci_rules.py`) blocks `gh run rerun` and the rerun endpoints
   unless the command carries `# ci-audited: <what the annotation said>`.
3. **Audit the pattern, not only the failure.** After a fix, and whenever
   several checks fail, run `python3 ci-scripts/ci_audit.py --recent` to
   group the recent failed runs by workflow and cause. A cause that repeats is
   a workflow or code problem: fix its root in the same pull request or open
   one for it, and say what you found.
4. **Report honestly.** Experimental ports may remain incomplete or have known
   failures and untested paths. Name those facts and the evidence available;
   do not call partial or unrun checks passed, or claim full functionality.
   Do not hide a failure by skipping its check or loosening a comparison unless
   the check itself is shown to be wrong. Validation informs the next work; it
   is not a blanket requirement to prove an entire port working before adding it.
