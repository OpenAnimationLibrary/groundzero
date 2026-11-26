"""Notes, annotation columns and cell marks (scene-structure N1, w6-structure SA-14 to
SA-16): sticky notes the worker writes itself, notes that stay with their column, annotation
text that holds across rows, cell marks, and what a saved package gives back."""

from __future__ import annotations

import shutil
from typing import TYPE_CHECKING, Any

from mcp_animation_cases import _pixels_match, _render
from mcp_audio_cases import _assert_mix, _mixdown, _place
from mcp_audio_cases import _column as _sound_column
from mcp_audio_cases import _import as _import_sound
from mcp_audio_cases import _inspect as _inspect_sound
from mcp_audio_model import Clip, Column, offline_mix, tone, wav_file
from mcp_case import acceptance_case
from mcp_import_cases import plan
from mcp_import_job_cases import adopt, imported, save
from mcp_scene_access_cases import discard, kept_base_package, open_scene
from mcp_studio_palette_cases import call

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

ONE = {"number": 1, "suffix": ""}


def _scene(case: NativeAcceptance, columns: int = 3) -> tuple[str, list[str]]:
    document = case.create("Notes")
    level = case.mutate("level.create", document, name="Ink", format="vector")["level_id"]
    case.mutate("drawing.create", document, level_id=level, drawing_id=ONE, format="vector")
    ids = [
        case.mutate("column.create", document, name=f"C{index}")["column_id"]
        for index in range(columns)
    ]
    case.mutate(
        "column.expose",
        document,
        column_id=ids[0],
        level_id=level,
        drawing_id=ONE,
        start_frame=0,
        length=2,
    )
    return document, ids


def _plain(text: str) -> dict[str, Any]:
    return {"kind": "plain", "text": text}


def _note(
    case: NativeAcceptance, document: str, row: int, index: int, text: str, color: int = 0
) -> dict[str, Any]:
    return case.mutate(
        "note.create",
        document,
        anchor={"row": row, "column": {"kind": "position", "index": index}},
        color_index=color,
        content=_plain(text),
    )["note"]


def _notes(case: NativeAcceptance, document: str) -> list[dict[str, Any]]:
    result = case.success(
        "note.list", {"document_id": document, "expected_revision": case.revisions[document]}
    )
    return result["notes"]


def _shape(note: dict[str, Any]) -> dict[str, Any]:
    """A note without its handle, which a reopened document issues anew."""
    return {key: value for key, value in note.items() if key not in ("note_id", "anchor")} | {
        "row": note["anchor"]["row"],
        "position": note["anchor"]["column_position"],
        "offset": note["anchor"]["offset"],
    }


def _reopen(case: NativeAcceptance, document: str, name: str) -> str:
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / name))
    return case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]


def _refused(case: NativeAcceptance, method: str, document: str, code: str, **params: Any) -> dict:
    before = case.revisions[document]
    error = case.handler_failure(method, case.write_params(document, params), code)
    case.assertEqual(case.revisions[document], before)
    return error


@acceptance_case(shared_worker=True)
def notes_lifecycle_reopen(case: NativeAcceptance) -> None:
    document, _ = _scene(case)
    hostile = '<b>bold</b> & <img src="file:///etc/hosts">'
    first = _note(case, document, 1, 0, hostile, color=2)
    case.assertEqual(first["plain_text"], hostile)
    rich = case.mutate(
        "note.create",
        document,
        anchor={"row": 4, "column": {"kind": "position", "index": 2}, "offset": {"x": 9, "y": 7}},
        color_index=5,
        content={
            "kind": "rich",
            "runs": [
                {"text": "Big ", "bold": True, "point_size": 18},
                {"text": "red\nline", "italic": True, "color": {"r": 255, "g": 0, "b": 0}},
            ],
        },
    )["note"]
    case.assertEqual([run["text"] for run in rich["rich"]], ["Big ", "red\nline"])
    case.assertEqual(rich["anchor"]["offset"], {"x": 9.0, "y": 7.0})
    updated = case.mutate("note.update", document, note_id=first["note_id"], color_index=4)["note"]
    case.assertEqual(updated["color_index"], 4)
    unchanged = case.revisions[document]
    case.mutate("note.update", document, note_id=first["note_id"], color_index=4)
    case.assertEqual(case.revisions[document], unchanged)
    before = [_shape(note) for note in _notes(case, document)]
    reopened = _reopen(case, document, "notes_reopen")
    after = [_shape(note) for note in _notes(case, reopened)]
    case.assertEqual(after, before)
    case.assertEqual(
        case.success(
            "note.list", {"document_id": reopened, "expected_revision": case.revisions[reopened]}
        )["note_colors"][0],
        {"r": 255, "g": 235, "b": 140},
    )


@acceptance_case(shared_worker=True)
def stale_note_id(case: NativeAcceptance) -> None:
    document, _ = _scene(case)
    first = _note(case, document, 0, 0, "one")
    second = _note(case, document, 1, 0, "two")
    case.mutate("note.delete", document, note_id=first["note_id"])
    _refused(case, "note.delete", document, "invalid_handle", note_id=first["note_id"])
    _refused(
        case, "note.update", document, "invalid_handle", note_id=first["note_id"], color_index=1
    )
    left = _notes(case, document)
    case.assertEqual([note["note_id"] for note in left], [second["note_id"]])
    error = case.handler_failure(
        "note.list", {"document_id": document, "expected_revision": "0"}, "stale_revision"
    )
    case.assertEqual(error["details"]["document_id"], document)
    _refused(
        case,
        "note.create",
        document,
        "invalid_params",
        anchor={"row": 0, "column": {"kind": "position", "index": 0}},
        color_index=0,
        content=_plain("bad\u0001control"),
    )


@acceptance_case(shared_worker=True)
def notes_stay_with_their_column(case: NativeAcceptance) -> None:
    document, columns = _scene(case)
    note = case.mutate(
        "note.create",
        document,
        anchor={"row": 0, "column": {"kind": "column", "column_id": columns[1]}},
        color_index=0,
        content=_plain("second"),
    )["note"]
    case.assertEqual(note["anchor"]["column_id"], columns[1])
    case.mutate("column.create", document, name="Front", position=0)
    moved = _notes(case, document)[0]["anchor"]
    case.assertEqual((moved["column_position"], moved["column_id"]), (2, columns[1]))
    result = case.mutate("column.move", document, column_ids=[columns[1]], before_position=0)
    case.assertEqual(result["notes_reanchored"], 1)
    case.assertEqual(_notes(case, document)[0]["anchor"]["column_position"], 0)
    deleted = case.mutate("column.delete", document, column_id=columns[1])
    case.assertEqual(deleted["notes_reanchored"], 1)
    case.assertEqual(len(_notes(case, document)), 1)


@acceptance_case(shared_worker=True)
def annotation_column_held_text(case: NativeAcceptance) -> None:
    document, columns = _scene(case)
    column = case.mutate("column.create", document, name="Dialogue", position=1, kind="annotation")
    case.assertEqual(column["kind"], "annotation")
    kinds = {row["kind"]: row for row in case.success("column.kinds", {})["kinds"]}
    case.assertTrue(kinds["annotation"]["creatable"])
    annotation = column["column_id"]
    case.assertEqual(annotation != columns[0], True)
    _refused(
        case,
        "annotation_column.set_text",
        document,
        "incompatible_column",
        column_id=columns[0],
        runs=[{"start_row": 0, "length": 1, "text": "x"}],
    )
    case.mutate(
        "annotation_column.set_text",
        document,
        column_id=annotation,
        runs=[
            {"start_row": 2, "length": 3, "text": "hello"},
            {"start_row": 5, "length": 1, "text": "bye"},
        ],
    )
    _refused(
        case,
        "annotation_column.set_text",
        document,
        "occupied_cells",
        column_id=annotation,
        runs=[{"start_row": 3, "length": 1, "text": "other"}],
    )
    case.mutate(
        "annotation_column.set_text",
        document,
        column_id=annotation,
        overwrite=True,
        runs=[{"start_row": 5, "length": 1, "text": None}],
    )

    def runs(doc: str) -> list[dict[str, Any]]:
        columns_now = case.success("scene.summary", {"document_id": doc})["columns"]
        found = next(item["column_id"] for item in columns_now if item["name"] == "Dialogue")
        return case.success(
            "column.cells",
            {
                "document_id": doc,
                "column_id": found,
                "start_frame": 0,
                "length": 8,
            },
        )["text_runs"]

    expected = [{"start_row": 2, "end_row": 4, "text": "hello"}]
    case.assertEqual(runs(document), expected)
    reopened = _reopen(case, document, "annotation_reopen")
    case.assertEqual(runs(reopened), expected)
    case.mutate("column.delete", document, column_id=annotation)


@acceptance_case(shared_worker=True)
def cell_marks_survive_reopen(case: NativeAcceptance) -> None:
    document, columns = _scene(case)
    case.mutate(
        "cell_mark.set",
        document,
        column_id=columns[0],
        marks=[{"row": 0, "mark_id": 11}, {"row": 3, "mark_id": 0}],
    )
    _refused(
        case,
        "cell_mark.set",
        document,
        "invalid_params",
        column_id=columns[0],
        marks=[{"row": 1, "mark_id": 1}, {"row": 1, "mark_id": 2}],
    )
    case.mutate(
        "cell_mark.define", document, mark_id=3, name="Café", color={"r": 1, "g": 2, "b": 3}
    )

    def listed(doc: str) -> dict[str, Any]:
        params = {
            "document_id": doc,
            "expected_revision": case.revisions[doc],
            "start_row": 0,
            "length": 10,
        }
        return case.success("cell_mark.list", params)

    case.handler_failure(
        "cell_mark.list",
        {"document_id": document, "expected_revision": "0", "start_row": 0, "length": 4},
        "stale_revision",
    )
    before = listed(document)
    case.assertEqual(
        before["columns"][0]["marks"], [{"row": 0, "mark_id": 11}, {"row": 3, "mark_id": 0}]
    )
    reopened = _reopen(case, document, "marks_reopen")
    after = listed(reopened)
    case.assertEqual(after["definitions"], before["definitions"])
    case.assertEqual(after["columns"][0]["marks"], before["columns"][0]["marks"])
    case.assertEqual(after["definitions"][3]["name"], "Café")


@acceptance_case(shared_worker=True)
def storyboard_panels_take_a_sheet_path(case: NativeAcceptance) -> None:
    document, _ = _scene(case)
    made = case.mutate(
        "subxsheet.create",
        document,
        name="Inner",
        column_position=0,
        start_row=0,
        source={"kind": "empty", "camera": "match_parent"},
    )
    path = [{"column_id": made["instance_column_id"], "level_id": made["definition"]["level_id"]}]
    panel = case.mutate(
        "storyboard.panel.create",
        document,
        sheet_path=path,
        panel_frame=4,
        caption="Inside",
        notes="",
        color={"r": 1, "g": 2, "b": 3},
    )
    case.assertEqual(panel["scope"]["sheet_path"], path)

    def panels(**extra: Any) -> list[dict[str, Any]]:
        params = {"document_id": document, "expected_revision": case.revisions[document], **extra}
        return case.success("storyboard.panels", params)["panels"]

    case.assertEqual(panels(), [])
    case.assertEqual([item["panel_frame"] for item in panels(sheet_path=path)], [4])
    case.mutate("storyboard.panel.delete", document, sheet_path=path, panel_frame=4)
    case.assertEqual(panels(sheet_path=path), [])


def _annotated(text: str) -> str:
    """The base scene with an annotation column holding "hello" in its first row."""
    level = (
        "<soundTextLevel id='2401'> Words <type> textSound </type> "
        '<frame> "hello" </frame> </soundTextLevel>\n'
    )
    column = (
        "<soundTextColumn id='2411'> <cells> <cell> 0 1 <soundTextLevel id='2401'/> "
        "</cell> </cells> </soundTextColumn>\n"
    )
    text = text.replace("</levels>\n    <folder", level + "</levels>\n    <folder", 1)
    return text.replace("</columns>", column + "</columns>", 1)


def _words(case: NativeAcceptance, worker: Any, document: str) -> list[dict[str, Any]]:
    summary = call(case, worker, "scene.summary", {"document_id": document})
    column = next(item["column_id"] for item in summary["columns"] if item["kind"] == "annotation")
    cells = call(
        case,
        worker,
        "column.cells",
        {"document_id": document, "column_id": column, "start_frame": 0, "length": 4},
    )
    return cells["text_runs"]


@acceptance_case
def import_keeps_annotation_columns(case: NativeAcceptance) -> None:
    """An editor scene's annotation column and its text come through the import, and a saved
    copy of the imported scene reopens with the text (W6N-2)."""
    base = kept_base_package(case)
    folder = case.inputs / "admission" / "annotated"
    shutil.copytree(base / "assets", folder / "assets")
    (folder / "shot.tnz").write_text(_annotated((base / "scene.tnz").read_text()))
    opened = open_scene(case, case.worker, folder / "shot.tnz", "standalone")
    result = plan(case, case.worker, opened["document_id"])
    kinds = {row["kind"] for row in [*result["losses"], *result["blockers"]]}
    case.assertNotIn("column_not_admitted", kinds, result)
    case.assertEqual(result["blockers"], [], result)
    record = imported(case, case.worker, opened["document_id"])
    adopted = adopt(case, case.worker, record["job_id"])["document_id"]
    expected = [{"start_row": 0, "end_row": 0, "text": "hello"}]
    case.assertEqual(_words(case, case.worker, adopted), expected)
    revision = call(case, case.worker, "scene.summary", {"document_id": adopted})["revision"]
    saved = save(case, case.worker, adopted, revision, "annotated_copy")
    reopened = case.mutate("scene.open", None, path=str(saved))["document_id"]
    case.assertEqual(_words(case, case.worker, reopened), expected)
    discard(case, case.worker, opened["document_id"])


@acceptance_case(shared_worker=True)
def note_update_moves_the_anchor_and_replaces_the_text_and_a_second_create_duplicates(
    case: NativeAcceptance,
) -> None:
    """note.update moves a note to another row and column and keeps its offset, its colour and
    its text, sets an offset, and replaces the text with plain or rich content, each under the
    same handle; a second note.create with the same placement and content is a note of its own
    that later edits leave alone (SCN-17 #1: move and duplicate are update and create)."""
    document, columns = _scene(case)
    note = _note(case, document, 1, 0, "one", color=2)
    handle = note["note_id"]
    moved = case.mutate(
        "note.update",
        document,
        note_id=handle,
        anchor={"row": 4, "column": {"kind": "column", "column_id": columns[1]}},
    )["note"]
    case.assertEqual(moved["note_id"], handle)
    case.assertEqual(
        (moved["anchor"]["row"], moved["anchor"]["column_id"], moved["anchor"]["column_position"]),
        (4, columns[1], 1),
    )
    case.assertEqual(moved["anchor"]["offset"], note["anchor"]["offset"])
    case.assertEqual((moved["plain_text"], moved["color_index"]), ("one", 2))
    placed = case.mutate(
        "note.update",
        document,
        note_id=handle,
        anchor={
            "row": 4,
            "column": {"kind": "position", "index": 1},
            "offset": {"x": 12, "y": 3},
        },
    )["note"]
    case.assertEqual(placed["anchor"]["offset"], {"x": 12.0, "y": 3.0})
    replaced = case.mutate("note.update", document, note_id=handle, content=_plain("two\nlines"))[
        "note"
    ]
    case.assertEqual(replaced["plain_text"], "two\nlines")
    case.assertEqual((replaced["anchor"], replaced["color_index"]), (placed["anchor"], 2))
    runs = [{"text": "Big ", "bold": True, "point_size": 18}, {"text": "red", "italic": True}]
    rich = case.mutate(
        "note.update", document, note_id=handle, content={"kind": "rich", "runs": runs}
    )["note"]
    case.assertEqual([run["text"] for run in rich["rich"]], ["Big ", "red"])
    case.assertEqual(rich["anchor"], placed["anchor"])
    twin = case.mutate(
        "note.create",
        document,
        anchor={
            "row": 4,
            "column": {"kind": "column", "column_id": columns[1]},
            "offset": {"x": 12, "y": 3},
        },
        color_index=2,
        content={"kind": "rich", "runs": runs},
    )["note"]
    case.assertNotEqual(twin["note_id"], handle)
    for field in ("anchor", "color_index", "plain_text", "html_sha256"):
        case.assertEqual(twin[field], rich[field], field)
    case.mutate("note.update", document, note_id=twin["note_id"], color_index=5)
    listed = {item["note_id"]: item for item in _notes(case, document)}
    case.assertEqual(
        (len(listed), listed[handle]["color_index"], listed[twin["note_id"]]["color_index"]),
        (2, 2, 5),
    )
    before = [_shape(item) for item in _notes(case, document)]
    reopened = _reopen(case, document, "notes_twin_reopen")
    case.assertEqual([_shape(item) for item in _notes(case, reopened)], before)


@acceptance_case(shared_worker=True)
def a_second_panel_create_duplicates_a_tag_and_an_occupied_frame_is_refused(
    case: NativeAcceptance,
) -> None:
    """A second storyboard.panel.create with a panel's caption, notes and colour at another frame
    is a tag of its own that later edits leave alone, and a create on an occupied frame is
    `already_exists`; both tags survive a reopen (SCN-17 #1: duplicate is a second create)."""
    document, _ = _scene(case)
    color = {"r": 9, "g": 8, "b": 7}
    fields = {"caption": "Shot", "notes": "Line one\nLine two", "color": color}
    first = case.mutate("storyboard.panel.create", document, panel_frame=2, **fields)["panel"]
    twin = case.mutate("storyboard.panel.create", document, panel_frame=6, **fields)["panel"]
    case.assertEqual(
        [(item["caption"], item["notes"], item["color"]) for item in (first, twin)],
        [("Shot", "Line one\nLine two", color)] * 2,
    )
    case.mutate("storyboard.panel.update", document, panel_frame=6, color={"r": 1, "g": 2, "b": 3})
    _refused(case, "storyboard.panel.create", document, "already_exists", panel_frame=6, **fields)

    def tags(doc: str) -> list[tuple[Any, ...]]:
        params = {"document_id": doc, "expected_revision": case.revisions[doc]}
        panels = case.success("storyboard.panels", params)["panels"]
        return [(p["panel_frame"], p["caption"], p["notes"], p["color"]) for p in panels]

    text = "Line one\nLine two"
    expected = [(2, "Shot", text, color), (6, "Shot", text, {"r": 1, "g": 2, "b": 3})]
    case.assertEqual(tags(document), expected)
    case.assertEqual(tags(_reopen(case, document, "tags_twin_reopen")), expected)


@acceptance_case(shared_worker=True)
def an_annotation_column_is_neither_rendered_nor_mixed(case: NativeAcceptance) -> None:
    """With an annotation column holding text over the frames, the render of a frame equals the
    render without it, the audio inspection lists only the sound column, and the mixdown equals
    the independent mix of the clip alone (SCN-17 #2: annotation is not art and not audio)."""
    document, _level, _column = case.populated_scene()
    source = tone(8000, "pcm_s16", 8000, step=37)
    level = _import_sound(case, document, "Dialogue", wav_file(source))["level_id"]
    sound = _sound_column(case, document)
    clip = Clip(source, 0, 0, 6)
    _place(case, document, sound, level, clip)
    expected = offline_mix([Column([clip], 1000)], 0, 7, 24)
    art = _render(case, document, 0)
    _assert_mix(case, _mixdown(case, document, 0, 7), expected)
    notes = case.mutate("column.create", document, name="Dialogue text", kind="annotation")
    case.mutate(
        "annotation_column.set_text",
        document,
        column_id=notes["column_id"],
        runs=[{"start_row": 0, "length": 8, "text": "Not rendered, not mixed"}],
    )
    _pixels_match(case, _render(case, document, 0), art)
    _assert_mix(case, _mixdown(case, document, 0, 7), expected)
    inspected = _inspect_sound(case, document)
    case.assertEqual([item["column_id"] for item in inspected["columns"]], [sound])
