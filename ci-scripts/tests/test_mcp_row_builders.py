"""Prove the schema check follows a field of a row to the function that builds the row.

Each case builds a few small sources the way the worker's files are laid out, gives the tool a
schema that requires a field inside a row or a nested object, and asks which of the fields the
check proves. The first group are the fields a builder writes on every path; the others are the
ways a proof could be false: a field written under a condition, on one of two returns, by a
same-named function of another file (W6B-2), after a `remove`, by only one of two choices, or
by code the walk cannot follow.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_schema_required as required
from mcp_schema_rows import required_paths

TABLE = 'const Handlers handlers{{"demo.tool", runDemo}};\n'


def around(body: str) -> str:
    """Wrap functions in the worker's namespace with the demo.tool handler table."""
    return f"namespace GroundzeroAutomation {{\n{body}\n{TABLE}}}\n"


def rows(*fields: str) -> dict[str, Any]:
    """A schema requiring fields in each row of the array `items` under the object."""
    return {
        "type": "object",
        "properties": {
            "items": {"type": "array", "items": {"type": "object", "required": list(fields)}}
        },
    }


def nested_keys(files: dict[str, str], schema: dict[str, Any]) -> set[str]:
    """The required fields of demo.tool that the walk to its row builders proves.

    The walk is asked directly, so a field the handler also writes by name (a plain call's
    keys count for the handler) does not hide whether the builders write it.
    """
    texts = {Path(name): text for name, text in sorted(files.items())}
    source = required.tree(texts)
    found = required.proven(source)["demo.tool"]
    assert source.walk is not None
    return {
        key
        for key, paths in required_paths(schema).items()
        if source.walk.proves(found[2], key, paths)
    }


HANDLER = """
QJsonValue runDemo(Context&, const QJsonObject& params) {
  QJsonArray items;
  for (const auto& item : sources(params)) items.append(rowOf(item));
  return QJsonObject{{"items", items}};
}
"""


class RowBuilderTest(unittest.TestCase):
    def test_fields_a_builder_writes_on_every_path_are_proven(self) -> None:
        """The handler appends the builder's rows from a loop; the builder's initializer, and
        what it inserts outside a condition, are on every row."""
        builder = """
QJsonObject rowOf(const Item& item) {
  QJsonObject row{{"name", item.name()}, {"kind", item.folder() ? "folder" : "file"}};
  row.insert("size", item.size());
  return row;
}
"""
        schema = rows("name", "kind", "size")
        self.assertEqual(
            nested_keys({"automation_a.cpp": around(HANDLER + builder)}, schema),
            {"name", "kind", "size"},
        )

    def test_a_field_inserted_under_a_condition_is_not_proven(self) -> None:
        builder = """
QJsonObject rowOf(const Item& item) {
  QJsonObject row{{"name", item.name()}};
  if (item.sized()) row.insert("size", item.size());
  if (item.hidden()) {
    row.insert("hidden", true);
  }
  return row;
}
"""
        schema = rows("name", "size", "hidden")
        self.assertEqual(
            nested_keys({"automation_a.cpp": around(HANDLER + builder)}, schema), {"name"}
        )

    def test_a_field_missing_from_an_early_return_is_not_proven(self) -> None:
        """A function that returns early with another object proves only what both carry; the
        final return alone proved `size` before (the old rule took the plain write)."""
        builder = """
QJsonObject rowOf(const Item& item) {
  if (item.folder()) return {{"name", item.name()}};
  QJsonObject row{{"name", item.name()}};
  row.insert("size", item.size());
  return row;
}
"""
        schema = rows("name", "size")
        self.assertEqual(
            nested_keys({"automation_a.cpp": around(HANDLER + builder)}, schema), {"name"}
        )

    def test_an_early_return_after_the_insert_keeps_it(self) -> None:
        builder = """
QJsonObject rowOf(const Item& item) {
  QJsonObject row{{"name", item.name()}};
  row.insert("size", item.size());
  if (item.folder()) return row;
  row.insert("digest", item.digest());
  return row;
}
"""
        schema = rows("name", "size", "digest")
        self.assertEqual(
            nested_keys({"automation_a.cpp": around(HANDLER + builder)}, schema), {"name", "size"}
        )

    def test_a_key_removed_from_the_variable_is_not_proven(self) -> None:
        handler = """
QJsonValue runDemo(Context&, const QJsonObject& params) {
  QJsonObject target = rowOf(params);
  target.remove("token");
  return QJsonObject{{"to", target}};
}
QJsonObject rowOf(const QJsonObject& params) {
  return {{"object_id", 1}, {"token", 2}};
}
"""
        schema = {
            "type": "object",
            "properties": {"to": {"type": "object", "required": ["object_id", "token"]}},
        }
        self.assertEqual(nested_keys({"automation_a.cpp": around(handler)}, schema), {"object_id"})

    def test_a_row_of_a_helper_array_is_not_followed(self) -> None:
        """An array a helper fills through a reference proves nothing: the walk cannot tell
        what the helper appends."""
        handler = """
QJsonValue runDemo(Context&, const QJsonObject& params) {
  QJsonArray items;
  fill(items, params);
  return QJsonObject{{"items", items}};
}
"""
        schema = rows("name")
        self.assertEqual(nested_keys({"automation_a.cpp": around(handler)}, schema), set())

    def test_a_property_written_in_two_shapes_has_no_row_shape(self) -> None:
        """One site gives the property as a call (rows still to be found), the other as an
        array already filled with rows that lack the field; the walk follows neither."""
        handler = """
QJsonArray rowsOf() {
  QJsonArray out;
  out.append(QJsonObject{{"name", 1}});
  return out;
}
QJsonValue runDemo(Context&, const QJsonObject& params) {
  QJsonArray rows;
  rows.append(QJsonObject{{"id", 1}});
  QJsonObject result;
  if (params.isEmpty()) result.insert("items", rowsOf());
  else result.insert("items", rows);
  return result;
}
"""
        self.assertEqual(nested_keys({"automation_a.cpp": around(handler)}, rows("name")), set())

    def test_one_row_without_the_field_defeats_it(self) -> None:
        handler = """
QJsonValue runDemo(Context&, const QJsonObject& params) {
  QJsonArray items;
  for (const auto& item : sources(params)) items.append(rowOf(item));
  items.append(QJsonObject{{"label", "total"}});
  return QJsonObject{{"items", items}};
}
QJsonObject rowOf(const Item& item) { return {{"name", item.name()}, {"label", "x"}}; }
"""
        schema = rows("name", "label")
        self.assertEqual(nested_keys({"automation_a.cpp": around(handler)}, schema), {"label"})


class VariableTest(unittest.TestCase):
    """A variable is what it was declared with only while nothing else can change it."""

    SCHEMA = {
        "type": "object",
        "properties": {"to": {"type": "object", "required": ["object_id", "token"]}},
    }
    BUILDER = 'QJsonObject rowOf() { return {{"object_id", 1}, {"token", 2}}; }\n'

    def keys(self, body: str) -> set[str]:
        handler = (
            "QJsonValue runDemo(Context&, const QJsonObject& params) {\n"
            + body
            + '\n  return QJsonObject{{"to", target}};\n}\n'
            + self.BUILDER
        )
        return nested_keys({"automation_a.cpp": around(handler)}, self.SCHEMA)

    def test_an_untouched_variable_has_its_builders_keys(self) -> None:
        self.assertEqual(self.keys("  QJsonObject target = rowOf();"), {"object_id", "token"})

    def test_a_variable_assigned_again_is_not_followed(self) -> None:
        body = "  QJsonObject target = rowOf();\n  if (params.isEmpty()) target = QJsonObject();"
        self.assertEqual(self.keys(body), set())

    def test_a_variable_handed_to_a_function_is_not_followed(self) -> None:
        body = "  QJsonObject target = rowOf();\n  scrub(target);"
        self.assertEqual(self.keys(body), set())

    def test_a_variable_read_by_a_member_call_is_followed(self) -> None:
        body = '  QJsonObject target = rowOf();\n  const bool has = target.contains("token");'
        self.assertEqual(self.keys(body), {"object_id", "token"})

    def test_a_key_removed_by_a_computed_name_is_not_followed(self) -> None:
        body = "  QJsonObject target = rowOf();\n  target.remove(dropped(params));"
        self.assertEqual(self.keys(body), set())

    def test_a_variable_captured_by_a_lambda_is_not_followed(self) -> None:
        body = "  QJsonObject target = rowOf();\n  auto strip = [&target] { target = {}; };"
        self.assertEqual(self.keys(body), set())


class AssignedVariableTest(unittest.TestCase):
    SCHEMA = {
        "type": "object",
        "properties": {"source": {"type": "object", "required": ["status", "name"]}},
    }

    def keys(self, assignments: str) -> set[str]:
        handler = (
            "QJsonValue runDemo(Context&, const QJsonObject& params) {\n"
            "  QJsonValue source;\n"
            + assignments
            + '\n  return QJsonObject{{"source", source}};\n}\n'
            'QJsonObject fullRow() { return {{"status", 1}, {"name", 2}}; }\n'
            'QJsonObject statusRow() { return {{"status", 1}}; }\n'
        )
        return nested_keys({"automation_a.cpp": around(handler)}, self.SCHEMA)

    def test_a_variable_that_is_null_or_a_row_has_the_rows_keys(self) -> None:
        self.assertEqual(
            self.keys("  if (params.isEmpty()) source = fullRow();"), {"status", "name"}
        )

    def test_every_assignment_must_carry_the_field(self) -> None:
        body = "  if (params.isEmpty()) source = fullRow(); else source = statusRow();"
        self.assertEqual(self.keys(body), {"status"})

    def test_an_assignment_the_walk_cannot_follow_is_not_proven(self) -> None:
        body = "  if (params.isEmpty()) source = fullRow(); else source = library().row();"
        self.assertEqual(self.keys(body), set())


class ArrayReturnTest(unittest.TestCase):
    def test_rows_a_function_returns_are_the_ones_it_appends_to_that_array(self) -> None:
        handler = """
QJsonValue runDemo(Context&, const QJsonObject& params) {
  return QJsonObject{{"items", itemsOf(params)}};
}
QJsonArray itemsOf(const QJsonObject& params) {
  QJsonArray out;
  for (const auto& item : sources(params)) out.append(rowOf(item));
  return out;
}
QJsonObject rowOf(const Item& item) { return {{"name", item.name()}}; }
"""
        self.assertEqual(
            nested_keys({"automation_a.cpp": around(handler)}, rows("name", "size")), {"name"}
        )

    def test_an_array_a_function_returns_by_another_route_proves_nothing(self) -> None:
        """The function appends to one array and returns another: the rows it returns are not
        the rows the walk can see."""
        handler = """
QJsonValue runDemo(Context&, const QJsonObject& params) {
  return QJsonObject{{"items", itemsOf(params)}};
}
QJsonArray itemsOf(const QJsonObject& params) {
  QJsonArray unused;
  unused.append(rowOf(1));
  return QJsonArray::fromVariantList(rowsFrom(params));
}
QJsonObject rowOf(int item) { return {{"name", item}}; }
"""
        self.assertEqual(nested_keys({"automation_a.cpp": around(handler)}, rows("name")), set())


class MemberTest(unittest.TestCase):
    def test_an_array_declared_from_a_call_holds_the_rows_that_call_returns(self) -> None:
        handler = """
QJsonValue runDemo(Context&, const QJsonObject& params) {
  const QJsonArray items = itemsOf(params);
  return QJsonObject{{"items", items}};
}
QJsonArray itemsOf(const QJsonObject& params) {
  QJsonArray out;
  out.append(QJsonObject{{"name", 1}});
  return out;
}
"""
        schema = rows("name", "size")
        self.assertEqual(nested_keys({"automation_a.cpp": around(handler)}, schema), {"name"})

    def test_a_member_array_holds_what_the_reachable_code_appends(self) -> None:
        handler = """
struct Outcome { QJsonArray moved; };
void retarget(Outcome& outcome) {
  outcome.moved.append(QJsonObject{{"name", 1}, {"size", 2}});
}
QJsonValue runDemo(Context&, const QJsonObject& params) {
  Outcome outcome;
  retarget(outcome);
  return QJsonObject{{"items", outcome.moved}};
}
"""
        schema = rows("name", "size")
        self.assertEqual(
            nested_keys({"automation_a.cpp": around(handler)}, schema), {"name", "size"}
        )

    def test_a_member_array_passed_to_another_function_is_not_followed(self) -> None:
        handler = """
struct Outcome { QJsonArray moved; };
void retarget(Outcome& outcome) {
  outcome.moved.append(QJsonObject{{"name", 1}});
  addMore(outcome.moved);
}
QJsonValue runDemo(Context&, const QJsonObject& params) {
  Outcome outcome;
  retarget(outcome);
  return QJsonObject{{"items", outcome.moved}};
}
"""
        self.assertEqual(nested_keys({"automation_a.cpp": around(handler)}, rows("name")), set())

    def test_a_member_object_has_what_every_assignment_to_it_writes(self) -> None:
        handler = """
struct Plan { QJsonObject json; };
void finish(Plan& plan) { plan.json = QJsonObject{{"id", 1}, {"size", 2}}; }
void other(Plan& plan) { plan.json = QJsonObject{{"id", 1}}; }
QJsonValue runDemo(Context&, const QJsonObject& params) {
  Plan plan;
  if (params.isEmpty()) finish(plan); else other(plan);
  return QJsonObject{{"plan", plan.json}};
}
"""
        schema = {
            "type": "object",
            "properties": {"plan": {"type": "object", "required": ["id", "size"]}},
        }
        self.assertEqual(nested_keys({"automation_a.cpp": around(handler)}, schema), {"id"})

    def test_a_member_passed_to_a_function_that_reads_it_is_followed(self) -> None:
        handler = """
struct Plan { QJsonObject json; };
QString digestOf(const QString& kind, const QJsonObject& value);
void finish(Plan& plan) { plan.json = QJsonObject{{"id", 1}}; }
QJsonValue runDemo(Context&, const QJsonObject& params) {
  Plan plan;
  finish(plan);
  return QJsonObject{{"plan", plan.json}, {"digest", digestOf("plan", plan.json)}};
}
QString digestOf(const QString& kind, const QJsonObject& value) { return kind; }
"""
        schema = {
            "type": "object",
            "properties": {"plan": {"type": "object", "required": ["id"]}},
        }
        self.assertEqual(nested_keys({"automation_a.cpp": around(handler)}, schema), {"id"})

    def test_a_member_passed_by_reference_to_another_function_is_not_followed(self) -> None:
        handler = """
struct Plan { QJsonObject json; };
void finish(Plan& plan) { plan.json = QJsonObject{{"id", 1}}; }
void scrub(QJsonObject& value) { value.remove("id"); }
QJsonValue runDemo(Context&, const QJsonObject& params) {
  Plan plan;
  finish(plan);
  scrub(plan.json);
  return QJsonObject{{"plan", plan.json}};
}
"""
        schema = {
            "type": "object",
            "properties": {"plan": {"type": "object", "required": ["id"]}},
        }
        self.assertEqual(nested_keys({"automation_a.cpp": around(handler)}, schema), set())

    def test_a_function_that_returns_itself_does_not_loop(self) -> None:
        handler = """
QJsonValue runDemo(Context&, const QJsonObject& params) {
  return QJsonObject{{"items", again(params)}};
}
QJsonArray again(const QJsonObject& params) { return again(params); }
"""
        self.assertEqual(nested_keys({"automation_a.cpp": around(handler)}, rows("name")), set())


class WrapperTest(unittest.TestCase):
    SCHEMA = {
        "type": "object",
        "properties": {"view": {"type": "object", "required": ["kind", "color"]}},
    }

    def keys(self, builder: str) -> set[str]:
        handler = (
            "QJsonValue runDemo(Context&, const QJsonObject& params) {\n"
            '  return QJsonObject{{"view", params.isEmpty() ? QJsonValue() '
            ": QJsonValue(viewOf(params))}};\n}\n" + builder
        )
        return nested_keys({"automation_a.cpp": around(handler)}, self.SCHEMA)

    def test_a_value_wrapped_in_a_json_value_has_its_builders_keys(self) -> None:
        builder = 'QJsonObject viewOf(const QJsonObject&) { return {{"kind", 1}, {"color", 2}}; }'
        self.assertEqual(self.keys(builder), {"kind", "color"})

    def test_a_wrapped_value_still_needs_every_return_to_carry_the_field(self) -> None:
        builder = """
QJsonObject viewOf(const QJsonObject& params) {
  if (params.contains("x")) return {{"kind", 1}};
  return {{"kind", 1}, {"color", 2}};
}
"""
        self.assertEqual(self.keys(builder), {"kind"})


class ResolutionTest(unittest.TestCase):
    """The row builder is the function the compiler would run (W6B-2, M36, M40)."""

    BUILDER = """
QJsonObject rowOf(const Item& item) { return {{"name", item.name()}}; }
"""

    def test_a_same_named_builder_of_another_file_proves_nothing(self) -> None:
        other = """
namespace GroundzeroAutomation {
QJsonObject rowOf(const Item& item) { return {{"name", 1}, {"size", 2}}; }
}
"""
        files = {
            "automation_a.cpp": other,
            "automation_b.cpp": around(HANDLER + "namespace {" + self.BUILDER + "}"),
        }
        schema = rows("name", "size")
        self.assertEqual(nested_keys(files, schema), {"name"})

    def test_a_builder_in_another_files_anonymous_namespace_is_not_visible(self) -> None:
        other = """
namespace GroundzeroAutomation {
namespace {
QJsonObject rowOf(const Item& item) { return {{"name", 1}}; }
}
}
"""
        files = {"automation_a.cpp": other, "automation_b.cpp": around(HANDLER)}
        self.assertEqual(nested_keys(files, rows("name")), set())

    def test_a_call_inside_a_condition_is_not_a_builder(self) -> None:
        """`if (items.front().ready()) {` once looked like the definition of `front` (M36)."""
        other = """
namespace GroundzeroAutomation {
void scan(const Rows& list, QJsonObject& out) {
  if (list.front().node >= 0) {
    out.insert("name", 1);
  }
}
}
"""
        handler = """
QJsonValue runDemo(Context&, const QJsonObject&) {
  QJsonArray items;
  items.append(rows.front());
  return QJsonObject{{"items", items}};
}
"""
        files = {"automation_a.cpp": other, "automation_b.cpp": around(handler)}
        self.assertEqual(nested_keys(files, rows("name")), set())

    def test_a_receiver_class_picks_its_own_method(self) -> None:
        report = """
namespace GroundzeroAutomation {
QJsonObject BakeReport::toJson() const { return {{"sampled_range", 1}}; }
QJsonObject Report::toJson() const { return {{"profile", name}}; }
}
"""
        handler = """
QJsonValue runDemo(Context&, const QJsonObject&) {
  const Report report = makeReport();
  QJsonArray items;
  items.append(report.toJson());
  return QJsonObject{{"items", items}};
}
"""
        files = {"automation_a.cpp": report, "automation_b.cpp": around(handler)}
        self.assertEqual(nested_keys(files, rows("profile", "sampled_range")), {"profile"})


class ChoiceTest(unittest.TestCase):
    CHOICE = """
QJsonValue runDemo(Context&, const QJsonObject& params) {
  auto result = params.isEmpty() ? summary() : detail();
  return result;
}
QJsonObject summary() { return {{"id", 1}, {"format", "meta"}}; }
"""

    def test_a_conditional_value_has_what_both_choices_write(self) -> None:
        detail = 'QJsonObject detail() { return {{"id", 1}, {"format", "raster"}, {"width", 2}}; }'
        texts = {Path("automation_a.cpp"): around(self.CHOICE + detail)}
        keys = required.proven(required.tree(texts))["demo.tool"][1]
        self.assertEqual(keys, {"id", "format"})

    def test_a_field_of_one_choice_alone_is_not_proven(self) -> None:
        detail = 'QJsonObject detail() { return {{"id", 1}, {"width", 2}}; }'
        texts = {Path("automation_a.cpp"): around(self.CHOICE + detail)}
        keys = required.proven(required.tree(texts))["demo.tool"][1]
        self.assertEqual(keys, {"id"})

    def test_a_choice_of_an_unknown_call_proves_nothing(self) -> None:
        handler = """
QJsonValue runDemo(Context&, const QJsonObject& params) {
  auto result = params.isEmpty() ? summary() : library().detail();
  return result;
}
QJsonObject summary() { return {{"id", 1}}; }
"""
        texts = {Path("automation_a.cpp"): around(handler)}
        keys = required.proven(required.tree(texts))["demo.tool"][1]
        self.assertEqual(keys, set())


class NothingTest(unittest.TestCase):
    def test_a_property_written_only_as_null_is_not_vacuous(self) -> None:
        """`graph_delta` is null in the handler and filled in afterwards by the dispatcher:
        a row field below it proves nothing from the handler's null."""
        handler = """
QJsonValue runDemo(Context&, const QJsonObject&) {
  QJsonObject result{{"count", 1}};
  result.insert("graph_delta", QJsonValue());
  return result;
}
"""
        schema = {
            "type": "object",
            "properties": {
                "graph_delta": {
                    "oneOf": [
                        {"type": "null"},
                        {"type": "object", "required": ["entries"]},
                    ]
                }
            },
        }
        self.assertEqual(nested_keys({"automation_a.cpp": around(handler)}, schema), set())

    def test_a_null_return_does_not_hide_the_object_of_the_other_return(self) -> None:
        handler = """
QJsonValue runDemo(Context&, const QJsonObject& params) {
  return QJsonObject{{"drawing_id", idOf(params)}};
}
QJsonValue idOf(const QJsonObject& params) {
  if (params.isEmpty()) return QJsonValue();
  return QJsonObject{{"number", 1}, {"suffix", ""}};
}
"""
        schema = {
            "type": "object",
            "properties": {
                "drawing_id": {
                    "oneOf": [
                        {"type": "null"},
                        {"type": "object", "required": ["number", "suffix"]},
                    ]
                }
            },
        }
        self.assertEqual(
            nested_keys({"automation_a.cpp": around(handler)}, schema), {"number", "suffix"}
        )

    def test_an_array_that_is_always_empty_has_no_row_to_lack_a_field(self) -> None:
        handler = """
QJsonValue runDemo(Context&, const QJsonObject&) {
  return QJsonObject{{"items", QJsonArray()}};
}
"""
        self.assertEqual(nested_keys({"automation_a.cpp": around(handler)}, rows("name")), {"name"})

    def test_an_empty_array_another_file_also_fills_is_not_vacuous(self) -> None:
        handler = """
QJsonValue runDemo(Context&, const QJsonObject&) {
  return QJsonObject{{"items", QJsonArray()}};
}
"""
        other = """
namespace GroundzeroAutomation {
void attach(QJsonObject& result) { result.insert("items", QJsonArray{QJsonObject{{"label", 1}}}); }
}
"""
        files = {"automation_a.cpp": around(handler), "automation_b.cpp": other}
        self.assertEqual(nested_keys(files, rows("name")), set())


class PathTest(unittest.TestCase):
    def test_paths_name_the_properties_arrays_and_alternatives_above_a_field(self) -> None:
        schema = {
            "type": "object",
            "required": ["id"],
            "properties": {
                "rows": {"type": "array", "items": {"type": "object", "required": ["name"]}},
                "view": {
                    "oneOf": [
                        {"type": "null"},
                        {"type": "object", "required": ["name"]},
                    ]
                },
            },
        }
        paths = required_paths(schema)
        self.assertEqual(paths["id"], [()])
        self.assertEqual(sorted(paths["name"]), [("rows", "[]"), ("view", "|")])


if __name__ == "__main__":
    unittest.main()
