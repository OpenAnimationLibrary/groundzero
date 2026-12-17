# OpenToonz compatibility and completion ledger

Snapshot for source review on 6 December 2026. This is a bounded evidence ledger, not a port plan
or a claim of complete compatibility.

| Revision | Pinned source |
| --- | --- |
| GroundZero `edition` | `cd5390d7af7a7111d2346a498d7e7a53ee7befb0` |
| `opentoonz/opentoonz` `master` | `c0366e92a5704ac27f57ac7b500110193b74c78b` |

## Provenance and path classes

`CHANGELOG.md` names OpenToonz `fd1dd94f5969aab3c98ce80879e671d532db068e` as an older upstream baseline, not the pinned current head. Later public import records establish selective synchronization:

- [#54](https://github.com/OpenAnimationLibrary/groundzero/pull/54) records upstream commits cherry-picked with source trailers through `b2ebe16b6`, following rewritten LFS history. This is not a full upstream-history merge.
- [#130](https://github.com/OpenAnimationLibrary/groundzero/pull/130) imports OpenToonz #7226, #7228 and #7222 while comparing through `572d59ac5`; #7229, #7210 and #7169 were excluded then because of conflicts.

The source audit used a shallow checkout, but the public records above establish these batches. A complete patch-by-patch provenance inventory remains follow-up work; compare current implementations before inferring that a formerly excluded feature is still absent. The existing [comparison](comparison_with_opentoonz.md) describes the older `fd1dd94` baseline, not parity with pinned current `master`.

These labels describe the compatibility role of selected current paths, not source identity with
upstream:

| Class | Selected paths | Evidence and limit |
| --- | --- | --- |
| Portable surface | `toonz/sources/image/pli/tiio_pli.cpp`; `toonz/sources/common/timage_io/tlevel_io.cpp` | Standard PLI and level I/O paths; the [compat regression](compat_regression.md) exercises repository PLI files. This is not proof every scene or level roundtrips unchanged. |
| Adapted | `toonz/sources/include/toonzqt/qtcompat.h`; `toonz/sources/toonzfarm/tfarm/tfarmauth.cpp` | Explicit Qt 5/6 type wrappers and GroundZero farm authentication. Farm peers/protocol behavior is intentionally not interchangeable with stock OpenToonz. |
| GroundZero-only | `tools/mcp/`; `toonz/sources/toonz/automation_runtime.cpp` | Detached/live automation is an added product surface, not a stock OpenToonz interface. |

## Compatibility dimensions and gates

| Dimension | Evidence now | Acceptance fixture / unresolved gap |
| --- | --- | --- |
| File readability | GroundZero opens stock scenes, levels, and palettes. Some PSD alpha, BMP, and malformed-input behavior intentionally differs; see [comparison](comparison_with_opentoonz.md). | Open a fixture set containing `.tnz`, `.pli`, `.tlv`, and `.tpl` from both builds and report unsupported or changed fields. Current regression coverage does not prove all raster, palette, and legacy variants. |
| Editable roundtrip | The documented no-GroundZero-feature scene uses stock scene version 71.1; the compat tool has `--resave` and the old-GUI corpus. Unknown top-level data preservation is listed in the [changelog](../CHANGELOG.md). | Open, edit, save, reopen, and compare scene structure, timing, levels, palettes, and unknown data in both builds. Existing checks do not cover every GroundZero feature, raster level, sub-xsheet, or third-party effect. |
| Render parity | `compat_regression` compares GroundZero `edition` with a candidate using repository PLI levels and a synthetic FX scene at rows 1, 6, and 12. Scheduled runs compare `edition` with itself. It does not currently establish parity with pinned stock OpenToonz. | Compare the same representative vector, raster, and FX fixtures across builds with the existing pixel diagnostics. This is not full-scene parity; never waive or loosen a difference without evidence that the comparator is wrong. |
| Workflow behavior | [Workflow documentation](workflows.md) says room switching preserves scene, frame, column, dirty state, and undo history. Native UI integration and nightly workflows exercise selected interaction sequences. | Exercise those invariants in a fresh UI fixture, including rejected switches and active capture. Other application workflows are not covered by the compatibility render test. |
| Qt APIs | Qt 5.15 is the documented release build; Qt 6 is experimental and has a nightly build/test job. `qtcompat.h` bridges event, pointer, native-event-result, menu, and key-sequence API differences. | Keep Qt 5 CI green and pass the Qt 6 CI build/tests before claiming support. Qt 6 is not a release qualification today. |
| Native plugins | GroundZero FX `.plugin` libraries are enabled at startup and require restart ([Plugin Manager](plugin_manager.md)). The SeExpr SDK preserves a C++ source/registration API, not a cross-toolchain C ABI; private layout changes make upstream-built binaries unqualified ([SDK](seexpr_sdk.md)). | Test plugins built against the exact host headers, compiler/runtime, architecture, and Qt major. No general stock-OpenToonz binary-plugin ABI guarantee or safe hot-unload behavior is established. |

## Related-fork adoption records

| Feature | Pinned source | Groundzero disposition and limits |
| --- | --- | --- |
| Initial live Shape Tweens | [konero/OpenToonz #7315](https://github.com/opentoonz/opentoonz/pull/7315), base `7dc554613a3a2254128cc854c61d0db152143743`, head `c90e9cee259f1b684c3c1b85df98a66df9de6ee6` | Proposed ST1/ST2 adaption on `adopt/shape-tweens`, based on edition `29c4bf607639e6516bea441fcbde518794b18fc6`. Default index matching, live timing, bounded scene metadata, conversion/write guards and cell operations. Preserve Groundzero opacity/masks, worker isolation, remap and Qt 5/6 paths. Actions are retained but skipped in active ranges. Advanced matching, connection retention, scripting and Plastic Viewer integration are follow-ups. [Guide/evidence](shape_tweens.md); CI/runtime unqualified. |
| Optional local batch renderer selector | [OT-Dev #257](https://github.com/OpenAnimationLibrary/opentoonz-dev/pull/257), `f0b8df48a0ae6394159447543135aa556f3152b0` | Adapted to Groundzero's immutable task plans and cancellable runner. The main renderer remains the standard `tcomposer.exe`; overrides affect local Tasks only. No renderer algorithm, scene format, or binary is replaced. [Usage and limits](batch-renderer.md). Native CI and manual application validation pending; this record does not assert renderer interchangeability or pixel parity. |

## Conversion rule and follow-up

Never silently convert, overwrite, or imply lossless interchange. A conversion, when explicitly
requested, writes a separate compatible copy, reports every known dropped or changed feature, and
leaves the native original untouched. If losses cannot be identified or the result cannot be
qualified by the fixtures above, do not claim compatibility.

Before any upstream proposal, verify provenance against a complete history and the pinned
OpenToonz revision, isolate a stock-compatible change, and stage it through OT-Dev. This ledger
does not modify OT-Dev or OT-master. Builds/tests and failure diagnosis follow `CLAUDE.md`; no
local build or test is part of this documentation-only change.
