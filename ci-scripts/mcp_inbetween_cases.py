"""Reviewed vector inbetweens (drawing-tools slice I1, w6-inbetween IA-1 to IA-8).

`inbetween.review` returns the exact stroke correspondence of two key drawings, with the source
of every pair and the strokes left unmatched, and refuses manual pairs the native review would
skip (DRW-17 #1, F1). `inbetween.generate` writes explicit targets at explicit t values with a
curve named by effect and an explicit unmatched policy, pinned by the review's digest; widths,
opacity, envelopes, groups and fills follow TInbetween (#2, #3); an existing drawing is
replaced only while its content digest matches, its exposures are listed and a locked column
refuses (#4); fade over painted boundaries is reported and refused (F2); a changed key drawing
or any refusal publishes nothing (F3). Generated drawings are saved, reopened, read by the
editor's loader and rendered by the worker and the batch renderer.
"""

from __future__ import annotations

from typing import TYPE_CHECKING, Any

from mcp_case import acceptance_case
from mcp_vector_roles_cases import digest, fill, style, verify_saved

if TYPE_CHECKING:
    from mcp_acceptance import NativeAcceptance

DIGEST = r"^sha256:[0-9a-f]{64}$"
INK = {"r": 20, "g": 20, "b": 140, "a": 255}
FILL = {"r": 200, "g": 120, "b": 30, "a": 255}
PAINT = (200, 120, 30, 255)
CLEAR = (0, 0, 0, 0)
FIRST = {"number": 1, "suffix": ""}
LAST = {"number": 3, "suffix": ""}
NO_MATCHING = {"manual_pairs": [], "zone_hints": [], "auto_match": False}


def _drawing(number: int) -> dict[str, Any]:
    return {"number": number, "suffix": ""}


def _square(x: float, half: float, thickness: float, ink: int) -> dict[str, Any]:
    corners = [(-1, -1), (0, -1), (1, -1), (1, 0), (1, 1), (0, 1), (-1, 1), (-1, 0), (-1, -1)]
    points = [{"x": x + dx * half, "y": dy * half, "thickness": thickness} for dx, dy in corners]
    return {"action": "add", "style_id": ink, "closed": True, "points": points}


def _segment(x0: float, x1: float, y: float, ink: int) -> dict[str, Any]:
    points = [{"x": x, "y": y, "thickness": 0.5} for x in (x0, (x0 + x1) / 2, x1)]
    return {"action": "add", "style_id": ink, "closed": False, "points": points}


def _edit(case: NativeAcceptance, document: str, level: str, number: int, edits: list) -> None:
    case.mutate(
        "vector.edit",
        document,
        level_id=level,
        drawing_id=_drawing(number),
        coordinate_space="drawing_native",
        sharing="all_exposures",
        edits=edits,
    )


def keys(case: NativeAcceptance, document: str, segment: bool = True) -> dict[str, Any]:
    """A vector level with a filled square at x -4 (drawing 1) and at x +4 (drawing 3).

    Drawing 1's square is 0.5 thick at opacity 1000 with an envelope fading to 200; drawing
    3's is 1.5 thick at opacity 600. Drawing 1 also has a segment above, unmatched.
    """
    level = case.mutate("level.create", document, name="Ball", format="vector")["level_id"]
    for number in (1, 3):
        case.mutate(
            "drawing.create", document, level_id=level, drawing_id=_drawing(number), format="vector"
        )
    ink = style(case, document, level, INK)
    paint = style(case, document, level, FILL)
    first = [_square(-4, 2.5, 0.5, ink)] + ([_segment(-3, 3, 6, ink)] if segment else [])
    _edit(case, document, level, 1, first)
    _edit(case, document, level, 3, [_square(4, 2.5, 1.5, ink)])
    for number, x in ((1, -4), (3, 4)):
        fill(case, document, {"level_id": level, "drawing_id": _drawing(number)}, (x, 0), paint)
    target = {"level_id": level, "sharing": "all_exposures", "stroke_indices": [0]}
    case.mutate(
        "vector.opacity.profile.set",
        document,
        **target,
        drawing_id=FIRST,
        knots=[{"position": 0, "opacity": 1}, {"position": 1, "opacity": 0.2}],
    )
    case.mutate("vector.opacity.set", document, **target, drawing_id=LAST, opacity_per_mille=600)
    return {"level_id": level, "ink": ink, "paint": paint}


def review_params(
    level: str, policy: str = "omit", matching: dict[str, Any] | None = None
) -> dict[str, Any]:
    """The inputs inbetween.review and inbetween.generate share."""
    return {
        "level_id": level,
        "first_drawing_id": FIRST,
        "last_drawing_id": LAST,
        "coordinate_space": "drawing_native",
        "matching": matching or NO_MATCHING,
        "unmatched_policy": policy,
    }


def review(case: NativeAcceptance, document: str, params: dict[str, Any]) -> dict[str, Any]:
    """Review at the document's current revision."""
    pinned = {"document_id": document, "expected_revision": case.revisions[document], **params}
    return case.success("inbetween.review", pinned)


def generate_params(
    case: NativeAcceptance,
    document: str,
    params: dict[str, Any],
    targets: list[dict[str, Any]],
    curve: dict[str, Any] | None = None,
    on_existing: str = "reject",
) -> dict[str, Any]:
    """Review, then the generate inputs pinned by that review."""
    return {
        **params,
        "sharing": "all_exposures",
        "review_digest": review(case, document, params)["review_digest"],
        "curve": curve or {"kind": "linear"},
        "targets": targets,
        "on_existing": on_existing,
        "geometry_policy": "native_pli_roundtrip",
    }


def refused(
    case: NativeAcceptance, document: str, method: str, params: dict[str, Any], code: str
) -> dict[str, Any]:
    """The write is refused with `code` and the revision stays."""
    revision = case.revisions[document]
    error = case.failure(method, case.write_params(document, params))
    case.assertEqual(error["code"], code, error)
    listed = case.success("automation.list_documents", {})["documents"]
    current = next(row["revision"] for row in listed if row["document_id"] == document)
    case.assertEqual(current, revision, f"a refused {method} changed the document")
    return error


def strokes(case: NativeAcceptance, document: str, level: str, number: int) -> list[dict]:
    """The strokes of one drawing, bottom to top."""
    read = {"document_id": document, "level_id": level, "drawing_id": _drawing(number)}
    return case.success("vector.inspect", {**read, "limit": 128})["strokes"]


def expose(case: NativeAcceptance, document: str, level: str, number: int, length: int) -> str:
    """Expose one drawing from frame 0 in a new column; returns the column."""
    column = case.mutate("column.create", document, name=f"Drawing {number}")["column_id"]
    case.mutate(
        "column.expose",
        document,
        column_id=column,
        level_id=level,
        drawing_id=_drawing(number),
        start_frame=0,
        length=length,
    )
    return column


@acceptance_case
def review_sources_unmatched_and_bad_pairs(case: NativeAcceptance) -> None:
    """Every source of a pair is named, unmatched strokes are listed, bad pairs are refused."""
    document = case.create("Review")
    level = keys(case, document)["level_id"]
    plain = review(case, document, review_params(level))
    case.assertEqual(
        [(p["first_index"], p["last_index"], p["source"]) for p in plain["pairs"]],
        [(0, 0, "index_diagonal")],
    )
    case.assertEqual((plain["unmatched_first"], plain["unmatched_last"]), ([1], []))
    case.assertEqual(plain["stroke_counts"], {"first": 2, "last": 1})
    case.assertRegex(plain["review_digest"], DIGEST)
    case.assertTrue(plain["fills_transferable"])
    case.assertEqual(review(case, document, review_params(level)), plain, "review is repeatable")
    manual = {**NO_MATCHING, "manual_pairs": [{"first_index": 1, "last_index": 0}]}
    paired = review(case, document, review_params(level, matching=manual))
    case.assertEqual([(p["first_index"], p["source"]) for p in paired["pairs"]], [(1, "manual")])
    case.assertEqual(paired["unmatched_first"], [0])
    case.assertNotEqual(paired["review_digest"], plain["review_digest"])
    zone = {"x0": -8, "y0": -4, "x1": 0, "y1": 4}
    hint = {"first_rect": zone, "last_rect": {"x0": 0, "y0": -4, "x1": 8, "y1": 4}}
    zoned = review(
        case, document, review_params(level, matching={**NO_MATCHING, "zone_hints": [hint]})
    )
    case.assertEqual(zoned["zone_hint_matches"], [1])
    case.assertEqual(zoned["pairs"][0]["source"], "zone")
    automatic = review(
        case, document, review_params(level, matching={**NO_MATCHING, "auto_match": True})
    )
    case.assertEqual(automatic["pairs"][0]["source"], "automatic")
    for pairs, reasons in (
        ([{"first_index": 0, "last_index": 5}], ["out_of_range"]),
        ([{"first_index": 0, "last_index": 0}, {"first_index": 1, "last_index": 0}], ["conflict"]),
    ):
        params = review_params(level, matching={**NO_MATCHING, "manual_pairs": pairs})
        pinned = {"document_id": document, "expected_revision": case.revisions[document], **params}
        error = case.failure("inbetween.review", pinned)
        case.assertEqual(error["code"], "invalid_params", error)
        case.assertEqual([row["reason"] for row in error["details"]["pairs"]], reasons)
    stale = {"document_id": document, "expected_revision": "0", **review_params(level)}
    case.assertEqual(case.failure("inbetween.review", stale)["code"], "stale_revision")


@acceptance_case
def generate_targets_curves_policies(case: NativeAcceptance) -> None:
    """Curves by effect and the four unmatched policies; the result saves, reopens and renders."""
    document = case.create("Generate")
    fixture = keys(case, document)
    level = fixture["level_id"]
    expected = {"omit": 1, "hold": 2, "collapse": 2, "fade": 2}
    for number, policy in enumerate(expected, start=10):
        params = generate_params(
            case,
            document,
            review_params(level, policy),
            [{"drawing_id": _drawing(number), "t": 0.5}],
        )
        made = case.mutate("inbetween.generate", document, **params)["generated"][0]
        case.assertEqual((made["created"], made["previous_content_digest"]), (True, None))
        case.assertEqual(
            made["content_digest"],
            digest(case, document, {"level_id": level, "drawing_id": _drawing(number)}),
        )
        rows = strokes(case, document, level, number)
        case.assertEqual(len(rows), expected[policy], policy)
        if policy == "fade":
            case.assertEqual(rows[1]["opacity_per_mille"], 500)
        if policy == "collapse":
            case.assertAlmostEqual(rows[1]["length"], 3, delta=0.05)
    square = strokes(case, document, level, 10)[0]
    case.assertEqual(square["opacity_per_mille"], 800, "scalar opacity blends linearly")
    knots = case.success(
        "vector.opacity.inspect",
        {
            "document_id": document,
            "expected_revision": case.revisions[document],
            "level_id": level,
            "drawing_id": _drawing(10),
            "stroke_index": 0,
            "offset": 0,
            "limit": 16,
        },
    )["knots"]
    case.assertEqual([(k["position"], k["opacity"]) for k in knots], [(0, 1), (1, 0.6)])
    case.assertAlmostEqual(square["points"][0]["thickness"], 1.0, delta=1 / 64)
    case.assertAlmostEqual(square["points"][0]["x"], -2.5, delta=1 / 64)
    curves = {
        "slow_start": 0.0625,
        "slow_end": 0.4375,
        "slow_both": 0.15625,
        "linear": 0.25,
    }
    for number, (kind, s) in enumerate(curves.items(), start=20):
        params = generate_params(
            case,
            document,
            review_params(level),
            [{"drawing_id": _drawing(number), "t": 0.25}],
            curve={"kind": kind},
        )
        made = case.mutate("inbetween.generate", document, **params)["generated"][0]
        case.assertAlmostEqual(made["s"], s, places=12)
        x = strokes(case, document, level, number)[0]["points"][0]["x"]
        case.assertAlmostEqual(x, -6.5 + 8 * s, delta=1 / 64, msg=kind)
    expose(case, document, level, 10, 1)
    probes: dict[tuple[int, int], tuple[int, ...]] = {
        (16, 16): PAINT,
        (7, 16): CLEAR,
        (25, 16): CLEAR,
    }
    targets = [{"level_id": level, "drawing_id": _drawing(n)} for n in (10, 11, 20)]
    verify_saved(case, document, targets, "inbetween-generated", probes)


@acceptance_case
def generation_from_a_reopened_package_keeps_fills(case: NativeAcceptance) -> None:
    """Key drawings loaded from a package still give filled inbetweens (P-DT-3)."""
    document = case.create("Package")
    level = keys(case, document, segment=False)["level_id"]
    saved = case.mutate("scene.save_copy", document, directory=str(case.workspace / "keys"))
    reopened = case.mutate("scene.open", None, path=saved["package_directory"])["document_id"]
    rows = case.success("scene.summary", {"document_id": reopened})["levels"]
    level = next(row["level_id"] for row in rows if row["name"] == "Ball")
    params = generate_params(
        case, reopened, review_params(level), [{"drawing_id": _drawing(2), "t": 0.5}]
    )
    case.mutate("inbetween.generate", reopened, **params)
    expose(case, reopened, level, 2, 1)
    probes: dict[tuple[int, int], tuple[int, ...]] = {(16, 16): PAINT, (5, 16): CLEAR}
    verify_saved(
        case, reopened, [{"level_id": level, "drawing_id": _drawing(2)}], "from-package", probes
    )


@acceptance_case
def replace_if_unchanged_lists_exposures_and_locks(case: NativeAcceptance) -> None:
    """A drawing is replaced only while its digest matches; exposures are listed; locks refuse."""
    document = case.create("Replace")
    level = keys(case, document)["level_id"]
    case.mutate("drawing.create", document, level_id=level, drawing_id=_drawing(2), format="vector")
    column = expose(case, document, level, 2, 2)
    target = {"level_id": level, "drawing_id": _drawing(2)}
    before = digest(case, document, target)
    base = review_params(level, "hold")
    plain = [{"drawing_id": _drawing(2), "t": 0.5}]
    refused(
        case,
        document,
        "inbetween.generate",
        generate_params(case, document, base, plain),
        "already_exists",
    )
    wrong = [{**plain[0], "expected_content_digest": "sha256:" + "0" * 64}]
    params = generate_params(case, document, base, wrong, on_existing="replace_if_unchanged")
    error = refused(case, document, "inbetween.generate", params, "stale_target")
    case.assertEqual(error["details"]["content_digest"], before)
    matching = [{**plain[0], "expected_content_digest": before}]
    params = generate_params(case, document, base, matching, on_existing="replace_if_unchanged")
    made = case.mutate("inbetween.generate", document, **params)["generated"][0]
    case.assertEqual((made["created"], made["previous_content_digest"]), (False, before))
    case.assertEqual(made["exposures"], [{"column_id": column, "rows": [0, 1]}])
    case.assertEqual(made["hooks_kept"], 0)
    case.assertEqual(digest(case, document, target), made["content_digest"])
    case.mutate("column.update", document, column_id=column, locked=True)
    again = [{**plain[0], "expected_content_digest": made["content_digest"]}]
    params = generate_params(
        case, document, review_params(level), again, on_existing="replace_if_unchanged"
    )
    refused(case, document, "inbetween.generate", params, "locked")
    case.assertEqual(digest(case, document, target), made["content_digest"])


@acceptance_case
def fade_over_painted_boundaries_reported_and_refused(case: NativeAcceptance) -> None:
    """Review reports a fade blocked by painted boundaries; generation refuses it."""
    document = case.create("Fade")
    fixture = keys(case, document)
    level = fixture["level_id"]
    manual = {**NO_MATCHING, "manual_pairs": [{"first_index": 1, "last_index": 0}]}
    params = review_params(level, "fade", manual)
    case.assertTrue(review(case, document, params)["fade_blocked_by_painted_boundaries"])
    request = generate_params(case, document, params, [{"drawing_id": _drawing(2), "t": 0.5}])
    error = refused(case, document, "inbetween.generate", request, "unsupported_geometry")
    case.assertEqual(error["details"]["cause"], "fade_painted_boundary")
    hold = review_params(level, "hold", manual)
    case.assertTrue(review(case, document, hold)["hold_keeps_both_sides"])
    request = generate_params(case, document, hold, [{"drawing_id": _drawing(2), "t": 0.5}])
    case.mutate("inbetween.generate", document, **request)


@acceptance_case
def stale_source_publishes_nothing(case: NativeAcceptance) -> None:
    """A key drawing edited after the review refuses the pinned review; no target is written."""
    document = case.create("Stale")
    fixture = keys(case, document)
    level = fixture["level_id"]
    targets = [{"drawing_id": _drawing(n), "t": n / 10} for n in (2, 4, 6)]
    params = generate_params(case, document, review_params(level), targets)
    _edit(case, document, level, 3, [_segment(-6, -5, -6, fixture["ink"])])
    error = refused(case, document, "inbetween.generate", params, "stale_target")
    case.assertEqual(error["details"]["reason"], "review_changed")
    summary = case.success("level.inspect", {"document_id": document, "level_id": level})
    case.assertEqual(summary["drawings"], [FIRST, LAST], "no target was written")
    bad = generate_params(
        case,
        document,
        review_params(level),
        [{"drawing_id": _drawing(2), "t": 0.5}, {"drawing_id": FIRST, "t": 0.5}],
    )
    error = refused(case, document, "inbetween.generate", bad, "invalid_params")
    case.assertEqual(error["details"]["reason"], "target_is_source")


def _bar(x: float, half: float, thickness: float, ink: int) -> dict[str, Any]:
    """An open, thick, slightly bent stroke centred on (x, 0): it bounds no region."""
    points = [
        {"x": x - half, "y": -0.3, "thickness": thickness},
        {"x": x, "y": 0.4, "thickness": thickness},
        {"x": x + half, "y": -0.2, "thickness": thickness},
    ]
    return {"action": "add", "style_id": ink, "closed": False, "points": points}


def _crossed(case: NativeAcceptance, document: str) -> tuple[str, int]:
    """Two thick open strokes on drawing 1 (left, right) and on drawing 3 (right, left)."""
    level = case.mutate("level.create", document, name="Hints", format="vector")["level_id"]
    for number in (1, 3):
        case.mutate(
            "drawing.create", document, level_id=level, drawing_id=_drawing(number), format="vector"
        )
    ink = style(case, document, level, INK)
    _edit(case, document, level, 1, [_bar(-14.3, 2, 5.7, ink), _bar(14.1, 1.5, 4.9, ink)])
    _edit(case, document, level, 3, [_bar(14.6, 2, 5.3, ink), _bar(-13.7, 1.5, 6.1, ink)])
    return level, ink


def _hints(
    case: NativeAcceptance, document: str, level: str, pair: bool = True
) -> list[dict[str, Any]]:
    """The level's hint records, of the pair (1, 3) when `pair`."""
    params = {"document_id": document, "expected_revision": case.revisions[document]}
    params["level_id"] = level
    if pair:
        params.update(first_drawing_id=FIRST, last_drawing_id=LAST)
    listed = case.success("inbetween.hints.list", params)
    case.assertTrue(listed["decoded"])
    return listed["records"]


@acceptance_case
def hints_set_list_reopen_resolved(case: NativeAcceptance) -> None:
    """Saved hints feed review and generate, resolve after reopen and follow a renumber."""
    document = case.create("Hints")
    level, ink = _crossed(case, document)
    zone = {
        "kind": "zone",
        "first_rect": {"x0": -18, "y0": -3, "x1": -10, "y1": 3},
        "last_rect": {"x0": -18, "y0": -3, "x1": -10, "y1": 3},
        "first_members": [0],
        "last_members": [1],
    }
    records = [{"kind": "pair", "first_index": 1, "last_index": 0}, zone]
    pair = {"level_id": level, "first_drawing_id": FIRST, "last_drawing_id": LAST}
    stored = case.mutate("inbetween.hints.set", document, **pair, records=records)
    case.assertEqual(stored["level_record_count"], 2)
    case.assertEqual([row["status"] for row in stored["records"]], ["resolved", "resolved"])
    saved = {**NO_MATCHING, "use_saved_hints": True}
    reviewed = review(case, document, review_params(level, matching=saved))
    case.assertEqual(
        [(p["first_index"], p["last_index"], p["source"]) for p in reviewed["pairs"]],
        [(0, 1, "zone"), (1, 0, "saved_hint")],
    )
    plain = review(case, document, review_params(level))
    case.assertEqual([p["last_index"] for p in plain["pairs"]], [0, 1])
    case.assertNotEqual(plain["review_digest"], reviewed["review_digest"])
    params = generate_params(
        case,
        document,
        review_params(level, matching=saved),
        [{"drawing_id": _drawing(2), "t": 0.5}],
    )
    case.mutate("inbetween.generate", document, **params)
    before = _hints(case, document, level)
    saved_copy = case.mutate("scene.save_copy", document, directory=str(case.workspace / "hints"))
    reopened = case.mutate("scene.open", None, path=saved_copy["package_directory"])["document_id"]
    rows = case.success("scene.summary", {"document_id": reopened})["levels"]
    again = next(row["level_id"] for row in rows if row["name"] == "Hints")
    case.assertEqual(_hints(case, reopened, again), before, "hints after reopen")
    case.mutate(
        "drawing.renumber",
        reopened,
        level_id=again,
        sharing="all_exposures",
        mapping=[{"drawing_id": LAST, "destination_drawing_id": _drawing(5)}],
    )
    renumbered = _hints(case, reopened, again, pair=False)
    case.assertEqual({row["last_drawing_id"]["number"] for row in renumbered}, {5})
    case.assertEqual({row["status"] for row in renumbered}, {"resolved"})
    _edit(case, document, level, 3, [_segment(-30, -29, -30, ink)])
    case.mutate(
        "vector.edit",
        document,
        level_id=level,
        drawing_id=LAST,
        coordinate_space="drawing_native",
        sharing="all_exposures",
        edits=[{"action": "delete", "index": 1}],
    )
    case.assertIn("stale", [row["status"] for row in _hints(case, document, level)])
    stale = {"document_id": document, "expected_revision": case.revisions[document]}
    error = case.failure("inbetween.review", {**stale, **review_params(level, matching=saved)})
    case.assertEqual(
        (error["code"], error["details"]["reason"]), ("stale_target", "saved_hint_unresolved")
    )
    half = {**stale, "level_id": level, "first_drawing_id": FIRST}
    error = case.failure("inbetween.hints.list", half)
    case.assertEqual((error["code"], error["details"]["reason"]), ("invalid_params", "half_pair"))
    cleared = case.mutate("inbetween.hints.set", document, **pair, records=[])
    case.assertEqual((cleared["level_record_count"], cleared["records"]), (0, []))


@acceptance_case
def hints_refuse_ambiguous_and_conflicting_records(case: NativeAcceptance) -> None:
    """A stroke with an identical twin cannot be anchored; conflicting records are refused."""
    document = case.create("Twins")
    level, ink = _crossed(case, document)
    _edit(case, document, level, 3, [_bar(14.6, 2, 5.3, ink)])
    pair = {"level_id": level, "first_drawing_id": FIRST, "last_drawing_id": LAST}
    twin = [{"kind": "pair", "first_index": 0, "last_index": 0}]
    error = refused(
        case, document, "inbetween.hints.set", {**pair, "records": twin}, "unsupported_geometry"
    )
    case.assertEqual(error["details"]["cause"], "ambiguous_anchor")
    both = [
        {"kind": "pair", "first_index": 0, "last_index": 1},
        {"kind": "pair", "first_index": 1, "last_index": 1},
    ]
    error = refused(
        case, document, "inbetween.hints.set", {**pair, "records": both}, "invalid_params"
    )
    case.assertEqual(error["details"]["reason"], "conflict")
    case.assertEqual(_hints(case, document, level, pair=False), [])
