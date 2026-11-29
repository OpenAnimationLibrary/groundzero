"""Run unittest discovery and report each failing test as a GitHub annotation.

Takes the arguments of ``python -m unittest discover`` that the workflows use
(-s, -p, -t, -v) and prints one ``::error`` workflow command per failed,
errored or unexpectedly passing test, so a failure names its test, file and
line in the check summary instead of only in the step log.
"""

import argparse
import os
import sys
import traceback
import unittest
from pathlib import Path


def escape_data(text):
    """Escape a workflow command message."""
    return text.replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")


def escape_property(text):
    """Escape a workflow command property value."""
    return escape_data(text).replace(":", "%3A").replace(",", "%2C")


def emit(line):
    """Write a workflow command as UTF-8 whatever the console code page is."""
    sys.stdout.flush()
    sys.stdout.buffer.write((line + "\n").encode("utf-8"))
    sys.stdout.buffer.flush()


def own_frames(trace):
    """Skip the leading frames of unittest itself, as its own report does."""
    while trace is not None and "__unittest" in trace.tb_frame.f_globals:
        trace = trace.tb_next
    return trace


def workspace_path(path):
    """Return the path relative to the working directory when it is on that drive."""
    try:
        return Path(os.path.relpath(path)).as_posix()
    except ValueError:
        return path.as_posix()


class AnnotatingResult(unittest.TextTestResult):
    """Text result that also emits an annotation for every failing test."""

    start = Path.cwd()

    def annotate(self, kind, test, err):
        properties = [f"title={escape_property(f'{kind}: {test.id()}')}"]
        message = kind
        if err is not None:
            message = "".join(traceback.format_exception(err[0], err[1], own_frames(err[2])))
            message = message.rstrip()
            for frame in reversed(traceback.extract_tb(err[2])):
                path = Path(frame.filename).resolve()
                if path.is_relative_to(self.start):
                    properties = [
                        f"file={escape_property(workspace_path(path))}",
                        f"line={frame.lineno}",
                        *properties,
                    ]
                    break
        emit(f"::error {','.join(properties)}::{escape_data(message)}")

    def addFailure(self, test, err):
        super().addFailure(test, err)
        self.annotate("FAIL", test, err)

    def addError(self, test, err):
        super().addError(test, err)
        self.annotate("ERROR", test, err)

    def addSubTest(self, test, subtest, err):
        super().addSubTest(test, subtest, err)
        if err is not None:
            failed = issubclass(err[0], subtest.failureException)
            self.annotate("FAIL" if failed else "ERROR", subtest, err)

    def addUnexpectedSuccess(self, test):
        super().addUnexpectedSuccess(test)
        self.annotate("UNEXPECTED SUCCESS", test, None)


class AnnotatingRunner(unittest.TextTestRunner):
    """Text runner whose result annotates failures."""

    # ty reads TextTestResult as generic in its stream type, which the class is not at run time.
    resultclass = AnnotatingResult  # ty: ignore[invalid-assignment]


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("-s", "--start-directory", default=".")
    parser.add_argument("-p", "--pattern", default="test*.py")
    parser.add_argument("-t", "--top-level-directory", default=None)
    parser.add_argument("-v", "--verbose", action="store_true")
    arguments = parser.parse_args()

    # Match `python -m unittest`: the working directory, not this script's
    # folder, is first on the import path.
    sys.path[0] = os.getcwd()
    AnnotatingResult.start = Path(arguments.start_directory).resolve()
    suite = unittest.defaultTestLoader.discover(
        arguments.start_directory, arguments.pattern, arguments.top_level_directory
    )
    runner = AnnotatingRunner(verbosity=2 if arguments.verbose else 1)
    result = runner.run(suite)
    if result.testsRun == 0:
        emit(
            "::error title=No tests ran::"
            + escape_data(f"No test in {arguments.start_directory} matches {arguments.pattern}.")
        )
        return 5
    return 0 if result.wasSuccessful() else 1


if __name__ == "__main__":
    sys.exit(main())
