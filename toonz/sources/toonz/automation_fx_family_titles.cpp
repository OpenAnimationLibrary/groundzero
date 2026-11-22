#include "automation.h"
#include "automation_fx_kinds_titles.h"
#include "automation_fx_profile.h"
#include "automation_fx_profile_types.h"
#include "automation_text.h"

#include "tdoubleparam.h"
#include "tfx.h"
#include "tnotanimatableparam.h"
#include "tparamcontainer.h"
#include "toonz/tcolumnfx.h"
#include "toonz/txshcell.h"
#include "toonz/txshlevel.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshleveltypes.h"

#include <QFont>
#include <QFontDatabase>
#include <QFontInfo>
#include <QJsonArray>

#include <iterator>
#include <set>

// The titles family (w8-fx-families S4, fx-finishing S4): Text and Time Code
// (S4b), gradients, clouds, star glow, levels and the palette-aware effects
// (S4a; spiral is excluded: its pixels depend on the tiling, AM-W7TT-1), and
// the parameter kinds they and the particles family use
// (automation_fx_kinds_titles.cpp). None is live (rule 16 of the W7 file map).

namespace GroundzeroAutomation {
namespace {

using Float    = AutomationFxFloat;
using Platform = AutomationFxCrossPlatform;
using Row      = AutomationFxTypeProfile;

const char* const kCloudsOrder = "clouds_min_below_max";
// Upstream effects followed from a palette effect's Source before giving up.
constexpr int kMaximumSourceDepth = 256;

TDoubleParam* curve(TFx* fx, const char* name) {
  auto* result = dynamic_cast<TDoubleParam*>(fx->getParams()->getParam(name));
  if (!result)
    throw Error("NATIVE_FAILURE", "A clouds parameter is missing.",
                {{"parameter", name}});
  return result;
}

// Both curves keep linear keys, so max - min is linear between the union of
// their key frames: min < max there holds at every frame (the native divides
// by max - min, stdfx/perlinnoise.cpp).
void requireCloudsOrder(TFx* fx) {
  TDoubleParam* low  = curve(fx, "min");
  TDoubleParam* high = curve(fx, "max");
  std::set<double> frames{0};
  low->getKeyframes(frames);
  high->getKeyframes(frames);
  for (double frame : frames)
    if (!(low->getValue(frame) < high->getValue(frame)))
      throw Error("PARAMETER_CONSTRAINT",
                  "Clouds min must stay below max at every frame.",
                  {{"constraint", kCloudsOrder},
                   {"parameters", QJsonArray{"min", "max"}},
                   {"frame", frame}});
}

bool toonzLevelColumn(TLevelColumnFx* fx) {
  TXshLevelColumn* column = fx->getColumn();
  if (!column) return false;
  int first = 0, last = -1;
  column->getRange(first, last);
  for (int row = first; row <= last; ++row) {
    const TXshCell& cell = column->getCell(row);
    if (cell.isEmpty() || !cell.m_level) continue;
    const int type = cell.m_level->getType();
    if (type == TZP_XSHLEVEL || type == PLI_XSHLEVEL) return true;
  }
  return false;
}

// The family a type draws with: the Text effect's stored font, Time Code's
// hard-coded one (stdfx/iwa_timecodefx.cpp). requested is false for a type
// that draws no font.
struct DrawnFont final {
  bool requested = false;
  bool stored    = false;
  // Whether the stored font names its style; a font without a style name
  // (the native Text default) lets the host pick the face by weight and slant.
  bool namedStyle = false;
  QFont font;
  QString family;
  QString style;
};

DrawnFont drawnFont(TFx* fx) {
  DrawnFont result;
  if (auto* param =
          dynamic_cast<TFontParam*>(fx->getParams()->getParam("font"))) {
    result.requested = true;
    result.stored    = true;
    result.font.fromString(QString::fromStdWString(param->getValue()));
    result.family     = result.font.family();
    result.namedStyle = !result.font.styleName().isEmpty();
    result.style      = result.font.styleName().isEmpty()
                            ? QFontDatabase().styleString(result.font)
                            : result.font.styleName();
    return result;
  }
  if (fx->getFxType() != "STD_iwa_TimeCodeFx") return result;
  result.requested = true;
#ifdef _WIN32
  result.font = QFont("Arial");
#else
  result.font = QFont("Helvetica");
#endif
  result.family = result.font.family();
  return result;
}

Row gradient(Row row) { return row.bound("size", 1, 1e4); }

Row periodic(Row row) {
  return row.bound("period", 0.01, 1e5)
      .bound("count", 0, 1000)
      .bound("cycle", 0, 1e5)
      .dependsOn("time");
}

// Four streaks of 2 * length + 1 taps per pixel (stdfx/starglowfx.cpp).
Row starGlow(Row row) {
  row.bound("gain", 0, 100)
      .bound("rotation", -3600, 3600)
      .extent("highlightRadius", 0, 64, 1, 1024);
  for (const char* length :
       {"verticalLength", "horizontalLength", "diagonalLength"})
    row.extent(length, 0, 64, 1, 1024);
  return row;
}

Row levels(Row row) {
  for (const char* gamma :
       {"gamma_rgb", "gamma_r", "gamma_g", "gamma_b", "gamma_m"})
    row.bound(gamma, 0.1, 10);
  return row;
}

// Palette-aware types compute nothing themselves: they hand render data to a
// Toonz raster or vector level column (toonzlib/tcolumnfx.cpp).
Row palette(Row row) {
  return row.dependsOn("palette").dependsOn("toonz_level_source");
}

// outBorder and calligraphic share sandor_fxs, which seeds the global rand()
// (calligraph.cpp): Noise is pinned to 0, and they assume one render thread.
Row sandor(Row row) {
  return palette(row).pin("Noise", 0).dependsOn("single_render_thread");
}

// fx.catalog lists the parameters of these types only when a call names them:
// the default catalog stays within its 64 KiB result (colour override alone
// has 25 parameters, star glow 24).
std::vector<Row> onRequest(std::vector<Row> rows) {
  for (Row& row : rows) row.listParametersOnRequest();
  return rows;
}

// Text and Time Code draw with the platform glyph rasterizer: a layout claim
// across hosts only (w8-fx-families section 2). Text's targetType is pinned to
// Input Text (the note columns it can read are not authored by the worker),
// and its column index, which Input Text ignores, is hidden.
Row text(Row row) {
  return row.kind("text", "text")
      .pin("targetType", 2)
      .hidden("columnIndex")
      .bound("columnIndex", 0, 1e6)
      .bound("center", -1e4, 1e4)
      .extent("width", 1, 2000, 1, 4096)
      .extent("height", 1, 2000, 1, 4096)
      .preflightCheck("missing_font")
      .dependsOn("font");
}

Row timeCode(Row row) {
  return row.bound("frameRate", 1, 240)
      .bound("startFrame", -1e6, 1e6)
      .bound("position", -1e4, 1e4)
      .extent("size", 1, 200, 1, 1024)
      .dependsOn("font")
      .dependsOn("time");
}

std::vector<Row> rows() {
  return onRequest(
      {text(Row("STD_iwa_TextFx", 1, Float::Wrapper, Platform::FontRaster)),
       timeCode(
           Row("STD_iwa_TimeCodeFx", 1, Float::Wrapper, Platform::FontRaster)),
       gradient(
           Row("STD_diamondGradientFx", 1, Float::Wrapper, Platform::Arith)),
       gradient(
           Row("STD_squareGradientFx", 1, Float::Wrapper, Platform::Arith)),
       periodic(
           Row("STD_multiLinearGradientFx", 1, Float::Wrapper, Platform::Libm))
           .bound("wave_amplitude", 0, 1e4)
           .bound("wave_frequency", -1e4, 1e4)
           .bound("wave_phase", -1e4, 1e4),
       periodic(
           Row("STD_multiRadialGradientFx", 1, Float::Wrapper, Platform::Libm)),
       Row("STD_cloudsFx", 1, Float::Wrapper, Platform::Arith)
           .bound("size", 1, 200)
           .bound("evolution", 0, 1e6)
           .constraint(kCloudsOrder)
           .dependsOn("time"),
       starGlow(Row("STD_starGlowFx", 1, Float::Float, Platform::Libm)),
       levels(Row("STD_adjustLevelsFx", 1, Float::Float, Platform::Arith)),
       palette(Row("STD_colourOverrideFx", 1, Float::Palette, Platform::Arith)),
       sandor(Row("STD_outBorderFx", 1, Float::Palette, Platform::Arith)),
       sandor(Row("STD_calligraphicFx", 1, Float::Palette, Platform::Arith))
           .kind("Color_Index", "style_index_list"),
       palette(Row("STD_paletteFilterFx", 1, Float::Palette, Platform::Arith))
           .kind("indexes", "style_index_list")
           .dependsOn("single_render_thread")});
}

// Recipe documents (grammar in automation_fx_recipes.cpp).
const char* const kRecipes[] = {
    R"json({
 "id": "title-card",
 "version": 1,
 "title": "Title card",
 "outcome": "A line of title text stands over the shot in an installed font.",
 "category": "titles",
 "brief": "Adds a Text generator column with the given text and font and composites it over the source. The text is fitted into its box, never larger than the font's pixel size. Fonts are never files: the family and style must already be installed (text.fonts lists them). The source effect already exists; the recipe adds a Text generator and an over effect and rewires the current output to the over.",
 "required_types": [
  "STD_iwa_TextFx",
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
  "source_fx_id names an effect in that document.",
  "font_family and font_style name a family and style text.fonts lists on the worker host."
 ],
 "ownership": {
  "creates": [
   "title",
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
   "name": "text",
   "schema": {
    "type": "string",
    "minLength": 1,
    "maxLength": 1000,
    "default": "Chapter One"
   }
  },
  {
   "name": "font_family",
   "schema": {
    "type": "string",
    "minLength": 1,
    "default": "Helvetica"
   }
  },
  {
   "name": "font_style",
   "schema": {
    "type": "string",
    "minLength": 1,
    "default": "Regular"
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
   "id": "title",
   "tool": "fx.create",
   "arguments": {
    "document_id": "${input.document_id}",
    "type": "STD_iwa_TextFx",
    "name": "Title card"
   }
  },
  {
   "id": "words",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.title.fx_id}",
    "parameter": "text",
    "value": "${input.text}"
   }
  },
  {
   "id": "font",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.title.fx_id}",
    "parameter": "font",
    "value": {
     "family": "${input.font_family}",
     "style": "${input.font_style}",
     "pixel_size": 48
    }
   }
  },
  {
   "id": "width",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.title.fx_id}",
    "parameter": "width",
    "value": 20
   }
  },
  {
   "id": "height",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.title.fx_id}",
    "parameter": "height",
    "value": 8
   }
  },
  {
   "id": "colour",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.title.fx_id}",
    "parameter": "textColor",
    "value": [255, 255, 255, 255]
   }
  },
  {
   "id": "over",
   "tool": "fx.create",
   "arguments": {
    "document_id": "${input.document_id}",
    "type": "overFx",
    "name": "Title over shot"
   }
  },
  {
   "id": "up",
   "tool": "fx.connect",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.over.fx_id}",
    "port": "Source1",
    "source_fx_id": "${steps.title.fx_id}"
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
   "name": "box_width",
   "step": "title",
   "parameter": "width"
  },
  {
   "name": "words",
   "step": "title",
   "parameter": "text"
  },
  {
   "name": "font",
   "step": "title",
   "parameter": "font"
  },
  {
   "name": "placement",
   "step": "title",
   "parameter": "center"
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
   "kind": "reopen_pixels_equal",
   "frames": [
    0
   ]
  }
 ],
 "units": {
  "frame_origin": 0,
  "frames": "zero-based scene frames; the check frame is 0",
  "lengths": "native fxLength units for the box and its centre; the font size is in pixels at the camera's resolution",
  "frame_rate": "the scene's, unchanged"
 },
 "deliverables": [
  {
   "id": "effect",
   "label": "editable",
   "from": "steps.title.fx_id",
   "note": "The Text generator, a native effect the client can keep editing: its text, font, box and colours."
  }
 ],
 "review": {
  "kind": "checks"
 },
 "limits": [
  "Glyphs come from the host's font rasterizer: the layout, not the pixels, is comparable across hosts (w8-fx-families section 2).",
  "A package records the font's family and style, never the font file; a host without them refuses the render (missing_font)."
 ]
})json",
    R"json({
 "id": "timecode-burn-in",
 "version": 1,
 "title": "Timecode burn-in",
 "outcome": "Every frame carries its timecode over the shot.",
 "category": "titles",
 "brief": "Adds a Time Code generator column counting from the given start frame at the given rate and composites it over the source. Time Code draws with a fixed platform family (Helvetica, Arial on Windows); fx.graph reports FONT_SUBSTITUTED where the host draws another. The source effect already exists; the recipe adds a Time Code generator and an over effect and rewires the current output to the over.",
 "required_types": [
  "STD_iwa_TimeCodeFx",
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
   "timecode",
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
   "name": "frame_rate",
   "schema": {
    "type": "integer",
    "minimum": 1,
    "maximum": 240,
    "default": 24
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
   "id": "timecode",
   "tool": "fx.create",
   "arguments": {
    "document_id": "${input.document_id}",
    "type": "STD_iwa_TimeCodeFx",
    "name": "Timecode burn-in"
   }
  },
  {
   "id": "rate",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.timecode.fx_id}",
    "parameter": "frameRate",
    "value": "${input.frame_rate}"
   }
  },
  {
   "id": "box",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.timecode.fx_id}",
    "parameter": "showBox",
    "value": true
   }
  },
  {
   "id": "over",
   "tool": "fx.create",
   "arguments": {
    "document_id": "${input.document_id}",
    "type": "overFx",
    "name": "Timecode over shot"
   }
  },
  {
   "id": "up",
   "tool": "fx.connect",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.over.fx_id}",
    "port": "Source1",
    "source_fx_id": "${steps.timecode.fx_id}"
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
   "name": "size",
   "step": "timecode",
   "parameter": "size"
  },
  {
   "name": "start_frame",
   "step": "timecode",
   "parameter": "startFrame"
  },
  {
   "name": "placement",
   "step": "timecode",
   "parameter": "position"
  }
 ],
 "seeds": [],
 "checks": [
  {
   "kind": "diagnostics_clean"
  },
  {
   "kind": "frames_differ",
   "frames": [
    0,
    1
   ]
  },
  {
   "kind": "reopen_pixels_equal",
   "frames": [
    0,
    1
   ]
  }
 ],
 "units": {
  "frame_origin": 0,
  "frames": "zero-based scene frames; the check frames are 0 and 1, whose timecodes differ",
  "lengths": "native fxLength units for the size and position",
  "frame_rate": "frame_rate sets the timecode's rate; the scene's own rate is unchanged"
 },
 "deliverables": [
  {
   "id": "effect",
   "label": "editable",
   "from": "steps.timecode.fx_id",
   "note": "The Time Code generator, a native effect the client can keep editing: rate, start frame, display type, size, position and colours."
  }
 ],
 "review": {
  "kind": "checks"
 },
 "limits": [
  "The family is fixed by the effect; a host without it substitutes another and fx.graph says so (FONT_SUBSTITUTED). Only the layout is comparable across hosts."
 ]
})json",
    R"json({
 "id": "spectrum-backdrop",
 "version": 1,
 "title": "Spectrum backdrop",
 "outcome": "The subject stands over a soft multi-colour radial backdrop.",
 "category": "background",
 "brief": "Adds a radial spectrum gradient column as a backdrop and composites the subject over it. The spectrum's stops set the colours from the centre outwards. The subject effect already exists; the recipe adds a generator and an over effect and rewires the current output to the over.",
 "required_types": [
  "STD_multiRadialGradientFx",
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
   "backdrop",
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
   "id": "backdrop",
   "tool": "fx.create",
   "arguments": {
    "document_id": "${input.document_id}",
    "type": "STD_multiRadialGradientFx",
    "name": "Spectrum backdrop"
   }
  },
  {
   "id": "period",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.backdrop.fx_id}",
    "parameter": "period",
    "value": 60
   }
  },
  {
   "id": "colors",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.backdrop.fx_id}",
    "parameter": "colors",
    "value": [
     {
      "position": 0,
      "color": [255, 214, 140, 255]
     },
     {
      "position": 0.5,
      "color": [214, 96, 120, 255]
     },
     {
      "position": 1,
      "color": [40, 36, 96, 255]
     }
    ]
   }
  },
  {
   "id": "over",
   "tool": "fx.create",
   "arguments": {
    "document_id": "${input.document_id}",
    "type": "overFx",
    "name": "Subject over backdrop"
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
    "source_fx_id": "${steps.backdrop.fx_id}"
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
   "name": "ring_width",
   "step": "backdrop",
   "parameter": "period"
  },
  {
   "name": "colours",
   "step": "backdrop",
   "parameter": "colors"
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
   "kind": "reopen_pixels_equal",
   "frames": [
    0
   ]
  }
 ],
 "units": {
  "frame_origin": 0,
  "frames": "zero-based scene frames; the check frame is 0",
  "lengths": "native fxLength units where a parameter has that measure",
  "frame_rate": "the scene's, unchanged"
 },
 "deliverables": [
  {
   "id": "effect",
   "label": "editable",
   "from": "steps.backdrop.fx_id",
   "note": "The backdrop generator, a native effect the client can keep editing; its spectrum is static (2 to 16 stops)."
  }
 ],
 "review": {
  "kind": "checks"
 },
 "limits": [
  "A spectrum takes no keys: to change colours over time, cross-fade two backdrops instead.",
  "Generators compute in 16 bits in a float pipeline until the zerary float change N-W8-1 lands; the render reports the conversion."
 ]
})json",
    R"json({
 "id": "palette-recolor",
 "version": 1,
 "title": "Palette recolor",
 "outcome": "One palette style of a Toonz level is drawn in another colour, without editing the palette.",
 "category": "color",
 "brief": "Adds a colour override after a Toonz raster or vector level column: the chosen style is drawn in the new colour at render time, and the level and its palette are left as they are. On any other source the override passes the image through unchanged and fx.graph reports TOONZ_LEVEL_SOURCE_REQUIRED. The level column already exists; the recipe adds one effect and rewires the current output to it.",
 "required_types": [
  "STD_colourOverrideFx"
 ],
 "required_sources": [
  {
   "input": "source_fx_id",
   "kind": "toonz_level_column"
  }
 ],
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
  "source_fx_id names the column effect of a Toonz raster or vector level column in that document."
 ],
 "ownership": {
  "creates": [
   "recolor"
  ],
  "edits": [
   "document_id"
  ],
  "leaves_alone": "The level and its palette are not changed; only the current output is reconnected to the override."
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
   "name": "style_id",
   "schema": {
    "type": "integer",
    "minimum": 1,
    "maximum": 4095,
    "default": 1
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
   "id": "recolor",
   "tool": "fx.create",
   "arguments": {
    "document_id": "${input.document_id}",
    "type": "STD_colourOverrideFx",
    "name": "Palette recolor"
   }
  },
  {
   "id": "source",
   "tool": "fx.connect",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.recolor.fx_id}",
    "port": "Source",
    "source_fx_id": "${input.source_fx_id}"
   }
  },
  {
   "id": "style",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.recolor.fx_id}",
    "parameter": "style1",
    "value": "${input.style_id}"
   }
  },
  {
   "id": "color",
   "tool": "fx.parameter.set",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.recolor.fx_id}",
    "parameter": "color1",
    "value": [40, 180, 255, 255]
   }
  },
  {
   "id": "output",
   "tool": "fx.connect",
   "arguments": {
    "document_id": "${input.document_id}",
    "fx_id": "${steps.graph.current_output_fx_id}",
    "port": "source",
    "source_fx_id": "${steps.recolor.fx_id}"
   }
  }
 ],
 "controls": [
  {
   "name": "new_colour",
   "step": "recolor",
   "parameter": "color1"
  },
  {
   "name": "strength",
   "step": "recolor",
   "parameter": "globalIntensity"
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
   "kind": "reopen_pixels_equal",
   "frames": [
    0
   ]
  }
 ],
 "units": {
  "frame_origin": 0,
  "frames": "zero-based scene frames; the check frame is 0",
  "lengths": "none",
  "frame_rate": "the scene's, unchanged"
 },
 "deliverables": [
  {
   "id": "effect",
   "label": "editable",
   "from": "steps.recolor.fx_id",
   "note": "The colour override, a native effect the client can keep editing: up to eight styles, each with its colour and mode."
  }
 ],
 "review": {
  "kind": "checks"
 },
 "limits": [
  "Acts only on Toonz raster and vector levels; full-colour and generated images pass through unchanged (TOONZ_LEVEL_SOURCE_REQUIRED).",
  "The override is applied at render time; the palette file is not changed."
 ]
})json"};

}  // namespace

QJsonObject automationFxMissingFont(TFx* fx) {
  const DrawnFont drawn = drawnFont(fx);
  if (!drawn.stored) return {};
  const QString field = automationFontUnavailable(drawn.family, drawn.style);
  if (field.isEmpty() || (field == "style" && !drawn.namedStyle)) return {};
  return {{"family", drawn.family}, {"style", drawn.style}, {"field", field}};
}

QJsonArray automationFxFontDiagnostics(TFx* fx) {
  const DrawnFont drawn = drawnFont(fx);
  if (!drawn.requested) return {};
  const QJsonObject missing = automationFxMissingFont(fx);
  if (!missing.isEmpty())
    return {QJsonObject{
        {"code", "FONT_UNAVAILABLE"},
        {"message", QString("The font %1 %2 is not installed on this host; "
                            "renders are refused (missing_font) until "
                            "fx.parameter.set names an installed font.")
                        .arg(drawn.family, drawn.style)}}};
  const QString resolved = QFontInfo(drawn.font).family();
  if (resolved == drawn.family) return {};
  return {QJsonObject{
      {"code", "FONT_SUBSTITUTED"},
      {"message", QString("The effect asks for %1; this host draws it with "
                          "%2, so the layout can differ on another host.")
                      .arg(drawn.family, resolved)}}};
}

bool automationFxToonzLevelSourceReached(TFx* fx) {
  TFx* current = fx;
  for (int depth = 0; depth < kMaximumSourceDepth; ++depth) {
    if (current->getInputPortCount() == 0) return false;
    TFx* source = current->getInputPort(0)->getFx();
    if (!source) return false;
    if (auto* column = dynamic_cast<TLevelColumnFx*>(source))
      return toonzLevelColumn(column);
    current = source;
  }
  return false;
}

const AutomationFxFamily& automationFxFamilyTitles() {
  static const AutomationFxFamily family{
      "titles",
      rows(),
      {{kCloudsOrder,
        "Clouds min stays below max at every frame.",
        {"min", "max"},
        {"min", "max"},
        requireCloudsOrder}},
      {},
      automationFxTitleKinds(),
      {std::begin(kRecipes), std::end(kRecipes)}};
  return family;
}

}  // namespace GroundzeroAutomation
