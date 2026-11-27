"""Prove the schema checks follow a call into the function the compiler would run.

Each case builds a few small sources the way the worker's files are laid out and asks
mcp_schema_required which result keys a handler writes on every path. The cases are the ways
lookup by bare name went wrong (W6B-2, M36, M40): a same-named function of another file, a
call inside a condition taken for a definition, an anonymous-namespace helper of another file.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_schema_required as required
from mcp_source_index import SourceIndex, masked

TABLE = 'const Handlers handlers{{"demo.tool", runDemo}};\n'


def keys(files: dict[str, str]) -> set[str]:
    """The keys the demo.tool handler writes on every path, over sources in name order."""
    texts = {Path(name): text for name, text in sorted(files.items())}
    found = required.proven(required.tree(texts))
    return found["demo.tool"][1]


REPORT = """
namespace GroundzeroAutomation {
QJsonObject Report::toJson() const { return {{"profile", name}}; }
}
"""
HANDLER = (
    """
namespace GroundzeroAutomation {
QJsonValue runDemo(Context& context, const QJsonObject& params) {
  const Report report = makeReport(params);
  return report.toJson();
}
"""
    + TABLE
    + "}\n"
)


class SameNamedFunctionTest(unittest.TestCase):
    def test_other_files_same_named_method_does_not_prove_or_hide_a_field(self) -> None:
        """A file that sorts first and defines another class's toJson changes nothing: the
        call runs Report::toJson, the receiver's class (W6B-2)."""
        early = """
namespace GroundzeroAutomation {
QJsonObject BakeReport::toJson() const { return {{"sampled_range", 1}}; }
}
"""
        alone = keys({"automation_delivery.cpp": HANDLER, "automation_report.cpp": REPORT})
        crowded = keys(
            {
                "automation_bake_report.cpp": early,
                "automation_delivery.cpp": HANDLER,
                "automation_report.cpp": REPORT,
            }
        )
        self.assertEqual(alone, {"profile"})
        self.assertEqual(crowded, {"profile"})

    def test_free_function_of_the_callers_file_wins(self) -> None:
        handler = (
            """
namespace GroundzeroAutomation {
namespace {
QJsonObject summary() { return {{"own", 1}}; }
}
QJsonValue runDemo(Context&, const QJsonObject&) { return summary(); }
"""
            + TABLE
            + "}\n"
        )
        other = """
namespace GroundzeroAutomation {
QJsonObject summary() { return {{"other", 1}}; }
}
"""
        self.assertEqual(keys({"automation_a.cpp": other, "automation_b.cpp": handler}), {"own"})

    def test_anonymous_helper_of_another_file_is_not_visible(self) -> None:
        handler = (
            """
namespace GroundzeroAutomation {
QJsonValue runDemo(Context&, const QJsonObject&) { return helper(); }
"""
            + TABLE
            + "}\n"
        )
        other = """
namespace GroundzeroAutomation {
namespace {
QJsonObject helper() { return {{"stolen", 1}}; }
}
}
"""
        self.assertEqual(keys({"automation_a.cpp": other, "automation_b.cpp": handler}), set())


class ReceiverTest(unittest.TestCase):
    def test_library_receiver_does_not_borrow_a_worker_method(self) -> None:
        """`rows.append(...)` on a QJsonArray runs QJsonArray::append, not the inspector's own
        append method of the same file."""
        handler = (
            """
namespace GroundzeroAutomation {
namespace {
struct Inspector {
  QJsonArray runs;
  void append(int run) { runs.append(QJsonObject{{"glyph_ids", run}}); }
};
}
QJsonValue runDemo(Context&, const QJsonObject&) {
  QJsonArray rows;
  rows.append(1);
  return QJsonObject{{"rows", rows}};
}
"""
            + TABLE
            + "}\n"
        )
        self.assertEqual(keys({"automation_a.cpp": handler}), {"rows"})

    def test_virtual_call_runs_the_subclass_override(self) -> None:
        base = """
namespace GroundzeroAutomation {
class DocumentStage final : public Stage {
public:
  QJsonArray layerMap() override { return {QJsonObject{{"layer_id", 1}}}; }
};
}
"""
        handler = (
            """
namespace GroundzeroAutomation {
QJsonValue describe(Stage& stage) { return QJsonObject{{"layer_map", stage.layerMap()}}; }
QJsonValue runDemo(Context&, const QJsonObject&) { return describe(current()); }
"""
            + TABLE
            + "}\n"
        )
        found = keys({"automation_a.cpp": base, "automation_b.cpp": handler})
        self.assertEqual(found, {"layer_map", "layer_id"})


class ConditionTest(unittest.TestCase):
    def test_call_inside_a_condition_is_not_a_definition(self) -> None:
        """`if (list.front().node >= 0) {` once made `front` prove a field (M36); a library
        call proves nothing and the field is reported."""
        other = """
namespace GroundzeroAutomation {
void scan(const Rows& list, QJsonObject& out) {
  if (list.front().node >= 0) {
    out.insert("column_id", 1);
  }
}
}
"""
        handler = (
            """
namespace GroundzeroAutomation {
QJsonValue runDemo(Context&, const QJsonObject&) {
  QJsonObject result{{"count", rows.front()}};
  return result;
}
"""
            + TABLE
            + "}\n"
        )
        self.assertEqual(keys({"automation_a.cpp": other, "automation_b.cpp": handler}), {"count"})

    def test_a_field_written_only_under_a_condition_is_not_proven(self) -> None:
        handler = (
            """
namespace GroundzeroAutomation {
QJsonValue runDemo(Context&, const QJsonObject& params) {
  QJsonObject result{{"status", "ok"}};
  if (params.contains("detail")) result.insert("detail", 1);
  return result;
}
"""
            + TABLE
            + "}\n"
        )
        self.assertEqual(keys({"automation_a.cpp": handler}), {"status"})


class ReadTest(unittest.TestCase):
    SCHEMA = {"type": "object", "required": ["status", "detail"], "properties": {}}
    HANDLER = (
        """
namespace GroundzeroAutomation {
QJsonValue runDemo(Context&, const QJsonObject&) { return QJsonObject{{"status", "ok"}}; }
"""
        + TABLE
        + "}\n"
    )

    def problems(self, entry: dict) -> list[str]:
        source = required.tree({Path("automation_a.cpp"): self.HANDLER})
        return required.problems({"demo.tool": self.SCHEMA}, {"demo.tool": entry}, source)

    def test_unproven_field_is_a_problem_until_read(self) -> None:
        self.assertEqual(len(self.problems({"read": []})), 1)
        self.assertEqual(self.problems({"read": ["detail"]}), [])

    def test_a_field_under_carried_is_no_longer_accepted(self) -> None:
        self.assertEqual(len(self.problems({"read": [], "carried": {"detail": "if_block"}})), 1)


class RegistrationsTest(unittest.TestCase):
    TABLED = (
        "namespace GroundzeroAutomation {\n"
        'QJsonValue runDemo(Context& c) { return QJsonObject{{"a", 1}, {"b", 2}}; }\n'
        + TABLE
        + "}\n"
    )
    DISPATCHED = (
        "namespace GroundzeroAutomation {\n"
        'QJsonValue dispatched(Context& c) { return QJsonObject{{"a", 1}}; }\n'
        "QJsonValue route(Context& context, const QString& method) {\n"
        '  if (method == "demo.tool") return dispatched(context);\n'
        "  return {};\n"
        "}\n"
        "}\n"
    )

    def test_a_tool_registered_twice_proves_only_what_both_write(self) -> None:
        """A table entry and a dispatcher branch for one tool: a field only the table's handler
        writes is not proven, in either file order (the Linux and macOS orders differed)."""
        first = keys({"automation_a.cpp": self.TABLED, "automation_b.cpp": self.DISPATCHED})
        second = keys({"automation_a.cpp": self.DISPATCHED, "automation_b.cpp": self.TABLED})
        self.assertEqual(first, {"a"})
        self.assertEqual(second, {"a"})


DISPATCH = """
namespace GroundzeroAutomation {
QJsonValue execute(Context& context, const QString& method, const QJsonObject& params) {
  if (method == "demo.tool") {
    start(context, params);
    return QJsonObject();
  }
  throw Error("method_not_found", "none");
}
}
"""


def starter(lambda_: str, before: str = "") -> str:
    """A function that starts a deferred write whose plan keeps `lambda_` as its result."""
    return f"""
namespace GroundzeroAutomation {{
QJsonObject buildReport(const Plan& plan) {{ return {{{{"published", true}}, {{"files", 1}}}}; }}
QJsonObject place(const QString& stored) {{ return {{{{"root", stored}}}}; }}
void start(Context& context, const QJsonObject& params) {{
  {before}
  DeferredPublication::Plan deferred;
  deferred.result = {lambda_};
  context.deferred = std::make_unique<DeferredPublication>(context, std::move(deferred));
}}
}}
"""


COPIED = """[&context, report = buildReport(plan)](const QString& stored) {
    QJsonObject result = report;
    result.insert("location", place(stored));
    return QJsonValue(result);
  }"""


class DeferredWriteTest(unittest.TestCase):
    """A write finished off the application thread answers with its plan's result lambda."""

    SCHEMA = {
        "type": "object",
        "required": ["published", "files", "location"],
        "properties": {
            "published": {"const": True},
            "files": {"type": "integer"},
            "location": {
                "type": "object",
                "required": ["root"],
                "properties": {"root": {"type": "string"}},
            },
        },
    }

    def deferred_keys(self, lambda_: str, before: str = "") -> set[str]:
        return keys({"automation_a.cpp": DISPATCH, "automation_b.cpp": starter(lambda_, before)})

    def problems(self, lambda_: str) -> list[str]:
        texts = {
            Path("automation_a.cpp"): DISPATCH,
            Path("automation_b.cpp"): starter(lambda_),
        }
        source = required.tree(texts)
        return required.problems({"demo.tool": self.SCHEMA}, {"demo.tool": {"read": []}}, source)

    def test_the_keys_of_a_captured_report_and_an_inserted_one_are_proven(self) -> None:
        """The lambda copies its captured report and adds `location`: both are written on every
        success path, the branch itself returns an empty object (W8-52)."""
        self.assertEqual(self.deferred_keys(COPIED), {"published", "files", "location"})

    def test_the_handler_is_the_function_that_starts_the_write(self) -> None:
        texts = {Path("automation_a.cpp"): DISPATCH, Path("automation_b.cpp"): starter(COPIED)}
        found = required.proven(required.tree(texts))
        self.assertEqual(found["demo.tool"][0], "start")

    def test_a_key_the_starting_function_writes_outside_the_lambda_is_not_proven(self) -> None:
        before = 'QJsonObject noise{{"noise", 1}};'
        self.assertEqual(self.deferred_keys(COPIED, before), {"published", "files", "location"})

    def test_a_captured_report_the_lambda_does_not_return_is_not_proven(self) -> None:
        lambda_ = """[report = buildReport(plan)](const QString& stored) {
    return QJsonValue(place(stored));
  }"""
        self.assertEqual(self.deferred_keys(lambda_), {"root"})

    def test_a_key_inserted_under_a_condition_is_not_proven(self) -> None:
        lambda_ = """[report = buildReport(plan)](const QString& stored) {
    QJsonObject result = report;
    if (stored.isEmpty()) result.insert("location", place(stored));
    return QJsonValue(result);
  }"""
        self.assertEqual(self.deferred_keys(lambda_), {"published", "files"})

    def test_a_start_without_a_result_lambda_proves_nothing(self) -> None:
        texts = {Path("automation_a.cpp"): DISPATCH, Path("automation_b.cpp"): starter("nullptr")}
        found = required.proven(required.tree(texts))
        self.assertEqual(found["demo.tool"][1], set())

    def test_a_field_of_the_returned_location_is_proven_by_its_builder(self) -> None:
        self.assertEqual(self.problems(COPIED), [])

    def test_a_location_written_under_a_condition_is_still_a_problem(self) -> None:
        lambda_ = """[report = buildReport(plan)](const QString& stored) {
    QJsonObject result = report;
    if (stored.isEmpty()) result.insert("location", place(stored));
    return QJsonValue(result);
  }"""
        found = self.problems(lambda_)
        self.assertEqual(len(found), 1)
        self.assertIn("location is required", found[0])


class IndexTest(unittest.TestCase):
    def test_definitions_keep_their_namespace_and_class(self) -> None:
        code = masked(
            """
#include "x.h"
namespace GroundzeroAutomation {
namespace {
struct Row final {
  QJsonObject json() const { return {{"a", "}"}}; }
};
}  // namespace
Result::Result(Document& d) : m_document(d), m_rows{1, 2} { check(); }
static int count(const QString& text = {}) { return text.size(); }
}
"""
        )
        index = SourceIndex([code])
        found = {item.name: item for item in index.definitions}
        self.assertEqual(set(found), {"json", "Result", "count"})
        self.assertEqual(found["json"].owner, ("Row",))
        self.assertTrue(found["json"].internal)
        self.assertEqual(found["Result"].owner, ("Result",))
        self.assertFalse(found["Result"].internal)
        self.assertTrue(found["count"].internal)
        self.assertEqual(code[found["Result"].start : found["Result"].end].strip(), "check();")


if __name__ == "__main__":
    unittest.main()
