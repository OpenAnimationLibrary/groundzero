# GroundZero guides

User guides for the features GroundZero adds to OpenToonz, and guides for building and testing
it. For the features GroundZero shares with OpenToonz, see the
[OpenToonz manual](https://opentoonz.readthedocs.io/). [CHANGELOG.md](../CHANGELOG.md) lists the
changes, and [the comparison with OpenToonz](comparison_with_opentoonz.md) shows what differs and
which files open in both. The MCP server and Live Automation are described in
[tools/mcp/README.md](../tools/mcp/README.md).

## Drawing and painting

- [Hide Line Tool](hide_line.md): experimental non-destructive vector visibility masks.
- [Vector Actions](vector_actions.md): experimental control point animation on held vector drawings.

- [Brush Paint modes](vector_brush_painting.md): Normal, Paint Fills, Paint Behind, Paint Inside
  and Paint Selection for the vector Brush.
- [Fluid Width](animate_fluid_brush.md): speed-sensitive width for the vector Brush.
- [Photoshop brushes (ABR)](abr_brushes.md): `.abr` brush tips for the full-colour Brush.
- [Width tool and width profiles](animate_width_tool.md): the Pump tool's Width mode and the
  Width Profiles dialog.
- [Stroke opacity](stroke_opacity.md): opacity per stroke and opacity envelopes along a stroke.
- [Envelope](animate_envelope.md): bend a vector selection with handles on its outline.
- [Free Deform on several frames](animate_free_deform.md), and the Onion Skin Frames mode.
- [Gradient Transform tool](animate_gradient_transform.md) and Make Unique Style.
- [Vector alignment](vector_alignment.md): the Align and Distribute panel.
- [Contour Editor](contour_editor.md): convert brush strokes to outline shapes.
- [Review Fills](vector_reshape_fills.md) before accepting a reshape.
- [Line Boil](line_boil.md): animated texture on Texture styles.
- [Smarter morphing](morphing.md): stroke pairs, zone hints and the ease curve of Inbetween.
- [Cadmium assisted paint](cadmium.md): flat fills from painted reference drawings.

## Viewer and drawing aids

- [Aspect ratio guides](aspect_guides.md): guides, letterbox, outside-camera colour, Pegbar
  Guide and export to an aspect ratio.
- [Light Table extras](light_table_extras.md): Light Table opacity and exclusion, Tone /
  Highlight setup, the Reference panel.
- [PureRef reference boards](pureref_reference_boards.md) in the Reference panel.
- [Ghost Fade](ghost_fade.md) for the onion skin.
- [Motion Arcs](motion_arcs.md) and the [Spacing Chart](spacing_chart.md).
- [Outline View](animate_outline_view.md) of the columns.
- [Render Active Checks](active_checks_rendering.md).

## Animation and rigging

- [Offset layers](offset_layers.md) and Master Controller widgets.
- [Rig view](rig_view.md) of the Stage Schematic.
- [Rig Mapping](animate_rig_mapping.md): copy an animation between rigs by part name.
- [Rig breakdown and ease](rig_breakdown_ease.md) for whole rigs.
- [Shared Library](animate_library.md) of rigs, symbols and pose sets.
- [Motion presets](animate_motion_presets.md).
- [Distribute to Layers, Distribute to Frames and Convert Selection to Symbol](animate_distribute.md).
- [Column Color Effect](animate_color_effect.md): Brightness, Tint, Alpha and Advanced.

## Timeline, Xsheet and Function Editor

- [Time remap](time_remap.md): Retime, Hold, Loop and Reverse.
- [Storyboard pane](storyboard.md).
- [Function Editor workflow tools](function_editor_usability.md).

## Effects

- [Native SeExpr](seexpr.md): expression effects and SeExpr animation.
- [Deformers and vector drawings](deformer_bake.md): Deform Strokes and Bake Deformers into
  Vector Level.
- [Deformer Stack](deformer_stack.md) and the [Shape Aware Deformer](shape_aware_deformer.md).
- [Light Shading](light_shading_fx.md) and [Colour Script](colour_script.md).
- [Multiplane Depth](multiplane_depth.md) and the camera focus.
- [3D Transformer and 3D Plane](transform3d_fx.md) and the [GLB Model FX](glb_model_fx.md).
- [Particle caches](particle_cache.md), with an
  [example project](particlecache-examples/README.md).
- [3D LUT Bake and Visual LUT Browser](lut_bake_fx.md).
- [Reference Color Match and Neural Texture Style](reference_color_match.md).

## Files, import and export

- [Lottie export](animate_lottie_export.md).
- [Texture Atlas export](animate_texture_atlas.md).
- [Layered PSD export](layered_psd_export.md).
- [Compact scene files](compact_scene.md).

## Interface and scene management

- [Workflow room sets](workflows.md) and launchers for related applications.
- [Native interface features](native_ui_features.md): Command Palette, themes, diagnostics and
  the Widget Inspector.
- [Scene Cast](scene_cast_workflows.md).
- [Scene checker](scene_checker.md).
- [Media cache](media_cache.md).
- [Plugin Manager](plugin_manager.md).
- [Scripting API additions](script_api.md) for JavaScript and Python.

## Development plans

- [Development sequence and pinned sources](development/README.md).
- [Selective OpenToonz-master synchronization](development/opentoonz-sync.md).
- [Ztoryc improvements with separate workflows and fast launch](development/ztoryc-workflows.md).
- [Native Xsheet/Timeline storyboarding aligned with Ztoryc](development/native-storyboarding.md).
- [Compatible OT-Dev and OT3D ports](development/related-forks.md).
- [Experimental ports of active OpenToonz PRs, starting with Hide Line](development/active-opentoonz-prs.md).
- [Vector Actions followed by live Shape Tweens](development/vector-animation.md).

## Building and testing

- Build guides: [Windows](how_to_build_win.md), [macOS](how_to_build_macosx.md),
  [Linux](how_to_build_linux.md) and [BSD](how_to_build_bsd.md).
- [Stylesheets](how_to_stylesheet.md): editing the LESS sources of the themes.
- [Testing pull requests](how_to_test_prs.md) with the CI artifacts.
- [Building releases, publishing Windows alphas and recovering archives](build_releases.md).
- [Compatibility regression check](compat_regression.md).
- [OpenToonz compatibility and completion ledger](compatibility_ledger.md).
- [Paired benchmarks](paired_benchmarks.md) and the
  [scene save and load benchmark](scene_io_profile.md).
- [Native UI integration test](native_ui_integration.md).
- [Windows Shell thumbnails](windows_shell_thumbnails.md).
- [GLB loader](glb_loader.md).
- [SeExpr C++ SDK](seexpr_sdk.md) and [SeExpr Python SDK](seexpr_python.md).
- Translations: [toonz/sources/translations/README.md](../toonz/sources/translations/README.md).

## Generated by the MCP checks

The release checks of the MCP server build these tables from their data. They are not stored in
the repository; each generator in `ci-scripts/` writes its table with `--document PATH`.

- Drawing parity matrix: `mcp_drawing_matrix.py`
- Rig parity matrix: `mcp_rig_matrix.py`
- W7 parity matrix: `mcp_w7_matrix.py`
- FX render compatibility matrix: `mcp_fx_matrix.py`
- FX types the tools do not admit: `mcp_fx_exclusions.py`

## Other

- [production-journal](production-journal/README.md): the read-only reference pack that the
  Linux build validates and builds as a TiddlyWiki.
