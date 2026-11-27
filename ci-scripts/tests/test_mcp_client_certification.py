"""Qualify the Claude Code certification's parsing, checks and evidence file.

No editor, archive from a build or Claude Code runs here: a stand-in for the claude program
answers the way its documented commands do, and the person is a scripted list of answers.
"""

from __future__ import annotations

import json
import shlex
import stat
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_client_certification as cert
import mcp_install_cases as cases

POSIX_ONLY = unittest.skipIf(sys.platform == "win32", "the stand-in claude is a script")
FAKE_CLAUDE = r"""#!/usr/bin/env python3
import json, os, sys

args = sys.argv[1:]
config = os.path.join(os.environ["CLAUDE_CONFIG_DIR"], ".claude.json")
with open(os.environ["FAKE_LOG"], "a") as log:
    log.write(json.dumps(args) + "\n")


def servers():
    try:
        with open(config) as stream:
            return json.load(stream)
    except OSError:
        return {}


def save(data):
    with open(config, "w") as stream:
        json.dump(data, stream)


if args[:1] == ["--version"]:
    print("9.9.9 (Claude Code)")
elif args[:2] == ["mcp", "add"]:
    if not os.environ.get("FAKE_IGNORE_CONFIG"):
        data = servers()
        data[args[args.index("--scope") + 2]] = {"command": args[args.index("--") + 1 :]}
        save(data)
elif args[:2] == ["mcp", "get"]:
    sys.exit(0 if args[2] in servers() else 1)
elif args[:2] == ["mcp", "list"]:
    for name in servers():
        print(f"{name}: node x - \u2713 Connected")
elif args[:2] == ["mcp", "remove"]:
    data = servers()
    data.pop(args[-1], None)
    save(data)
elif args[:1] == ["-p"]:
    for tool in filter(None, os.environ.get("FAKE_TOOLS", "").split(",")):
        block = {"type": "tool_use", "name": tool, "input": {}}
        print(json.dumps({"type": "assistant", "message": {"content": [block]}}))
    result = {"type": "result", "is_error": False, "result": os.environ["FAKE_REPLY"]}
    print(json.dumps(result))
"""
POSIX_LINE = (
    "claude mcp add --scope user groundzero -- /usr/local/bin/node "
    "'/opt/gz mcp/dist/cli.js' --folder '/Users/ann/Ann'\\''s Shot'"
)
WINDOWS_LINE = (
    'claude mcp add --scope user groundzero -- "C:\\Program Files\\nodejs\\node.exe" '
    'C:\\GZ\\mcp\\dist\\cli.js --folder "D:\\Art \\"B\\""'
)


class Scripted(cert.Prompter):
    """A person who answers from a list and remembers what they were told."""

    def __init__(self, *answers: str) -> None:
        self.answers = list(answers)
        self.said: list[str] = []
        self.asked: list[str] = []

    def say(self, text: str) -> None:
        self.said.append(text)

    def ask(self, prompt: str) -> str:
        self.asked.append(prompt)
        return self.answers.pop(0)


def installation(root: Path) -> Path:
    """An application folder with the three files a line names."""
    app = root / cases.APPLICATION
    for path in (
        cases.node_program(app),
        cases.adapter(app) / "dist" / "cli.js",
        cases.editor_program(app),
    ):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("x", encoding="utf-8")
    return app


def make_session(root: Path, prompter: cert.Prompter) -> cert.Session:
    """A session whose folders are below a root and whose claude is not yet chosen."""
    work = root / "work"
    work.mkdir()
    return cert.Session(
        archive=root / "a.zip",
        work=work,
        home=work / "home",
        config="isolated",
        claude=root / "claude",
        claude_env={},
        config_dir=work / "config",
        prompter=prompter,
    )


def live_words(app: Path) -> list[str]:
    return [
        *cert.HEAD,
        cert.LIVE_SERVER,
        "--",
        str(cases.node_program(app)),
        str(cases.adapter(app) / "dist" / "cli.js"),
        "--executable",
        str(cases.editor_program(app)),
        "--live-discover",
    ]


def headless_words(app: Path) -> list[str]:
    return [*live_words(app)[:5], cert.HEADLESS_SERVER, *live_words(app)[6:9]]


class SplitTests(unittest.TestCase):
    def test_a_posix_line_gives_the_words_a_shell_would(self) -> None:
        """Single quotes keep a space and an apostrophe inside one word."""
        self.assertEqual(
            cert.split_words(POSIX_LINE, windows=False),
            [
                *cert.HEAD,
                "groundzero",
                "--",
                "/usr/local/bin/node",
                "/opt/gz mcp/dist/cli.js",
                "--folder",
                "/Users/ann/Ann's Shot",
            ],
        )

    def test_a_windows_line_keeps_backslashes_and_unescapes_quotes(self) -> None:
        self.assertEqual(
            cert.split_words(WINDOWS_LINE, windows=True),
            [
                *cert.HEAD,
                "groundzero",
                "--",
                "C:\\Program Files\\nodejs\\node.exe",
                "C:\\GZ\\mcp\\dist\\cli.js",
                "--folder",
                'D:\\Art "B"',
            ],
        )

    def test_an_unclosed_quote_fails_for_both_kinds_of_line(self) -> None:
        for windows, line in ((False, "claude 'mcp"), (True, 'claude "mcp')):
            with self.assertRaisesRegex(cases.CaseFailure, "unclosed quote"):
                cert.split_words(line, windows=windows)

    def test_an_empty_quoted_word_is_a_word(self) -> None:
        self.assertEqual(cert.split_words('a "" b', windows=True), ["a", "", "b"])


class LineTests(unittest.TestCase):
    def setUp(self) -> None:
        self.directory = tempfile.TemporaryDirectory()
        self.app = installation(Path(self.directory.name))

    def tearDown(self) -> None:
        self.directory.cleanup()

    def problems(self, words: list[str], live: bool = True) -> list[str]:
        server = cert.LIVE_SERVER if live else cert.HEADLESS_SERVER
        return cert.line_problems(words, self.app, server, live)

    def test_the_line_this_installation_prints_has_no_problem(self) -> None:
        self.assertEqual(self.problems(live_words(self.app)), [])
        self.assertEqual(self.problems(headless_words(self.app), live=False), [])

    def test_the_application_folder_may_stand_for_the_editor(self) -> None:
        words = live_words(self.app)
        words[10] = str(self.app)
        self.assertEqual(self.problems(words), [])

    def test_each_difference_is_named(self) -> None:
        other = self.app.parent / "elsewhere"
        other.write_text("x", encoding="utf-8")
        cases_ = {
            "a different Node.js": (7, str(other), "installed Node.js"),
            "a different adapter": (8, str(other), "installed adapter"),
            "a different editor": (10, str(other), "installed editor"),
            "another server name": (5, "other", "should start with"),
            "another scope": (4, "project", "should start with"),
            "another ending": (11, "--live-session", "--live-discover"),
        }
        for label, (index, value, expected) in cases_.items():
            words = live_words(self.app)
            words[index] = value
            found = " | ".join(self.problems(words))
            self.assertIn(expected, found, label)

    def test_a_word_more_or_less_than_the_line_has_is_refused(self) -> None:
        self.assertIn("expected 5 words", " ".join(self.problems([*live_words(self.app), "x"])))
        self.assertIn("expected 5 words", " ".join(self.problems(live_words(self.app)[:-1])))
        headless = headless_words(self.app)
        self.assertIn("expected 2 words", " ".join(self.problems([*headless, "--folder"], False)))

    def test_a_line_that_is_not_a_claude_command_is_refused_without_an_error(self) -> None:
        self.assertTrue(self.problems(["ls"]))
        self.assertTrue(self.problems([]))

    def test_the_headless_line_is_found_in_doctors_output(self) -> None:
        line = "claude mcp add --scope user groundzero -- node /x/cli.js"
        output = f"Everything works.\n\nAdd the server to Claude Code:\n  {line}\n\nAdd to Codex:\n"
        self.assertEqual(cert.find_line(output, "groundzero"), line)
        with self.assertRaisesRegex(cases.CaseFailure, "no line that starts with"):
            cert.find_line("nothing here", "groundzero")
        with self.assertRaises(cases.CaseFailure):
            cert.find_line(output, "groundzero-live")


class OutputTests(unittest.TestCase):
    def stream(self, *events: dict[str, object]) -> str:
        return "\n".join(["not json", *(json.dumps(e) for e in events), "[1]"])

    def test_tool_calls_errors_and_the_final_text_are_read_from_the_stream(self) -> None:
        use = {"type": "tool_use", "name": "mcp__groundzero-live__live_inspect", "input": {}}
        bad = {"type": "tool_result", "is_error": True, "content": "refused"}
        reply = cert.parse_stream(
            self.stream(
                {"type": "system", "subtype": "init"},
                {"type": "assistant", "message": {"content": [use, {"type": "text", "text": "x"}]}},
                {"type": "user", "message": {"content": [bad]}},
                {"type": "result", "is_error": False, "result": "CERT-LIVE-OK 1 2"},
            )
        )
        self.assertEqual(reply.tool_calls, ("mcp__groundzero-live__live_inspect",))
        self.assertEqual((reply.tool_errors, reply.is_error), (1, False))
        self.assertEqual(reply.text, "CERT-LIVE-OK 1 2")

    def test_a_stream_with_no_result_is_a_failure(self) -> None:
        with self.assertRaisesRegex(cases.CaseFailure, "reported no result"):
            cert.parse_stream(self.stream({"type": "assistant", "message": {"content": []}}))

    def test_a_tool_is_called_when_its_name_ends_the_servers_tool_name(self) -> None:
        reply = cert.Reply("", False, ("mcp__groundzero__scene_create", "x__live_inspect2"), 0)
        self.assertTrue(cert.tool_called(reply, "scene.create"))
        self.assertFalse(cert.tool_called(reply, "live.inspect"))
        self.assertFalse(cert.tool_called(reply, "create"))

    def test_the_sentinel_line_must_be_there_and_the_run_must_not_be_an_error(self) -> None:
        good = cert.Reply("thinking\nCERT-LIVE-OK 1 2\n", False, (), 0)
        self.assertEqual(cert.sentinel(good, "CERT-LIVE-OK"), "CERT-LIVE-OK 1 2")
        for text, is_error in (("CERT-LIVE-FAIL no editor", False), ("CERT-LIVE-OK 1 2", True)):
            with self.assertRaises(cases.CaseFailure):
                cert.sentinel(cert.Reply(text, is_error, (), 0), "CERT-LIVE-OK")

    def test_a_server_is_connected_only_when_its_own_line_says_so(self) -> None:
        listing = (
            "Checking MCP server health...\n\n"
            "other: node a.js - \u2713 Connected\n"
            "groundzero-live: node b.js --live-discover - \u2717 Failed to connect\n"
            "groundzero: node c.js - \u2713 Connected\n"
        )
        self.assertEqual(cert.server_connected(listing, "groundzero")[0], True)
        self.assertEqual(cert.server_connected(listing, "groundzero-live")[0], False)
        self.assertEqual(cert.server_connected(listing, "absent"), (False, ""))

    def test_a_prompt_has_no_built_in_tools_and_only_the_servers_tools_allowed(self) -> None:
        arguments = cert.prompt_arguments("do it", "groundzero-live")
        self.assertEqual(arguments[:2], ["-p", "do it"])
        self.assertEqual(arguments[arguments.index("--tools") + 1], "")
        self.assertEqual(arguments[-2:], ["--allowedTools", "mcp__groundzero-live"])
        self.assertLess(arguments.index("--tools"), arguments.index("--allowedTools"))
        self.assertIn("stream-json", arguments)
        self.assertIn("--verbose", arguments)

    def test_the_fixed_prompts_name_the_tools_and_the_sentinels_the_steps_check(self) -> None:
        self.assertIn("live.inspect", cert.LIVE_PROMPT)
        self.assertIn("live.object.create", cert.LIVE_PROMPT)
        self.assertIn(cert.LIVE_OBJECT, cert.LIVE_PROMPT)
        self.assertIn("CERT-LIVE-OK", cert.LIVE_PROMPT)
        self.assertIn("CERT-READBACK", cert.READBACK_PROMPT)
        for tool in ("scene.create", "column.create", "scene.summary", cert.HEADLESS_COLUMN):
            self.assertIn(tool, cert.HEADLESS_PROMPT)
        self.assertIn("CERT-HEADLESS-OK", cert.HEADLESS_PROMPT)


class StartTests(unittest.TestCase):
    def test_it_refuses_in_ci(self) -> None:
        for environ in ({"CI": "true"}, {"GITHUB_ACTIONS": "true"}):
            with self.assertRaisesRegex(cert.Refusal, "never in CI"):
                cert.refuse_in_ci(environ)
        cert.refuse_in_ci({"CI": "", "HOME": "/x"})

    def test_an_isolated_configuration_needs_a_login_from_the_environment(self) -> None:
        home, config = Path("/tmp/h"), Path("/tmp/c")
        with self.assertRaisesRegex(cert.Refusal, "ANTHROPIC_API_KEY or CLAUDE_CODE_OAUTH_TOKEN"):
            cert.claude_environment("isolated", home, config, {"PATH": "/bin"})
        env = cert.claude_environment("isolated", home, config, {"CLAUDE_CODE_OAUTH_TOKEN": "t"})
        self.assertEqual(env["CLAUDE_CONFIG_DIR"], str(config))
        self.assertEqual(env["HOME"], str(home))
        self.assertEqual(env["CLAUDE_CODE_OAUTH_TOKEN"], "t")

    def test_your_own_configuration_keeps_your_own_environment(self) -> None:
        environ = {"HOME": "/Users/x", "PATH": "/bin"}
        env = cert.claude_environment("mine", Path("/tmp/h"), Path("/tmp/c"), environ)
        self.assertEqual(env, environ)
        self.assertIsNot(env, environ)

    def test_the_claude_program_is_the_one_given_or_a_refusal(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            program = Path(name) / "claude"
            program.write_text("x", encoding="utf-8")
            self.assertEqual(cert.find_claude(program), program.resolve())
            with self.assertRaises(cases.CaseFailure):
                cert.find_claude(Path(name) / "missing")

    def test_the_arguments_need_an_archive_and_an_output_unless_the_checklist_is_asked(
        self,
    ) -> None:
        self.assertTrue(cert.parse_arguments(["--checklist"]).checklist)
        with self.assertRaises(SystemExit):
            cert.parse_arguments(["--archive", "a.zip"])
        found = cert.parse_arguments(["--archive", "a.zip", "--output", "o"])
        self.assertEqual(found.config, "isolated")

    def test_the_checklist_lists_what_the_person_does_and_what_is_kept(self) -> None:
        for words in (
            "Windows > Live Automation",
            "Connect",
            "Copy for Claude Code",
            "evidence.json",
        ):
            self.assertIn(words, cert.CHECKLIST)
        self.assertIn(cert.LIVE_OBJECT, cert.CHECKLIST)


class EvidenceTests(unittest.TestCase):
    def test_steps_run_in_order_the_first_failure_skips_the_rest_and_each_is_written(self) -> None:
        ran: list[str] = []

        def passes(_: cert.Session) -> dict[str, object]:
            ran.append("passes")
            return {"seen": 1}

        def fails(_: cert.Session) -> dict[str, object]:
            ran.append("fails")
            raise cases.CaseFailure("the editor shows nothing")

        def never(_: cert.Session) -> dict[str, object]:
            ran.append("never")
            return {}

        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            talker = Scripted()
            session = make_session(root, talker)
            evidence = cert.Evidence(root / "evidence.json", {"archive": "a.zip"})
            steps = (("one", passes), ("two", fails), ("three", never))
            self.assertFalse(cert.run_steps(session, evidence, steps))
            evidence.finish(False, {"cleanup": {}})
            document = json.loads((root / "evidence.json").read_text(encoding="utf-8"))
        self.assertEqual(ran, ["passes", "fails"])
        self.assertEqual(list(document["steps"]), ["one", "two", "three"])
        self.assertEqual(document["steps"]["one"]["evidence"], {"seen": 1})
        self.assertEqual(document["steps"]["two"]["status"], "failed")
        self.assertIn("the editor shows nothing", document["steps"]["two"]["error"])
        self.assertEqual(document["steps"]["three"], {"status": "skipped"})
        self.assertEqual((document["status"], document["schema"]), ("failed", 1))
        self.assertEqual(document["archive"], "a.zip")
        self.assertIn("finished", document)

    def test_an_interrupt_at_a_prompt_is_a_failed_step_not_a_crash(self) -> None:
        def interrupted(_: cert.Session) -> dict[str, object]:
            raise KeyboardInterrupt

        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            evidence = cert.Evidence(root / "evidence.json", {})
            ok = cert.run_steps(make_session(root, Scripted()), evidence, (("ask", interrupted),))
        self.assertFalse(ok)
        self.assertEqual(evidence.document["steps"]["ask"]["status"], "failed")

    def test_every_step_the_brief_names_is_there_in_its_order(self) -> None:
        self.assertEqual(
            [name for name, _ in cert.STEPS],
            [
                "install",
                "connect_line",
                "line_matches",
                "mcp_add",
                "claude_version",
                "mcp_list",
                "live_edit",
                "live_confirm",
                "headless_edit",
            ],
        )

    def test_a_passing_run_is_marked_passed(self) -> None:
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            evidence = cert.Evidence(root / "evidence.json", {})
            ok = cert.run_steps(make_session(root, Scripted()), evidence, (("a", lambda _: {}),))
            evidence.finish(ok, {})
        self.assertEqual(evidence.document["status"], "passed")


@POSIX_ONLY
class ClaudeTests(unittest.TestCase):
    """The steps that run the claude program, against a stand-in that keeps what it was asked."""

    def setUp(self) -> None:
        self.directory = tempfile.TemporaryDirectory()
        self.root = Path(self.directory.name).resolve()
        program = self.root / "claude"
        program.write_text(FAKE_CLAUDE, encoding="utf-8")
        program.chmod(program.stat().st_mode | stat.S_IXUSR)
        self.log = self.root / "calls.log"
        self.talker = Scripted()
        self.session_ = make_session(self.root, self.talker)
        self.session_.claude = program
        self.session_.config_dir.mkdir(parents=True)
        environ = {"ANTHROPIC_API_KEY": "key", "FAKE_LOG": str(self.log), "FAKE_REPLY": ""}
        self.session_.claude_env = {
            **cert.claude_environment(
                "isolated", self.session_.home, self.session_.config_dir, environ
            ),
            **{k: v for k, v in environ.items() if k.startswith("FAKE")},
        }

    def tearDown(self) -> None:
        self.directory.cleanup()

    def calls(self) -> list[list[str]]:
        if not self.log.is_file():
            return []
        return [json.loads(line) for line in self.log.read_text(encoding="utf-8").splitlines()]

    def test_the_copied_line_is_run_word_for_word_into_the_temporary_configuration(self) -> None:
        app = installation(self.root)
        words = live_words(app)
        found = cert.add_server(self.session_, shlex.join(words), cert.LIVE_SERVER)
        self.assertEqual(self.calls(), [words[1:]])
        self.assertTrue(found["written_to_temporary_configuration"])
        saved = json.loads((self.session_.config_dir / ".claude.json").read_text("utf-8"))
        self.assertEqual(saved[cert.LIVE_SERVER]["command"], words[7:])
        self.assertEqual(self.session_.added, [cert.LIVE_SERVER])

    def test_a_claude_that_ignores_the_temporary_configuration_fails_the_step(self) -> None:
        self.session_.claude_env["FAKE_IGNORE_CONFIG"] = "1"
        words = live_words(installation(self.root))
        with self.assertRaisesRegex(cases.CaseFailure, "ignored CLAUDE_CONFIG_DIR"):
            cert.add_server(self.session_, shlex.join(words), cert.LIVE_SERVER)

    def test_your_own_configuration_is_not_touched_unless_it_is_free_of_the_name(self) -> None:
        self.session_.config = "mine"
        (self.session_.config_dir / ".claude.json").write_text(
            json.dumps({cert.LIVE_SERVER: {}}), encoding="utf-8"
        )
        words = live_words(installation(self.root))
        with self.assertRaisesRegex(cases.CaseFailure, "already has a server"):
            cert.add_server(self.session_, shlex.join(words), cert.LIVE_SERVER)
        self.assertEqual(self.session_.added, [])
        self.assertNotIn(["mcp", "add"], [call[:2] for call in self.calls()])

    def test_the_version_is_recorded_exactly_as_printed(self) -> None:
        found = cert.step_claude_version(self.session_)
        self.assertEqual(found["version"], "9.9.9 (Claude Code)")
        self.assertEqual(self.calls(), [["--version"]])

    def test_a_server_that_was_added_is_listed_connected(self) -> None:
        words = live_words(installation(self.root))
        cert.add_server(self.session_, shlex.join(words), cert.LIVE_SERVER)
        found = cert.step_mcp_list(self.session_)
        self.assertEqual(found["attempts"], 1)
        self.assertIn(cert.LIVE_SERVER, found["line"])

    def test_the_live_edit_needs_the_sentinel_and_both_live_tools_to_have_been_called(self) -> None:
        env = self.session_.claude_env
        env["FAKE_REPLY"] = "CERT-LIVE-OK 1 2"
        env["FAKE_TOOLS"] = "mcp__groundzero-live__live_inspect"
        with self.assertRaisesRegex(cases.CaseFailure, "never called live.object.create"):
            cert.step_live_edit(self.session_)
        env["FAKE_TOOLS"] = ",".join(
            f"mcp__groundzero-live__{name}"
            for name in ("live_inspect", "live_object_create", "live_inspect")
        )
        found = cert.step_live_edit(self.session_)
        self.assertEqual(found["sentinel"], "CERT-LIVE-OK 1 2")
        self.assertEqual(len(found["tool_calls"]), 3)
        sent = self.calls()[-1]
        self.assertEqual(sent[sent.index("--allowedTools") + 1], "mcp__groundzero-live")

    def test_the_person_must_see_the_edit_before_it_is_read_back(self) -> None:
        self.session_.prompter = Scripted("n")
        with self.assertRaisesRegex(cases.CaseFailure, "did not see the edit"):
            cert.step_live_confirm(self.session_)
        self.assertEqual(self.calls(), [])
        self.session_.prompter = Scripted("y")
        env = self.session_.claude_env
        env["FAKE_REPLY"] = f"CERT-READBACK Camera1, {cert.LIVE_OBJECT}"
        env["FAKE_TOOLS"] = "mcp__groundzero-live__live_inspect"
        found = cert.step_live_confirm(self.session_)
        self.assertTrue(found["person_confirmed"])
        env["FAKE_REPLY"] = "CERT-READBACK Camera1"
        with self.assertRaisesRegex(cases.CaseFailure, "does not list"):
            self.session_.prompter = Scripted("y")
            cert.step_live_confirm(self.session_)

    def test_the_pasted_line_is_checked_against_the_installation(self) -> None:
        app = installation(self.root)
        self.session_.app = app
        self.session_.pasted = shlex.join(live_words(app))
        self.assertEqual(cert.step_line_matches(self.session_)["words"], live_words(app))
        self.session_.pasted = shlex.join(live_words(app)[:-1])
        with self.assertRaisesRegex(cases.CaseFailure, "not this installation's"):
            cert.step_line_matches(self.session_)

    def test_the_install_step_checks_the_checksum_and_finds_the_parts(self) -> None:
        app = installation(self.root / "packed")
        (cases.adapter(app) / "release.json").write_text('{"version": "1.8"}', encoding="utf-8")
        archive = self.root / "GroundZero-1.8.zip"
        cases.zip_application(app, archive)
        digest = cases.sha256_file(archive)
        line = f"{digest}  {archive.name}\n"
        archive.with_name(archive.name + ".sha256").write_text(line, encoding="ascii")
        self.session_.archive = archive
        found = cert.step_install(self.session_)
        self.assertEqual(found["archive_sha256"], digest)
        self.assertEqual(found["release"], {"version": "1.8"})
        self.assertTrue(cases.node_program(self.session_.installed).is_file())
        archive.with_name(archive.name + ".sha256").write_text("0" * 64 + "  x\n", "ascii")
        with self.assertRaisesRegex(cases.CaseFailure, "does not match"):
            cert.step_install(self.session_)

    def test_the_servers_a_run_added_to_your_configuration_are_removed_at_the_end(self) -> None:
        words = live_words(installation(self.root))
        cert.add_server(self.session_, shlex.join(words), cert.LIVE_SERVER)
        self.session_.config = "mine"
        found = cert.clean_up(self.session_)
        self.assertEqual(
            found["cleanup"]["removed_from_your_configuration"],
            [{"server": cert.LIVE_SERVER, "returncode": 0}],
        )
        saved = json.loads((self.session_.config_dir / ".claude.json").read_text("utf-8"))
        self.assertNotIn(cert.LIVE_SERVER, saved)

    def test_an_isolated_run_removes_nothing_because_its_configuration_is_deleted(self) -> None:
        self.assertEqual(
            cert.clean_up(self.session_)["cleanup"]["removed_from_your_configuration"], []
        )


if __name__ == "__main__":
    unittest.main()
