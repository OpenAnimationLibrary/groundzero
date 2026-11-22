#include "automation.h"
#include "automation_fx_profile_types.h"

#include "tdoubleparam.h"
#include "tfx.h"
#include "tparamcontainer.h"

#include <QJsonArray>

#include <algorithm>
#include <cmath>
#include <set>

// The cel, comic and print finishing family (w8-fx-families S2, fx-finishing
// S2): fourteen types, seven of them seeded with a stateless hash of seed,
// position and quantized time; the boundary blur support constraint; four
// recipes. None is live (rule 16 of the W7 file map).

namespace GroundzeroAutomation {
namespace {

using Float    = AutomationFxFloat;
using Platform = AutomationFxCrossPlatform;
using Row      = AutomationFxTypeProfile;

const char* const kBoundarySupport = "boundary_blur_support";
// amount * max(rounded repeats, 1) at every frame; the native support is
// ceil(amount) * repeats pixels per render unit (celboundaryblurfx.cpp).
constexpr double kBoundarySupportLimit = 128;

TDoubleParam* curve(TFx* fx, const char* name) {
  auto* result = dynamic_cast<TDoubleParam*>(fx->getParams()->getParam(name));
  if (!result)
    throw Error("NATIVE_FAILURE", "A boundary blur parameter is missing.",
                {{"parameter", name}});
  return result;
}

void supportViolated(double frame) {
  throw Error("PARAMETER_CONSTRAINT",
              "Boundary blur amount times max(repeats, 1), repeats rounded "
              "as the effect rounds it, must stay at most 128 at every "
              "frame.",
              {{"constraint", kBoundarySupport},
               {"parameters", QJsonArray{"amount", "repeats"}},
               {"frame", frame}});
}

// The native rounds repeats to the nearest integer (celboundaryblurfx.cpp).
double nativeRepeats(double repeats) {
  return std::max(1.0, std::floor(repeats + 0.5));
}

// Both curves are linear between the union of their key frames, so on each
// segment amount and the rounded repeats are largest at an end: their
// product there bounds the support at every frame of the segment.
void requireSegmentSupport(TDoubleParam* amount, TDoubleParam* repeats,
                           double from, double to) {
  const double largestAmount =
      std::max(amount->getValue(from), amount->getValue(to));
  const double largestRepeats = std::max(nativeRepeats(repeats->getValue(from)),
                                         nativeRepeats(repeats->getValue(to)));
  if (largestAmount * largestRepeats > kBoundarySupportLimit)
    supportViolated(from);
}

void requireBoundarySupport(TFx* fx) {
  TDoubleParam* amount  = curve(fx, "amount");
  TDoubleParam* repeats = curve(fx, "repeats");
  std::set<double> frames;
  for (TDoubleParam* param : {amount, repeats}) {
    std::set<double> keys;
    param->getKeyframes(keys);
    frames.insert(keys.begin(), keys.end());
  }
  if (frames.empty()) frames.insert(0);
  if (frames.size() == 1) {
    requireSegmentSupport(amount, repeats, *frames.begin(), *frames.begin());
    return;
  }
  double from = *frames.begin();
  for (double frame : frames) {
    if (frame == from) continue;
    requireSegmentSupport(amount, repeats, from, frame);
    from = frame;
  }
}

// A seeded type: replayed from its seed (and hold) by a stateless hash.
Row seeded(Row row) { return row.seed("seed").replay("seeded_stateless"); }

// Comic line generators share their parameters (comiclinesfx.h). Lines and
// the tile width bound the per-pixel cost: probe P-W8-5 rendered 2048 x 2048
// with tile, width 8 and 2000 lines in more than 90 s, with width 64 and 500
// lines in 13 s (records/w7-probes/finishing.md).
Row lines(Row row) {
  return seeded(row)
      .hold("hold")
      .bound("lines", 0, 500)
      .extent("thickness", 0, 200, 1, 1024)
      .extent("waveAmplitude", 0, 200, 1, 1024)
      .bound("wavePhase", -1e6, 1e6)
      .dependsOn("hold");
}

// Edge lines pad by the gap and by half of each rule's weight.
Row edgeLines(Row row) {
  row.extent("gap", 0, 16, 1, 1024);
  for (const char* weight :
       {"weight001", "weight002", "weight003", "weight004", "weight005",
        "weight006", "weight007", "weight008"})
    row.extent(weight, 0, 64, 0.5, 1024);
  return row;
}

// Print process offsets each ink plate.
Row platesOffset(Row row) {
  for (const char* offset :
       {"offsetCyanX", "offsetCyanY", "offsetMagentaX", "offsetMagentaY",
        "offsetYellowX", "offsetYellowY", "offsetBlackX", "offsetBlackY"})
    row.extent(offset, -64, 64, 1, 1024);
  return row;
}

// Dot screen: three control slots, each with a ramp of two points.
Row dotScreen(Row row) {
  row.hold("hold")
      .bound("spacing", 2, 64)
      .bound("angle", -3600, 3600)
      .bound("rotation", -3600, 3600)
      .extent("softness", 0, 10, 1, 256)
      .dependsOn("hold");
  for (const char* point : {"rampStart1", "rampEnd1", "rampStart2", "rampEnd2",
                            "rampStart3", "rampEnd3"})
    row.bound(point, -1e5, 1e5);
  return row;
}

std::vector<Row> rows() {
  return {Row("STD_celColorKeepFx", 1, Float::Float, Platform::Arith),
          Row("STD_celSmootherFx", 1, Float::Float, Platform::Arith)
              .dependsOn("whole_source_domain"),
          Row("STD_celSmoother2Fx", 1, Float::Float, Platform::Libm)
              .dependsOn("whole_source_domain"),
          seeded(Row("STD_watercolourFx", 1, Float::Float, Platform::Libm))
              .hold("hold")
              .dependsOn("hold"),
          seeded(Row("STD_celBoilFx", 1, Float::Float, Platform::Libm))
              .extent("amplitude", 0, 32, 2, 1024)
              .dependsOn("time"),
          edgeLines(Row("STD_celEdgeLinesFx", 1, Float::Float, Platform::Libm)),
          platesOffset(seeded(
              Row("STD_printProcessFx", 1, Float::Float, Platform::Libm))),
          Row("STD_celColorExpandFx", 1, Float::Float, Platform::Libm)
              .extent("radius", 0, 64, 1, 1024),
          Row("STD_celColorKeyFx", 1, Float::Float, Platform::Libm)
              .extent("thin", -64, 64, 1, 1024)
              .extent("blur", 0, 64, 1, 1024),
          Row("STD_celBoundaryBlurFx", 1, Float::Float, Platform::Arith)
              .bound("amount", 1, 64)
              .bound("repeats", 0, 4)
              .constraint(kBoundarySupport)
              .preflightCheck("boundary_blur_extent"),
          seeded(Row("STD_flowDisplaceFx", 1, Float::Float, Platform::Libm))
              .extent("strength", -128, 128, 1, 1024)
              .extent("noiseAmplitude", 0, 64, 1.5, 1024)
              .dependsOn("time"),
          dotScreen(
              seeded(Row("STD_dotScreenFx", 1, Float::Float, Platform::Libm))),
          lines(Row("STD_motionLinesFx", 1, Float::Wrapper, Platform::Libm))
              .bound("start", -1e5, 1e5)
              .bound("end", -1e5, 1e5)
              .bound("width", 64, 1e5),
          lines(Row("STD_burstLinesFx", 1, Float::Wrapper, Platform::Libm))
              .bound("center", -1e5, 1e5)};
}

// Recipe documents (grammar in automation_fx_recipes.cpp). Each lists its
// seeds: the input that sets the seed parameter of a step's effect.
const char* const kRecipes[] = {
    R"json({
 "id": "cel-edge-boil",
 "version": 1,
 "title": "Cel edge boil",
 "outcome": "The source's ink edges are redrawn as lines that boil from frame to frame.",
 "category": "cel_finishing",
 "brief": "Draws edge lines where the source's colors meet, then makes them boil: a seeded, hand-drawn wobble that changes on every frame and repeats exactly for the same seed. The source effect already exists; the recipe adds two effects and rewires the current output to the boil.",
 "required_types": [
  "STD_celEdgeLinesFx",
  "STD_celBoilFx"
 ],
 "required_sources": [],
 "required_capabilities": {
  "tools": [
   "fx.connect",
   "fx.create",
   "fx.graph",
   "fx.parameter.set"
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
   "edges",
   "boil"
  ],
  "edits": [
   "document_id"
  ],
  "leaves_alone": "The source effect keeps its own parameters; only the current output is reconnected to the boil."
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
   "name": "seed",
   "schema": {
    "type": "integer",
    "minimum": 0,
    "maximum": 100000,
    "default": 7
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
   "id": "edges",
   "tool": "fx.create",
   "arguments": {
    "document_id": "${input.document_id}",
    "type": "STD_celEdgeLinesFx",
    "name": "Edge lines"
   }
  },
  {
   "id": "source",
   "tool": "fx.connect",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.edges.fx_id}",
    "port": "Source",
    "source_fx_id": "${input.source_fx_id}"
   }
  },
  {
   "id": "boil",
   "tool": "fx.create",
   "arguments": {
    "document_id": "${input.document_id}",
    "type": "STD_celBoilFx",
    "name": "Line boil"
   }
  },
  {
   "id": "lines",
   "tool": "fx.connect",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.boil.fx_id}",
    "port": "Source",
    "source_fx_id": "${steps.edges.fx_id}"
   }
  },
  {
   "id": "amplitude",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.boil.fx_id}",
    "parameter": "amplitude",
    "value": 3
   }
  },
  {
   "id": "seeded",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.boil.fx_id}",
    "parameter": "seed",
    "value": "${input.seed}"
   }
  },
  {
   "id": "output",
   "tool": "fx.connect",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.graph.current_output_fx_id}",
    "port": "source",
    "source_fx_id": "${steps.boil.fx_id}"
   }
  }
 ],
 "controls": [
  {
   "name": "wobble",
   "step": "boil",
   "parameter": "amplitude"
  },
  {
   "name": "line_gap",
   "step": "edges",
   "parameter": "gap"
  },
  {
   "name": "cycle",
   "step": "boil",
   "parameter": "cycle"
  }
 ],
 "seeds": [
  {
   "name": "seed",
   "input": "seed",
   "step": "boil",
   "parameter": "seed",
   "default": 7
  }
 ],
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
    2
   ]
  },
  {
   "kind": "reopen_pixels_equal",
   "frames": [
    0,
    2
   ]
  }
 ],
 "units": {
  "frame_origin": 0,
  "frames": "zero-based scene frames; the check frames are 0 and 2; the boil changes every cycle frames (2 by default)",
  "lengths": "native fxLength units where a parameter has that measure",
  "frame_rate": "the scene's, unchanged"
 },
 "deliverables": [
  {
   "id": "effect",
   "label": "editable",
   "from": "steps.boil.fx_id",
   "note": "The boil effect, a native effect the client can keep editing; its seed is recorded in the render's fx_provenance."
  }
 ],
 "review": {
  "kind": "checks"
 },
 "limits": [
  "The same seed and the same request give equal pixels on one platform identity; a different seed gives a different pattern. Nothing is claimed across platforms, sizes or tilings (w8-fx-families section 2)."
 ]
})json",
    R"json({
 "id": "comic-speed-lines",
 "version": 1,
 "title": "Comic speed lines",
 "outcome": "Seeded speed lines streak across the shot over the source.",
 "category": "stylization",
 "brief": "Adds a speed-lines generator column and composites its lines over the source. The lines are placed by a seed, so the same seed redraws the same lines. The source effect already exists; the recipe adds a generator and an over effect and rewires the current output to the over.",
 "required_types": [
  "STD_motionLinesFx",
  "overFx"
 ],
 "required_sources": [],
 "required_capabilities": {
  "tools": [
   "fx.connect",
   "fx.create",
   "fx.graph",
   "fx.parameter.set"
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
   "lines",
   "over"
  ],
  "edits": [
   "document_id"
  ],
  "leaves_alone": "The source effect keeps its own parameters; only the current output is reconnected to the over."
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
   "name": "seed",
   "schema": {
    "type": "integer",
    "minimum": 0,
    "maximum": 100000,
    "default": 11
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
   "id": "lines",
   "tool": "fx.create",
   "arguments": {
    "document_id": "${input.document_id}",
    "type": "STD_motionLinesFx",
    "name": "Speed lines",
    "frame_count": "${input.frame_count}"
   }
  },
  {
   "id": "count",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.lines.fx_id}",
    "parameter": "lines",
    "value": 40
   }
  },
  {
   "id": "seeded",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.lines.fx_id}",
    "parameter": "seed",
    "value": "${input.seed}"
   }
  },
  {
   "id": "over",
   "tool": "fx.create",
   "arguments": {
    "document_id": "${input.document_id}",
    "type": "overFx",
    "name": "Speed lines over"
   }
  },
  {
   "id": "up",
   "tool": "fx.connect",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.over.fx_id}",
    "port": "Source1",
    "source_fx_id": "${steps.lines.fx_id}"
   }
  },
  {
   "id": "down",
   "tool": "fx.connect",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.over.fx_id}",
    "port": "Source2",
    "source_fx_id": "${input.source_fx_id}"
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
   "name": "thickness",
   "step": "lines",
   "parameter": "thickness"
  },
  {
   "name": "count",
   "step": "lines",
   "parameter": "lines"
  },
  {
   "name": "length",
   "step": "lines",
   "parameter": "length"
  }
 ],
 "seeds": [
  {
   "name": "seed",
   "input": "seed",
   "step": "lines",
   "parameter": "seed",
   "default": 11
  }
 ],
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
   "kind": "reopen_pixels_equal",
   "frames": [
    0
   ]
  }
 ],
 "units": {
  "frame_origin": 0,
  "frames": "zero-based scene frames; frame_count is the length of the generator column in frames; the check frame is 0",
  "lengths": "native fxLength units where a parameter has that measure",
  "frame_rate": "the scene's, unchanged"
 },
 "deliverables": [
  {
   "id": "effect",
   "label": "editable",
   "from": "steps.lines.fx_id",
   "note": "The speed-lines generator, a native effect the client can keep editing; its seed is recorded in the render's fx_provenance."
  }
 ],
 "review": {
  "kind": "checks"
 },
 "limits": [
  "The same seed and the same request give equal pixels on one platform identity; a different seed gives a different pattern. Nothing is claimed across platforms, sizes or tilings (w8-fx-families section 2)."
 ]
})json",
    R"json({
 "id": "halftone-print",
 "version": 1,
 "title": "Halftone print",
 "outcome": "The source is printed as CMYK halftone dots with a static paper grain.",
 "category": "stylization",
 "brief": "Separates the source into cyan, magenta, yellow and black halftone screens and adds a seeded paper grain that stays still over time. The source effect already exists; the recipe adds one effect and rewires the current output to it.",
 "required_types": [
  "STD_printProcessFx"
 ],
 "required_sources": [],
 "required_capabilities": {
  "tools": [
   "fx.connect",
   "fx.create",
   "fx.graph",
   "fx.parameter.set"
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
   "print"
  ],
  "edits": [
   "document_id"
  ],
  "leaves_alone": "The source effect keeps its own parameters; only the current output is reconnected to the print effect."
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
   "name": "seed",
   "schema": {
    "type": "integer",
    "minimum": 0,
    "maximum": 100000,
    "default": 3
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
   "id": "print",
   "tool": "fx.create",
   "arguments": {
    "document_id": "${input.document_id}",
    "type": "STD_printProcessFx",
    "name": "Halftone print"
   }
  },
  {
   "id": "source",
   "tool": "fx.connect",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.print.fx_id}",
    "port": "Source",
    "source_fx_id": "${input.source_fx_id}"
   }
  },
  {
   "id": "cells",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.print.fx_id}",
    "parameter": "cellSize",
    "value": 8
   }
  },
  {
   "id": "seeded",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.print.fx_id}",
    "parameter": "seed",
    "value": "${input.seed}"
   }
  },
  {
   "id": "output",
   "tool": "fx.connect",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.graph.current_output_fx_id}",
    "port": "source",
    "source_fx_id": "${steps.print.fx_id}"
   }
  }
 ],
 "controls": [
  {
   "name": "cell_size",
   "step": "print",
   "parameter": "cellSize"
  },
  {
   "name": "grain",
   "step": "print",
   "parameter": "grain"
  },
  {
   "name": "dot_gain",
   "step": "print",
   "parameter": "dotGain"
  }
 ],
 "seeds": [
  {
   "name": "seed",
   "input": "seed",
   "step": "print",
   "parameter": "seed",
   "default": 3
  }
 ],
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
   "kind": "frames_equal",
   "frames": [
    0,
    1
   ]
  },
  {
   "kind": "reopen_pixels_equal",
   "frames": [
    0
   ]
  }
 ],
 "units": {
  "frame_origin": 0,
  "frames": "zero-based scene frames; the check frames are 0 and 1",
  "lengths": "native fxLength units where a parameter has that measure",
  "frame_rate": "the scene's, unchanged"
 },
 "deliverables": [
  {
   "id": "effect",
   "label": "editable",
   "from": "steps.print.fx_id",
   "note": "The print effect, a native effect the client can keep editing; its seed is recorded in the render's fx_provenance."
  }
 ],
 "review": {
  "kind": "checks"
 },
 "limits": [
  "The same seed and the same request give equal pixels on one platform identity; a different seed gives a different pattern. Nothing is claimed across platforms, sizes or tilings (w8-fx-families section 2)."
 ]
})json",
    R"json({
 "id": "watercolour-wash",
 "version": 1,
 "title": "Watercolour wash",
 "outcome": "The source is painted as a watercolour wash whose texture changes every few frames.",
 "category": "cel_finishing",
 "brief": "Repaints the source as a watercolour wash with wobbling, bleeding edges and pigment granulation over a paper texture. The wash texture is seeded and held for a number of frames before it changes. The source effect already exists; the recipe adds one effect and rewires the current output to it.",
 "required_types": [
  "STD_watercolourFx"
 ],
 "required_sources": [],
 "required_capabilities": {
  "tools": [
   "fx.connect",
   "fx.create",
   "fx.graph",
   "fx.parameter.set"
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
   "wash"
  ],
  "edits": [
   "document_id"
  ],
  "leaves_alone": "The source effect keeps its own parameters; only the current output is reconnected to the wash."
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
   "name": "seed",
   "schema": {
    "type": "integer",
    "minimum": 0,
    "maximum": 100000,
    "default": 5
   }
  },
  {
   "name": "hold",
   "schema": {
    "type": "integer",
    "minimum": 1,
    "maximum": 1000,
    "default": 2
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
   "id": "wash",
   "tool": "fx.create",
   "arguments": {
    "document_id": "${input.document_id}",
    "type": "STD_watercolourFx",
    "name": "Watercolour wash"
   }
  },
  {
   "id": "source",
   "tool": "fx.connect",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.wash.fx_id}",
    "port": "Source",
    "source_fx_id": "${input.source_fx_id}"
   }
  },
  {
   "id": "seeded",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.wash.fx_id}",
    "parameter": "seed",
    "value": "${input.seed}"
   }
  },
  {
   "id": "held",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.wash.fx_id}",
    "parameter": "hold",
    "value": "${input.hold}"
   }
  },
  {
   "id": "output",
   "tool": "fx.connect",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.graph.current_output_fx_id}",
    "port": "source",
    "source_fx_id": "${steps.wash.fx_id}"
   }
  }
 ],
 "controls": [
  {
   "name": "granulation",
   "step": "wash",
   "parameter": "granulation"
  },
  {
   "name": "wobble",
   "step": "wash",
   "parameter": "wobble"
  },
  {
   "name": "hold",
   "step": "wash",
   "parameter": "hold",
   "input": "hold"
  }
 ],
 "seeds": [
  {
   "name": "seed",
   "input": "seed",
   "step": "wash",
   "parameter": "seed",
   "default": 5
  }
 ],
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
   "kind": "frames_equal",
   "frames": [
    0,
    1
   ]
  },
  {
   "kind": "frames_differ",
   "frames": [
    0,
    2
   ]
  },
  {
   "kind": "reopen_pixels_equal",
   "frames": [
    0,
    2
   ]
  }
 ],
 "units": {
  "frame_origin": 0,
  "frames": "zero-based scene frames; the wash changes every hold frames (frames 0 and 1 share a texture at hold 2)",
  "lengths": "native fxLength units where a parameter has that measure",
  "frame_rate": "the scene's, unchanged"
 },
 "deliverables": [
  {
   "id": "effect",
   "label": "editable",
   "from": "steps.wash.fx_id",
   "note": "The wash effect, a native effect the client can keep editing; its seed and hold are recorded with the render."
  }
 ],
 "review": {
  "kind": "checks"
 },
 "limits": [
  "The same seed and the same request give equal pixels on one platform identity; a different seed gives a different pattern. Nothing is claimed across platforms, sizes or tilings (w8-fx-families section 2)."
 ]
})json"};

}  // namespace

const AutomationFxFamily& automationFxFamilyCel() {
  static const AutomationFxFamily family{
      "cel",
      rows(),
      {{kBoundarySupport,
        "amount times max(repeats, 1), repeats rounded to the nearest "
        "integer, is at most 128 at every frame.",
        {"amount", "repeats"},
        {"amount", "repeats"},
        requireBoundarySupport}},
      {},
      {},
      {std::begin(kRecipes), std::end(kRecipes)}};
  return family;
}

}  // namespace GroundzeroAutomation
