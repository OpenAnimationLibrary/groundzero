# Vector animation: Vector Actions, then live Shape Tweens

Status: the initial experimental Shape Tween ST1/ST2 port is proposed on
`adopt/shape-tweens`, based on edition `29c4bf607639e6516bea441fcbde518794b18fc6`.
Vector Actions and Hide Line are already integrated. See the
[implemented subset and limits](../shape_tweens.md#groundzero-integration-and-follow-ups).
This branch has not yet been qualified in CI or the application. Useful partial implementations may
land with known defects or untried behavior; upstream acceptance and complete
functional validation are not admission requirements.

## Sources and existing behavior

| Component | Pinned source and role |
| --- | --- |
| Vector Actions | [OT3D #38](https://github.com/OpenAnimationLibrary/ot3d/pull/38), head `b5165f282560931d69d9cfae4bb5870a8dfc2cd5`, merged as `12891054aa1b449abd6506b817bef5c7ce013469`. Adds reusable, time-keyed XY offsets of vector control points, attached to one drawing in one column. |
| Live Shape Tweens | [OpenToonz #7315](https://github.com/opentoonz/opentoonz/pull/7315), by konero, reviewed head `c90e9cee259f1b684c3c1b85df98a66df9de6ee6`. Open and non-draft at review. Adds scene/column ranges evaluated through native `TInbetween`; it is not the author's separate order-independent/Flash-style proposal. |
| Groundzero foundation | [Hide Line integration `7a036e2682d7cf9203d53d68e9be329030eacd69`](https://github.com/OpenAnimationLibrary/groundzero/commit/7a036e2682d7cf9203d53d68e9be329030eacd69), existing [morphing](../morphing.md), [stroke opacity](../stroke_opacity.md), [Hide Line](../hide_line.md), [time remap](../time_remap.md) and [vector deformer/bake](../deformer_bake.md). Preserve these contracts when adapting either source. |

The reviewed Shape Tween delta spans 64 files, including its guide and range
tests. It does not supply a new correspondence solver. Its documentation says
stroke 1 becomes stroke 1 and excess strokes are omitted. Groundzero already
has manual pairs, zone hints, automatic matching, custom easing and unmatched
stroke policies. Reuse that implementation rather than replacing it with the
upstream index-only path.

## Keep the three authoring operations distinct

| Operation | What the artist edits | Where it belongs |
| --- | --- | --- |
| Vector Action | Reusable CP offset tracks on a held drawing; linear time interpolation, move/rotate/scale/freehand point selection | **Action** context menu, Control Point Editor and Function Editor. `.vact` remains an explicit reusable file. |
| Shape Tween | A live range from drawing A to drawing B, with pose/hold timing and easing | **Cells > Shape Tween**, Xsheet/cell context commands and visible Timeline marks. |
| Filmstrip Inbetween | Correspondence and generation of actual intermediate drawings | Existing Inbetween dialog, pairing commands and correspondence review. |
| Hide Line | Invisible/Hidden ranges on existing stroke geometry; posed clones preserve them | Hide Line drawing tool. The Vector Action port adds no keyed mask-visibility channel. |

Hide Line remains a drawing tool for stroke-range visibility. A Workflow menu
entry is not needed for any of these operations. Keep Groundzero's dynamic
menus, translations, themes and ordinary drawing startup.

## Evaluation and ownership contract

Use one explicit vector-frame resolver shared by viewer, render, bounds,
onion-skin and sampling consumers. The proposed order is:

1. Resolve the column's source cell at the applicable row. Preserve Groundzero's
   existing rule that Time Remap changes render/preview source lookup while
   ordinary Xsheet authoring still uses the original rows.
2. If that source row is in a valid Shape Tween, generate its pose in drawing
   space from the two original key drawings. Otherwise use the drawing itself.
3. Apply a compatible Vector Action to that vector result, in drawing space.
4. Apply the existing live stroke-deformer chain in its current order; retain
   the existing Plastic/raster fallback and placement/color/render behavior.

Keep source row and output frame separate. Shape Tween holds/easing use the
range's source row. Use the current Vector Action port's clock consistently in
menus, editor, viewer, render and aliases: seconds from `startRow` at the output
frame. A future
option to remap Action time must be explicit. Bounds and render aliases must
use the same choices as the image.

The model owner is `TXshLevelColumn`: it holds tween ranges and Action bindings,
not mutable generated drawings. `TInbetween` owns correspondence and geometric
interpolation. `VIStroke` owns Hide Line ranges; `TStroke` owns scalar/envelope
opacity. Commands own edit transactions; view code displays/evaluates state.
Generated cached images are shared and read-only. An Action or deformer clones
before moving points; tools must not write through a cached pose.

### Action and tween topology is an explicit follow-up

An Action identifies **stroke index and raw CP index**, and checks the complete
ordered CP counts and open/closed flags. A tween can resample CPs, change stroke
order and add/remove unmatched strokes. Matching stroke count alone therefore
does not make an Action transferable. The source `VectorAction::pose()` returns
its input unchanged on a topology mismatch.

The first Shape Tween landing may support the two features independently and
report that an attached Action was skipped on an incompatible generated pose.
Do not silently claim that the composition is supported, and do not loosen the
Action topology check. Keep keys/files intact. A subsequent adapter can map
Action channels through the resolved source-pair/output-stroke mapping and an
explicit curve-parameter mapping; this is new work, not provided by #7315.
Alternatively, convert a tween pose to a real drawing and create/rebind an
Action for that drawing. Creating that new Action is a deliberate operation;
existing CP tracks must not be rebound by index after a topology change.

## Stroke, opacity and Hide Line correspondence

The live tween must consume the same resolved-pair result as the Filmstrip
preview/generation. First preserve an upstream-compatible index/default slice;
then expose Groundzero pair/zone/automatic options and unmatched policies in
range settings, with their defaults recorded. The next-stroke onion-skin guide
must describe the actual chosen correspondence, or identify itself as an
index-order guide while advanced range matching is incomplete.

Carry geometry, groups, styles, stack/color-source mappings, opacity envelopes
and Hide Line masks through the **same** pair. Groundzero's current matched
path interpolates mask arrays using `pair.first` and `pair.second`; unmatched
strokes copy their source masks. Retain that path. Invisible suppresses ink but
retains a fill barrier; Hidden suppresses ink and allows fill through. Neither
is an alpha value, and Action CP motion must preserve these ranges and trigger
native region rebuilding/color transfer.

The current Hide Line helper interpolates paired range endpoints; unpaired
ranges and mode changes switch at the midpoint. Document that behavior rather
than promising topology-independent mask matching. Reversal, split/join and
curve reparameterization must remap ranges along with geometry as those routes
are improved.

#7315 also adds **Retain stroke connections**, affecting ordinary Inbetween as
well as live ranges. Its connection finder indexes both key images directly.
Adapt it to Groundzero's resolved pair slots, then map to output strokes before
unmatched-stroke sorting and region transfer. Do not let it snap unrelated
strokes after a manual/non-index pairing. It may be deferred or limited to
index/default interpolation in the first experimental slice, with that limit
visible; retain existing output unless the option is enabled.

## Persistence, undo and cache boundaries

| State | Storage and edit contract |
| --- | --- |
| Source geometry, opacity and Hide Line ranges | Existing PLI drawing data. Live tween generation does not rewrite the keys. |
| Shape Tween timing | Scene column metadata: `[startRow,endRow)`, B at the exclusive end, easing and hold rows. Upstream uses the versioned `shapeTweens` attribute on `cells`. Extend/version range settings when adding Groundzero matching or custom easing; use stable names rather than assuming matching enum ordinals. |
| Pair/zone authoring hints | Existing level/frame-scoped `morphHintsV1` scene metadata. Reuse its anchors and invalidation; do not replace it with transient stroke IDs or duplicate it in PLI. |
| Vector Action | Existing column binding to level, frame ID and start row, embedded versioned JSON in the scene; external `.vact` is written explicitly. Keep file-versus-embedded differences visible. |
| Generated poses | Bounded process caches only, never new persistent source drawings until conversion/bake is requested. |

Preserve raw unknown/new metadata where practical and describe downgrade loss.
Older readers may ignore/drop tween metadata and show held base drawings, or
reject new Action scene tags; old PLI readers may reject/drop Hide Line data.
A compatible copy or baked export is an explicit conversion with source files
untouched, not a lossless round trip promise.
Keep bounded parsing and overflow handling when importing scene range data.

Bring range bookkeeping and cell editing across together: column clone,
insert/remove, clipboard data, full-range copy, overwritten ranges, drag
move/copy and their undo snapshots. A full range copy carries the tween; a
partial range intentionally pastes A holds in the source proposal. Preserve
Groundzero's recent cell-mover redo fix and existing Time Remap/column-FX state.
Do not make range-removal restoration stand in for a complete command undo.

Drawing conversion groups **new drawing images, cell changes and range
splits/settings** into one undo operation. Action track/binding edits remain
scene edits. Hide Line and ordinary drawing writes on generated poses use the
conversion/split route before editing; the Action editor must separately check
its authoring topology and must not accidentally edit held key A via the
general drawing-tool guard.

Upstream caches 128 generated frames and four prepared inbetweeners. Its key
signature hashes geometry, styles, groups and regions, but omits Groundzero
opacity and Hide Line data. Add scalar/envelope opacity, mask endpoints/modes,
resolved correspondence, unmatched policy and range options to the relevant
keys. Include custom easing/pose timing in frame identity; use the existing
Action binding revision/time and deformer aliases for later stages. Palette
edits and key edits must also invalidate the displayed/rendered result. Keep
the upstream main-thread drag freeze/redraw behavior separate from worker
evaluation and preserve Groundzero's worker-image isolation.

## Conversion and bake contract

Port upstream **Convert inbetween to drawing** and **Paste as Drawings** with
their held-pose deduplication: a held pose becomes one drawing reused across
its holds. Conversion creates keys and splits the remaining live ranges; the
original endpoint drawings remain available. Say which evaluation stage was
baked. Initially these commands should bake the Shape Tween stage only, as
upstream does. Baking the displayed Action/deformer result is separate work.

Never leave a baked Action applied again to its own output. A future combined
bake should write new drawings/level, evaluate the chosen frame once, remove
or disable the corresponding live contribution for that result, and restore
drawings, exposures, ranges and bindings together on undo. Do not reuse the
existing deformer bake's “one source drawing once” behavior for a live tween:
different rows can share A's frame ID while displaying different poses.

## Incremental landing order

| Batch and owner boundary | Concrete result and honest limits |
| --- | --- |
| VA: current Vector Action port | Preserve independent source drawing/column binding, `.vact`, CP editor and Function Editor behavior. Record untried interaction and Plastic limitations; do not include #7315 code in this topic. |
| ST1: column model + evaluator + frame consumers | Import pinned range model, serialization, timing and cached native pose generation; adapt signatures for opacity/masks and preserve worker/remap behavior. Connect viewer, render, bounds, onion skin and picker to one evaluated result. Action+tween topology composition may remain explicitly unsupported. |
| ST2: command/UI + cell-operation ownership | Add Create/Remove/Settings/hold/inbetween marks, conversion, whole/partial copy semantics, drag/insert/remove and undo. Bring write guards and conversion prompts with the live feature so tools cannot silently alter A. A smaller experimental landing may expose only the commands actually integrated. |
| ST3: shared morphing + connections | Reuse pair/zone/auto matching, custom ease, unmatched behavior and correspondence review. Adapt connection retention and matching guides to resolved pairs and preserve mask/opacity/color mappings. |
| ST4: composition + conversion follow-ups | Add explicit Action retargeting or topology-compatible composition, a clearly scoped combined bake, Plastic viewer integration and cell-based export choices. These are improvements after admission, not prerequisites to landing ST1/ST2. |

Port the upstream range fixtures as useful regression coverage and add focused
cases only for changed contracts, such as mask/opacity cache identity and a
non-index pair. Run builds/tests in CI under [CLAUDE.md](../../CLAUDE.md); record
actual outcomes and known failures. This plan does not call for repeated full
platform/feature campaigns before publishing experimental work.

Upstream-known limits to retain in the first guide: XDTS and Xsheet PDF exports
see A holds, and a tween under Plastic is undeformed in the viewer although
rendering deforms it. Custom spacing UI is future upstream work. New Groundzero
limits include unimplemented Action/tween retargeting and any deferred advanced
matching/connection behavior. Refresh these statements from actual port code.

## Source evidence and update path

- [Shape Tween guide at the pinned head](https://github.com/konero/opentoonz/blob/c90e9cee259f1b684c3c1b85df98a66df9de6ee6/doc/shape_tweens.md): scope, timing, conversion, copy semantics and limits.
- [Range/cache/signature implementation](https://github.com/konero/opentoonz/blob/c90e9cee259f1b684c3c1b85df98a66df9de6ee6/toonz/sources/toonzlib/tshapetween.cpp#L319): pose identity, copied keys, native generation and signature fields.
- [Column persistence/bookkeeping](https://github.com/konero/opentoonz/blob/c90e9cee259f1b684c3c1b85df98a66df9de6ee6/toonz/sources/toonzlib/txshlevelcolumn.cpp) and [commands/conversion undo](https://github.com/konero/opentoonz/blob/c90e9cee259f1b684c3c1b85df98a66df9de6ee6/toonz/sources/toonz/shapetweencommand.cpp).
- [Connection-retention implementation](https://github.com/konero/opentoonz/blob/c90e9cee259f1b684c3c1b85df98a66df9de6ee6/toonz/sources/common/tvrender/tinbetween.cpp#L757): direct index assumptions to adapt.
- [Vector Action topology/pose implementation](https://github.com/OpenAnimationLibrary/ot3d/blob/b5165f282560931d69d9cfae4bb5870a8dfc2cd5/toonz/sources/toonzlib/vectoraction.cpp#L43) and [binding/persistence](https://github.com/OpenAnimationLibrary/ot3d/blob/b5165f282560931d69d9cfae4bb5870a8dfc2cd5/toonz/sources/toonzlib/txshlevelcolumn.cpp).

Preserve public authorship and license notices. Record imported source heads,
Groundzero adaptations, implemented subsets and known gaps in the shared
provenance ledger. Compare subsequent #7315/source-tree deltas against this pin;
do not merge a moving contributor master branch or overwrite Groundzero's
matching, opacity, mask, time-remap or Qt 6 changes. Qt 6/native arm64 adaptation
uses Groundzero's existing Qt/GL/build abstractions; these features introduce
no new architecture-specific dependency.
