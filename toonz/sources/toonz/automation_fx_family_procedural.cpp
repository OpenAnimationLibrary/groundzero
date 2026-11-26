#include "automation_fx_profile_types.h"

#include <iterator>

// The procedural backgrounds, distortion and cel motion blur family
// (w8-fx-families S3a, fx-finishing S3): fourteen types and four recipes.
// STD_iwa_TileFx (S3b) is not admitted: its camera box is placed from the tile
// centre and the native fix does not cover the Shrink case (BUGS E17,
// records/w7-probes/procedural.md). None is live (rule 16 of the W7 file map).

namespace GroundzeroAutomation {
namespace {

using Float    = AutomationFxFloat;
using Platform = AutomationFxCrossPlatform;
using Row      = AutomationFxTypeProfile;

// Warp, ripple and the two waves displace by up to 5.74 * |intensity| pixels
// (fx-finishing S3), so the intensity is an extent.
Row displacing(Row row) {
  return row.extent("intensity", -100, 100, 5.74, 1024);
}

// The cel motion blurs splat ceil(strength * scale) times per source pixel
// and pad their input by that strength: probe P-W8-5 owes the cost at these
// maxima (records/w7-probes/procedural.md).
Row celBlur(Row row) {
  return row.replay("seeded_stateless").dependsOn("whole_source_domain");
}

Row fourPoints(Row row) {
  for (const char* point : {"Point_1", "Point_2", "Point_3", "Point_4"})
    row.bound(point, -1e5, 1e5);
  return row;
}

// Fractal noise keeps the fx-finishing enum subset (Dynamic 4 and Dynamic Twist
// 5 clamp their neighbours at tile edges; Rocky 7 stays until probe P-W8-7
// shows it NaN-free) and conical rendering off (its square root can take a
// negative discriminant with offsets).
Row fractalNoise(Row row) {
  return row.enumSubset("fractalType", {0, 1, 2, 3, 6, 7})
      .pin("doConical", 0)
      .bound("offsetTurbulence", -1e5, 1e5)
      .bound("subOffset", -1e3, 1e3);
}

std::vector<Row> rows() {
  return {
      Row("checkBoardFx", 1, Float::Wrapper, Platform::Arith),
      Row("STD_iwa_SpinGradientFx", 1, Float::Wrapper, Platform::Libm)
          .bound("center", -1e5, 1e5),
      fourPoints(
          Row("STD_fourPointsGradientFx", 1, Float::Wrapper, Platform::Arith)),
      Row("STD_inopnCloudsFx", 1, Float::Wrapper, Platform::Arith)
          .bound("size", 1, 1000)
          .bound("z", -1e4, 1e4),
      fractalNoise(
          Row("STD_iwa_FractalNoiseFx", 1, Float::Wrapper, Platform::Libm)),
      Row("STD_kaleidoFx", 1, Float::Float, Platform::Libm)
          .extent("center", -500, 500, 1, 1024)
          .bound("angle", -3600, 3600),
      Row("STD_alphaDistanceGradientFx", 1, Float::Float, Platform::Libm)
          .extent("outsideThreshold", 0, 128, 1, 512)
          .extent("blurSize", 0, 128, 1, 512)
          .dependsOn("whole_source_domain"),
      displacing(Row("STD_warpFx", 1, Float::Float, Platform::Arith))
          .requiredInput("warper"),
      displacing(Row("STD_rippleFx", 1, Float::Float, Platform::Arith))
          .bound("period", 1, 1e4)
          .bound("count", 0, 1000)
          .bound("cycle", 0, 1e4)
          .bound("center", -1e4, 1e4)
          .bound("scalex", 1, 1000)
          .bound("scaley", 1, 1000)
          .bound("angle", -3600, 3600)
          .dependsOn("time"),
      displacing(Row("STD_randomWaveFx", 1, Float::Effect, Platform::Arith))
          .bound("evolution", 0, 1e4)
          .bound("positionx", -1e4, 1e4)
          .bound("positiony", -1e4, 1e4)
          .dependsOn("time"),
      displacing(Row("STD_linearWaveFx", 1, Float::Effect, Platform::Arith))
          .bound("period", 1, 1e4)
          .bound("count", 0, 1000)
          .bound("cycle", 0, 1e4)
          .bound("amplitude", -1000, 1000)
          .bound("frequency", 0, 1000)
          .bound("phase", -3600, 3600)
          .bound("angle", -3600, 3600)
          .dependsOn("time"),
      Row("STD_perlinNoiseFx", 1, Float::Float, Platform::Arith)
          .bound("size", 1, 200)
          .bound("evolution", 0, 1e4)
          .extent("intensity", 0, 300, 1, 1024)
          .bound("offsetx", -1e4, 1e4)
          .bound("offsety", -1e4, 1e4)
          .dependsOn("time"),
      celBlur(Row("STD_celDirectionalBlurFx", 1, Float::Float, Platform::Libm))
          .seed("noiseSeed")
          .bound("angle", -3600, 3600)
          .extent("frontStrength", 0, 256, 1, 1024)
          .extent("backStrength", 0, 256, 1, 1024)
          .bound("noiseOffset", -3600, 3600),
      celBlur(Row("STD_celRadialBlurFx", 1, Float::Float, Platform::Libm))
          .seed("seed")
          .bound("center", -1e4, 1e4)
          .extent("outerStrength", 0, 500, 1, 1024)
          .extent("innerStrength", 0, 500, 1, 1024)
          .bound("outerOffset", 0, 250)
          .bound("innerOffset", 0, 250)
          .bound("ellipseAngle", -3600, 3600)
          .bound("noiseOffset", -3600, 3600)};
}

// Recipe documents (grammar in automation_fx_recipes.cpp). None lists a seed:
// no type a recipe creates is seeded.
const char* const kRecipes[] = {
    R"json({
 "id": "fractal-cloud-sky",
 "version": 1,
 "title": "Fractal cloud sky",
 "outcome": "The subject stands in front of a sky of fractal clouds that drift over the shot.",
 "category": "procedural",
 "brief": "Adds a sky colour card and a fractal noise generator drawn as clouds (the noise becomes the alpha), puts the clouds over the sky, then puts the subject over both. The clouds drift as the evolution key advances. The subject effect already exists; the recipe adds a card, a noise generator and two over effects and rewires the current output to the last over.",
 "required_types": [
  "STD_iwa_FractalNoiseFx",
  "colorCardFx",
  "overFx"
 ],
 "required_sources": [],
 "required_capabilities": {
  "tools": [
   "fx.connect",
   "fx.create",
   "fx.graph",
   "fx.parameter.set",
   "fx.parameter.set_key"
  ],
  "toolsets": [
   "core"
  ],
  "grants": [
   "draft",
   "inspect"
  ]
 },
 "preconditions": [
  "document_id names an open draft document at its current revision.",
  "source_fx_id names an effect in that document."
 ],
 "ownership": {
  "creates": [
   "sky",
   "clouds",
   "sky_over",
   "subject_over"
  ],
  "edits": [
   "document_id"
  ],
  "leaves_alone": "The subject effect keeps its own parameters; only the current output is reconnected to the last over."
 },
 "inputs": [
  {
   "name": "document_id",
   "schema": {
    "type": "string",
    "minLength": 1
   }
  },
  {
   "name": "source_fx_id",
   "schema": {
    "type": "string",
    "minLength": 1
   }
  },
  {
   "name": "frame_count",
   "schema": {
    "type": "integer",
    "minimum": 1,
    "maximum": 10000,
    "default": 13
   }
  }
 ],
 "steps": [
  {
   "id": "graph",
   "tool": "fx.graph",
   "arguments": {
    "document_id": "${input.document_id}"
   }
  },
  {
   "id": "sky",
   "tool": "fx.create",
   "arguments": {
    "document_id": "${input.document_id}",
    "type": "colorCardFx",
    "name": "Sky",
    "frame_count": "${input.frame_count}"
   }
  },
  {
   "id": "sky_colour",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.sky.fx_id}",
    "parameter": "color",
    "value": [
     92,
     150,
     224,
     255
    ]
   }
  },
  {
   "id": "clouds",
   "tool": "fx.create",
   "arguments": {
    "document_id": "${input.document_id}",
    "type": "STD_iwa_FractalNoiseFx",
    "name": "Clouds",
    "frame_count": "${input.frame_count}"
   }
  },
  {
   "id": "cloud_type",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.clouds.fx_id}",
    "parameter": "fractalType",
    "value": 1
   }
  },
  {
   "id": "cloud_alpha",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.clouds.fx_id}",
    "parameter": "alphaRendering",
    "value": true
   }
  },
  {
   "id": "cloud_scale",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.clouds.fx_id}",
    "parameter": "scale",
    "value": 200
   }
  },
  {
   "id": "drift_start",
   "tool": "fx.parameter.set_key",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.clouds.fx_id}",
    "parameter": "evolution",
    "value": 0,
    "frame": 0
   }
  },
  {
   "id": "drift_end",
   "tool": "fx.parameter.set_key",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.clouds.fx_id}",
    "parameter": "evolution",
    "value": 40,
    "frame": 12
   }
  },
  {
   "id": "sky_over",
   "tool": "fx.create",
   "arguments": {
    "document_id": "${input.document_id}",
    "type": "overFx",
    "name": "Clouds over sky"
   }
  },
  {
   "id": "cloud_layer",
   "tool": "fx.connect",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.sky_over.fx_id}",
    "port": "Source1",
    "source_fx_id": "${steps.clouds.fx_id}"
   }
  },
  {
   "id": "sky_layer",
   "tool": "fx.connect",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.sky_over.fx_id}",
    "port": "Source2",
    "source_fx_id": "${steps.sky.fx_id}"
   }
  },
  {
   "id": "subject_over",
   "tool": "fx.create",
   "arguments": {
    "document_id": "${input.document_id}",
    "type": "overFx",
    "name": "Subject over sky"
   }
  },
  {
   "id": "subject",
   "tool": "fx.connect",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.subject_over.fx_id}",
    "port": "Source1",
    "source_fx_id": "${input.source_fx_id}"
   }
  },
  {
   "id": "behind",
   "tool": "fx.connect",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.subject_over.fx_id}",
    "port": "Source2",
    "source_fx_id": "${steps.sky_over.fx_id}"
   }
  },
  {
   "id": "output",
   "tool": "fx.connect",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.graph.current_output_fx_id}",
    "port": "source",
    "source_fx_id": "${steps.subject_over.fx_id}"
   }
  }
 ],
 "controls": [
  {
   "name": "cloud_size",
   "step": "clouds",
   "parameter": "scale"
  },
  {
   "name": "sky_colour",
   "step": "sky",
   "parameter": "color"
  },
  {
   "name": "drift",
   "step": "clouds",
   "parameter": "evolution"
  }
 ],
 "seeds": [],
 "checks": [
  {
   "kind": "diagnostics_clean"
  },
  {
   "kind": "render_alpha_nonempty",
   "frames": [
    0
   ]
  },
  {
   "kind": "frames_differ",
   "frames": [
    0,
    6
   ]
  },
  {
   "kind": "reopen_pixels_equal",
   "frames": [
    0,
    6
   ]
  }
 ],
 "units": {
  "frame_origin": 0,
  "frames": "zero-based scene frames; frame_count is the length of each generator column in frames; the clouds drift from frame 0 to frame 12; the check frames are 0 and 6",
  "lengths": "native fxLength units where a parameter has that measure",
  "frame_rate": "the scene's, unchanged"
 },
 "deliverables": [
  {
   "id": "effect",
   "label": "editable",
   "from": "steps.clouds.fx_id",
   "note": "The clouds generator, a native effect the client can keep editing; its evolution is keyed."
  }
 ],
 "review": {
  "kind": "checks"
 },
 "limits": [
  "The clouds use the Turbulent Smooth fractal with alpha rendering on; the fractal type admits 0, 1, 2, 3, 6 and 7 and the conical option stays off.",
  "Pixels are exact within one platform identity; nothing is claimed across platforms, sizes or tilings (w8-fx-families section 2).",
  "A generator computes in float exactly when its effect does (N-W8-1); the render reports every conversion to 16 bits it still makes."
 ]
})json",
    R"json({
 "id": "heat-haze",
 "version": 1,
 "title": "Heat haze",
 "outcome": "The source shimmers as if seen through rising hot air.",
 "category": "procedural",
 "brief": "Adds a fractal noise generator that drifts over the shot and a warp effect that bends the source by that noise, so the picture wavers. The source effect already exists; the recipe adds a noise generator and a warp and rewires the current output to the warp.",
 "required_types": [
  "STD_iwa_FractalNoiseFx",
  "STD_warpFx"
 ],
 "required_sources": [],
 "required_capabilities": {
  "tools": [
   "fx.connect",
   "fx.create",
   "fx.graph",
   "fx.parameter.set",
   "fx.parameter.set_key"
  ],
  "toolsets": [
   "core"
  ],
  "grants": [
   "draft",
   "inspect"
  ]
 },
 "preconditions": [
  "document_id names an open draft document at its current revision.",
  "source_fx_id names an effect in that document."
 ],
 "ownership": {
  "creates": [
   "noise",
   "haze"
  ],
  "edits": [
   "document_id"
  ],
  "leaves_alone": "The source effect keeps its own parameters; only the current output is reconnected to the warp."
 },
 "inputs": [
  {
   "name": "document_id",
   "schema": {
    "type": "string",
    "minLength": 1
   }
  },
  {
   "name": "source_fx_id",
   "schema": {
    "type": "string",
    "minLength": 1
   }
  },
  {
   "name": "frame_count",
   "schema": {
    "type": "integer",
    "minimum": 1,
    "maximum": 10000,
    "default": 13
   }
  }
 ],
 "steps": [
  {
   "id": "graph",
   "tool": "fx.graph",
   "arguments": {
    "document_id": "${input.document_id}"
   }
  },
  {
   "id": "noise",
   "tool": "fx.create",
   "arguments": {
    "document_id": "${input.document_id}",
    "type": "STD_iwa_FractalNoiseFx",
    "name": "Haze noise",
    "frame_count": "${input.frame_count}"
   }
  },
  {
   "id": "noise_scale",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.noise.fx_id}",
    "parameter": "scale",
    "value": 60
   }
  },
  {
   "id": "drift_start",
   "tool": "fx.parameter.set_key",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.noise.fx_id}",
    "parameter": "evolution",
    "value": 0,
    "frame": 0
   }
  },
  {
   "id": "drift_end",
   "tool": "fx.parameter.set_key",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.noise.fx_id}",
    "parameter": "evolution",
    "value": 30,
    "frame": 12
   }
  },
  {
   "id": "haze",
   "tool": "fx.create",
   "arguments": {
    "document_id": "${input.document_id}",
    "type": "STD_warpFx",
    "name": "Heat haze"
   }
  },
  {
   "id": "source",
   "tool": "fx.connect",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.haze.fx_id}",
    "port": "Source",
    "source_fx_id": "${input.source_fx_id}"
   }
  },
  {
   "id": "warper",
   "tool": "fx.connect",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.haze.fx_id}",
    "port": "warper",
    "source_fx_id": "${steps.noise.fx_id}"
   }
  },
  {
   "id": "haze_strength",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.haze.fx_id}",
    "parameter": "intensity",
    "value": 1.5
   }
  },
  {
   "id": "output",
   "tool": "fx.connect",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.graph.current_output_fx_id}",
    "port": "source",
    "source_fx_id": "${steps.haze.fx_id}"
   }
  }
 ],
 "controls": [
  {
   "name": "strength",
   "step": "haze",
   "parameter": "intensity"
  },
  {
   "name": "shimmer_size",
   "step": "noise",
   "parameter": "scale"
  },
  {
   "name": "sensitivity",
   "step": "haze",
   "parameter": "sensitivity"
  }
 ],
 "seeds": [],
 "checks": [
  {
   "kind": "diagnostics_clean"
  },
  {
   "kind": "render_alpha_nonempty",
   "frames": [
    0
   ]
  },
  {
   "kind": "frames_differ",
   "frames": [
    0,
    6
   ]
  },
  {
   "kind": "reopen_pixels_equal",
   "frames": [
    0,
    6
   ]
  }
 ],
 "units": {
  "frame_origin": 0,
  "frames": "zero-based scene frames; frame_count is the length of the noise column in frames; the haze moves from frame 0 to frame 12; the check frames are 0 and 6",
  "lengths": "native fxLength units where a parameter has that measure",
  "frame_rate": "the scene's, unchanged"
 },
 "deliverables": [
  {
   "id": "effect",
   "label": "editable",
   "from": "steps.haze.fx_id",
   "note": "The warp effect, a native effect the client can keep editing; the noise that drives it drifts by its evolution key."
  }
 ],
 "review": {
  "kind": "checks"
 },
 "limits": [
  "The warp reads the noise's luminance as its warper input; fx.graph reports REQUIRED_INPUT_MISSING while the warper port is open.",
  "Pixels are exact within one platform identity; nothing is claimed across platforms, sizes or tilings (w8-fx-families section 2).",
  "A generator computes in float exactly when its effect does (N-W8-1); the render reports every conversion to 16 bits it still makes."
 ]
})json",
    R"json({
 "id": "kaleidoscope-background",
 "version": 1,
 "title": "Kaleidoscope background",
 "outcome": "The subject stands over a slowly turning kaleidoscope of colour.",
 "category": "procedural",
 "brief": "Adds a four-point gradient generator, folds it into a kaleidoscope with the given number of segments that turns over the shot, and puts the subject over it. The subject effect already exists; the recipe adds a gradient, a kaleidoscope and an over effect and rewires the current output to the over.",
 "required_types": [
  "STD_fourPointsGradientFx",
  "STD_kaleidoFx",
  "overFx"
 ],
 "required_sources": [],
 "required_capabilities": {
  "tools": [
   "fx.connect",
   "fx.create",
   "fx.graph",
   "fx.parameter.set",
   "fx.parameter.set_key"
  ],
  "toolsets": [
   "core"
  ],
  "grants": [
   "draft",
   "inspect"
  ]
 },
 "preconditions": [
  "document_id names an open draft document at its current revision.",
  "source_fx_id names an effect in that document."
 ],
 "ownership": {
  "creates": [
   "pattern",
   "wheel",
   "over"
  ],
  "edits": [
   "document_id"
  ],
  "leaves_alone": "The subject effect keeps its own parameters; only the current output is reconnected to the over."
 },
 "inputs": [
  {
   "name": "document_id",
   "schema": {
    "type": "string",
    "minLength": 1
   }
  },
  {
   "name": "source_fx_id",
   "schema": {
    "type": "string",
    "minLength": 1
   }
  },
  {
   "name": "frame_count",
   "schema": {
    "type": "integer",
    "minimum": 1,
    "maximum": 10000,
    "default": 13
   }
  },
  {
   "name": "segments",
   "schema": {
    "type": "integer",
    "minimum": 1,
    "maximum": 100,
    "default": 8
   }
  }
 ],
 "steps": [
  {
   "id": "graph",
   "tool": "fx.graph",
   "arguments": {
    "document_id": "${input.document_id}"
   }
  },
  {
   "id": "pattern",
   "tool": "fx.create",
   "arguments": {
    "document_id": "${input.document_id}",
    "type": "STD_fourPointsGradientFx",
    "name": "Pattern",
    "frame_count": "${input.frame_count}"
   }
  },
  {
   "id": "wheel",
   "tool": "fx.create",
   "arguments": {
    "document_id": "${input.document_id}",
    "type": "STD_kaleidoFx",
    "name": "Kaleidoscope"
   }
  },
  {
   "id": "fold",
   "tool": "fx.connect",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.wheel.fx_id}",
    "port": "Source",
    "source_fx_id": "${steps.pattern.fx_id}"
   }
  },
  {
   "id": "segment_count",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.wheel.fx_id}",
    "parameter": "count",
    "value": "${input.segments}"
   }
  },
  {
   "id": "spin_start",
   "tool": "fx.parameter.set_key",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.wheel.fx_id}",
    "parameter": "angle",
    "value": 0,
    "frame": 0
   }
  },
  {
   "id": "spin_end",
   "tool": "fx.parameter.set_key",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.wheel.fx_id}",
    "parameter": "angle",
    "value": 90,
    "frame": 12
   }
  },
  {
   "id": "over",
   "tool": "fx.create",
   "arguments": {
    "document_id": "${input.document_id}",
    "type": "overFx",
    "name": "Subject over kaleidoscope"
   }
  },
  {
   "id": "subject",
   "tool": "fx.connect",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.over.fx_id}",
    "port": "Source1",
    "source_fx_id": "${input.source_fx_id}"
   }
  },
  {
   "id": "behind",
   "tool": "fx.connect",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.over.fx_id}",
    "port": "Source2",
    "source_fx_id": "${steps.wheel.fx_id}"
   }
  },
  {
   "id": "output",
   "tool": "fx.connect",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.graph.current_output_fx_id}",
    "port": "source",
    "source_fx_id": "${steps.over.fx_id}"
   }
  }
 ],
 "controls": [
  {
   "name": "first_colour",
   "step": "pattern",
   "parameter": "Color_1"
  },
  {
   "name": "segments",
   "step": "wheel",
   "parameter": "count"
  },
  {
   "name": "spin",
   "step": "wheel",
   "parameter": "angle"
  }
 ],
 "seeds": [],
 "checks": [
  {
   "kind": "diagnostics_clean"
  },
  {
   "kind": "render_alpha_nonempty",
   "frames": [
    0
   ]
  },
  {
   "kind": "frames_differ",
   "frames": [
    0,
    6
   ]
  },
  {
   "kind": "reopen_pixels_equal",
   "frames": [
    0,
    6
   ]
  }
 ],
 "units": {
  "frame_origin": 0,
  "frames": "zero-based scene frames; frame_count is the length of the gradient column in frames; the kaleidoscope turns from frame 0 to frame 12; the check frames are 0 and 6",
  "lengths": "native fxLength units where a parameter has that measure",
  "frame_rate": "the scene's, unchanged"
 },
 "deliverables": [
  {
   "id": "effect",
   "label": "editable",
   "from": "steps.wheel.fx_id",
   "note": "The kaleidoscope effect, a native effect the client can keep editing; its angle is keyed."
  }
 ],
 "review": {
  "kind": "checks"
 },
 "limits": [
  "The gradient's four colours and points are the effect's own; edit them with fx.parameter.set.",
  "Pixels are exact within one platform identity; nothing is claimed across platforms, sizes or tilings (w8-fx-families section 2).",
  "A generator computes in float exactly when its effect does (N-W8-1); the render reports every conversion to 16 bits it still makes."
 ]
})json",
    R"json({
 "id": "spin-gradient-backdrop",
 "version": 1,
 "title": "Spin gradient backdrop",
 "outcome": "The subject stands over a two-colour gradient that sweeps around a centre.",
 "category": "procedural",
 "brief": "Adds a spin gradient generator that sweeps between two colours around its centre, turns its start angle over the shot, and puts the subject over it. The subject effect already exists; the recipe adds a generator and an over effect and rewires the current output to the over.",
 "required_types": [
  "STD_iwa_SpinGradientFx",
  "overFx"
 ],
 "required_sources": [],
 "required_capabilities": {
  "tools": [
   "fx.connect",
   "fx.create",
   "fx.graph",
   "fx.parameter.set",
   "fx.parameter.set_key"
  ],
  "toolsets": [
   "core"
  ],
  "grants": [
   "draft",
   "inspect"
  ]
 },
 "preconditions": [
  "document_id names an open draft document at its current revision.",
  "source_fx_id names an effect in that document."
 ],
 "ownership": {
  "creates": [
   "spin",
   "over"
  ],
  "edits": [
   "document_id"
  ],
  "leaves_alone": "The subject effect keeps its own parameters; only the current output is reconnected to the over."
 },
 "inputs": [
  {
   "name": "document_id",
   "schema": {
    "type": "string",
    "minLength": 1
   }
  },
  {
   "name": "source_fx_id",
   "schema": {
    "type": "string",
    "minLength": 1
   }
  },
  {
   "name": "frame_count",
   "schema": {
    "type": "integer",
    "minimum": 1,
    "maximum": 10000,
    "default": 13
   }
  }
 ],
 "steps": [
  {
   "id": "graph",
   "tool": "fx.graph",
   "arguments": {
    "document_id": "${input.document_id}"
   }
  },
  {
   "id": "spin",
   "tool": "fx.create",
   "arguments": {
    "document_id": "${input.document_id}",
    "type": "STD_iwa_SpinGradientFx",
    "name": "Spin gradient",
    "frame_count": "${input.frame_count}"
   }
  },
  {
   "id": "start_colour",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.spin.fx_id}",
    "parameter": "startColor",
    "value": [
     255,
     214,
     140,
     255
    ]
   }
  },
  {
   "id": "end_colour",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.spin.fx_id}",
    "parameter": "endColor",
    "value": [
     40,
     36,
     96,
     255
    ]
   }
  },
  {
   "id": "end_angle",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.spin.fx_id}",
    "parameter": "endAngle",
    "value": 360
   }
  },
  {
   "id": "turn_start",
   "tool": "fx.parameter.set_key",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.spin.fx_id}",
    "parameter": "startAngle",
    "value": 0,
    "frame": 0
   }
  },
  {
   "id": "turn_end",
   "tool": "fx.parameter.set_key",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.spin.fx_id}",
    "parameter": "startAngle",
    "value": 90,
    "frame": 12
   }
  },
  {
   "id": "over",
   "tool": "fx.create",
   "arguments": {
    "document_id": "${input.document_id}",
    "type": "overFx",
    "name": "Subject over gradient"
   }
  },
  {
   "id": "subject",
   "tool": "fx.connect",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.over.fx_id}",
    "port": "Source1",
    "source_fx_id": "${input.source_fx_id}"
   }
  },
  {
   "id": "behind",
   "tool": "fx.connect",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.over.fx_id}",
    "port": "Source2",
    "source_fx_id": "${steps.spin.fx_id}"
   }
  },
  {
   "id": "output",
   "tool": "fx.connect",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.graph.current_output_fx_id}",
    "port": "source",
    "source_fx_id": "${steps.over.fx_id}"
   }
  }
 ],
 "controls": [
  {
   "name": "start_colour",
   "step": "spin",
   "parameter": "startColor"
  },
  {
   "name": "end_colour",
   "step": "spin",
   "parameter": "endColor"
  },
  {
   "name": "turn",
   "step": "spin",
   "parameter": "startAngle"
  }
 ],
 "seeds": [],
 "checks": [
  {
   "kind": "diagnostics_clean"
  },
  {
   "kind": "render_alpha_nonempty",
   "frames": [
    0
   ]
  },
  {
   "kind": "frames_differ",
   "frames": [
    0,
    6
   ]
  },
  {
   "kind": "reopen_pixels_equal",
   "frames": [
    0,
    6
   ]
  }
 ],
 "units": {
  "frame_origin": 0,
  "frames": "zero-based scene frames; frame_count is the length of the generator column in frames; the start angle turns from frame 0 to frame 12; the check frames are 0 and 6",
  "lengths": "native fxLength units where a parameter has that measure",
  "frame_rate": "the scene's, unchanged"
 },
 "deliverables": [
  {
   "id": "effect",
   "label": "editable",
   "from": "steps.spin.fx_id",
   "note": "The spin gradient generator, a native effect the client can keep editing; its start angle is keyed."
  }
 ],
 "review": {
  "kind": "checks"
 },
 "limits": [
  "The sweep's centre defaults to the origin; move it with fx.parameter.set on center.",
  "Pixels are exact within one platform identity; nothing is claimed across platforms, sizes or tilings (w8-fx-families section 2).",
  "A generator computes in float exactly when its effect does (N-W8-1); the render reports every conversion to 16 bits it still makes."
 ]
})json"};

}  // namespace

const AutomationFxFamily& automationFxFamilyProcedural() {
  static const AutomationFxFamily family{
      "procedural", rows(), {}, {}, {}, {std::begin(kRecipes), std::end(kRecipes)}};
  return family;
}

}  // namespace GroundzeroAutomation
