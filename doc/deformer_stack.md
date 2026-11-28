# Deformer Stack FX

Distort > Deformer Stack (`stdfx/deformerstackfx.cpp`, id `deformerStackFx`)
bends its Source with up to three deformers, layers **A**, **B** and **C**,
applied in that order. Each layer works on the result of the one before and
is blended by its own weight (`TDeformerStack`, `include/toonz/tdeformerstack.h`).
Each layer can be any of the deformers that have their own FX.

## Layers

The FX Settings have a page for each layer (Layer A, Layer B, Layer C). The
controls carry the layer's letter, as in "A Weight". Each page has:

- **Blend**: Weight (0 leaves the Source as it is, 1 applies the whole
  deformer), and an optional distance Falloff: the weight holds within the
  Inner Radius of the Falloff Center and falls smoothly to 0 at the Outer
  Radius.
- **Type**: Envelope (the default), Curve, Free-Form, Bone or Shape-Aware.
  Only the parameters of the chosen type are shown, and only they are used.

The Layer A page also has a **Vector Art** section with **Deform Strokes**. It
is a setting of the whole stack. With it on and a Toonz Vector column as the
Source, the stack deforms the strokes live instead of the rendered raster; see
[Deformers and Vector Drawings](deformer_bake.md).

## Painted weights

A layer's weights can also be painted, in the style of the Plastic rigidity
brush. With the Deformer Stack FX current, turn on **Paint Weights** in the
Animate tool's options, choose the **Weight Layer:** (A, B or C) and the
**Weight Brush:** size in screen pixels, and drag in the viewer: the weights
rise toward 1 under the brush, or fall toward 0 with **Erase Weights**. The
painted weights show in red, more opaque where higher, and a drag is one undo
step. The Animate tool does not move objects while Paint Weights is on.

Painted weights multiply the layer's Weight and Falloff, for every layer
type, so a layer with painted weights deforms only where it is painted. The
first stroke makes the painting over the Source's bounds with a margin, 64
cells on its longer side (`TDeformerWeightPainting` in
`toonz/tdeformerstack.h`); it is in the FX's space, so it follows the column.
Erasing every cell leaves the layer without effect; the painting stays
saved.

## Layer types

| Type | Same deformer as | In a stack layer | Parameter names (layer A) |
|---|---|---|---|
| Envelope | Envelope Deformer FX | 8 points and their rest points | `a_point1`..`a_point8`, `a_rest1`..`a_rest8` |
| Curve | Curve Deformer FX (`TCurveDeformer`) | 3 anchors with In and Out handles, Width, Falloff | `a_curve_point1`, `a_curve_in1`, `a_curve_out1`, `a_curve_restPoint1`, ..., `a_curve_width`, `a_curve_falloff` |
| Free-Form | Free-Form Deformer FX (`TFreeFormDeformer`) | 3 x 3 lattice over a rest rectangle | `a_freeForm_center`, `a_freeForm_width`, `a_freeForm_height`, `a_freeForm_point1`..`a_freeForm_point9` |
| Bone | Bone Deformer FX (`TBoneDeformer`) | chain of 2 bones (3 joints), inner and outer radius | `a_bone_point1`..`a_bone_point3`, `a_bone_rest1`..`a_bone_rest3`, `a_bone_inner`, `a_bone_outer` |
| Shape-Aware | Shape Aware Deformer FX (`TShapeAwareDeformer`) | 2 pins, 1 bone, a cage of 4 corners, Resolution, Margin, Stretch | `a_shapeAware_pinOn1`, `a_shapeAware_pin1`, `a_shapeAware_pinRest1`, ..., `a_shapeAware_cageOn`, `a_shapeAware_cage1`, ... |

Layers B and C use `b_` and `c_` in the same way. The point counts are smaller
than those of the single FXs to keep the stack's parameter list short. Every
type starts on its rest pose, so a layer of any type leaves the Source
unchanged until its points move. The default shapes are nested (half sizes
200, 160 and 120 for A, B and C), so the gadgets of the layers do not lie on
top of each other.

## One builder for each type

The parameters of each type, and the code that turns them into a `TDeformer`
at a frame, are in `stdfx/deformerparams.h` (`deformerfx::CurveDeformerParams`,
`FreeFormParams`, `BoneChainParams`, `ShapeAwareParams`, and
`buildEnvelopeDeformer` for the envelope). The Curve, Free-Form, Bone and
Shape Aware Deformer FXs use the same classes, with an empty name prefix and
their own point counts, so a stack layer deforms exactly as the FX of its
type, and the math is in one place.

The Shape-Aware layer keeps its own cache of the weights, as the single FX
does, so animating the moved handles does not recompute them.

All layer types go through `DeformerStackFx::buildStack()`, so anything that
builds the stack, such as the vector bake, gets every type.

## Viewer gadgets

The viewer shows, for each layer, the gadgets of its type's points and those
of its falloff. The gadget list is built when the FX becomes current, as for
the Envelope Deformer Plus, so after changing a layer's Type select the FX
again (or another one and back) to see the gadgets of the new type.

## Compatibility

- A scene whose Deformer Stack layers are all Envelope layers (every scene
  saved before layer types existed) loads, renders and saves unchanged. The
  Envelope parameters keep their names and defaults, and the parameters of
  the other types are not written: `DeformerStackFx::isParamSaved()` writes a
  layer's `*_type` only when it is not Envelope, and the parameters of a type
  only for the layers of that type.
- A layer's Envelope parameters, weight and falloff are always written.
- A layer's painted weights (`a_paint`, a text parameter not shown in the FX
  Settings) are written only once painted. Builds without painted weights
  skip them and apply the layer without them.
- Builds without the other layer types skip the unknown parameters of a scene
  that uses them, so they read every layer as an Envelope layer. The
  deformation of a Curve, Free-Form, Bone or Shape-Aware layer is lost there.
- The parameters of a type that a layer does not use are not saved: switching
  a layer from, say, Curve back to Envelope and saving drops the curve's
  edits.

## Limitations

- Without Deform Strokes the warp is made on the rendered Source raster, so
  vector art is resampled rather than deformed as strokes. With Deform Strokes
  on, only a Toonz Vector Source reached as described in
  [Deformers and Vector Drawings](deformer_bake.md) is deformed as strokes;
  any other Source is warped as a raster.
- The stack uses the sampled bounds of `TDeformer` for all its layers. A
  single Curve Deformer FX uses the curve's own conservative bounds instead,
  because a thin band of influence can fall between the samples; a Curve
  layer with a very small Width and Falloff may be clipped at tile borders.
- Painted weights have a fixed resolution and area, set by the first stroke;
  the stack is an FX on the column's output, not a per-column stack.
- The point counts of the stack layers are fixed (see the table).

## For developers

Tests are in `toonzlib/tests/deformer_test.cpp` (`testStackCurveAndBone`,
`testStackIdentityLayers`, `testWeightPainting`). The FX code and the painting
in the viewer are not unit tested.
