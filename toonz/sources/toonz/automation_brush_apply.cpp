#include "automation_brush_preset.h"
#include "automation_drawing.h"
#include "automation_drawing_common.h"

#include "tcolorstyles.h"
#include "tpalette.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

namespace GroundzeroAutomation {
using namespace DrawingCommon;

namespace {

constexpr int kSolidTag = 3;  // TSolidColorStyle

QString nameAt(int index, const QStringList& names) {
  return index >= 0 && index < names.size() ? names[index] : names.first();
}

// The preset's settings in the shape brush.stroke takes them. Options a
// preset does not store keep the editor's defaults and are named in
// "defaults".
QJsonObject vectorBrush(const QJsonObject& p, int style) {
  return {
      {"engine", "vector"},
      {"style_id", style},
      {"size", p.value("size")},
      {"accuracy", p.value("accuracy")},
      {"smooth", p.value("smooth")},
      {"pressure_sensitivity", p.value("pressure_sensitivity")},
      {"break_sharp_angles", p.value("break_sharp_angles")},
      {"fluid_width", p.value("fluid_width")},
      {"cap", nameAt(p.value("cap").toInt(), {"butt", "round", "projecting"})},
      {"join", nameAt(p.value("join").toInt(), {"miter", "round", "bevel"})},
      {"miter_limit", p.value("miter_limit")},
      {"paint_mode", nameAt(p.value("paint_mode").toInt(),
                            {"normal", "paint_fills", "paint_behind",
                             "paint_inside", "paint_selection"})},
      {"draw_order", nameAt(p.value("draw_order").toInt(),
                            {"over_all", "under_all", "palette_order"})},
      {"auto_close", false},
      {"auto_fill", false},
      {"auto_group", false},
      {"art_layer", "off"},
      {"fitting", QJsonObject{{"pixel_size", 1}}}};
}

QJsonObject rasterBrush(const QString& engine, const QJsonObject& p, int style,
                        const TPixel32& color) {
  const QJsonObject size = p.value("size").toObject();
  if (engine == "toonz_raster")
    return {{"engine", engine},
            {"style_id", style},
            {"size", size},
            {"hardness", qRound(p.value("hardness").toDouble())},
            {"smooth", p.value("smooth")},
            {"pencil", p.value("pencil")},
            {"pressure_sensitivity", p.value("pressure_sensitivity")},
            {"draw_order", nameAt(p.value("draw_order").toInt(),
                                  {"over_all", "under_all", "palette_order"})},
            {"lock_alpha", p.value("modifier_lock_alpha")}};
  return {{"engine", engine},
          {"color", colorJson(color)},
          {"size", QJsonObject{{"min", qRound(size.value("min").toDouble())},
                               {"max", qRound(size.value("max").toDouble())}}},
          {"hardness", qRound(p.value("hardness").toDouble())},
          {"opacity", p.value("opacity")},
          {"pressure_sensitivity", p.value("pressure_sensitivity")},
          {"lock_alpha", p.value("modifier_lock_alpha")}};
}

// Snapshot kinds outside the persistence profile bring file references
// into documents (D-DT-15).
void requireAdmittedSnapshot(const QJsonObject& record) {
  const QJsonObject style = record.value("style").toObject();
  if (style.value("present").toBool() &&
      style.value("tag").toInt() != kSolidTag)
    throw Error("unsupported_style",
                "The preset's style kind is not admitted in documents",
                {{"kind", style.value("tag").toInt()}});
}

bool solid(const TColorStyle* style) {
  return style && style->getTagId() == kSolidTag;
}

// The lowest solid style of the palette other than 0: native matching
// ignores colours (brushpresetbridge.cpp).
int matchingStyle(TPalette* palette) {
  for (int id = 1; id < palette->getStyleCount(); ++id)
    if (solid(palette->getStyle(id))) return id;
  return -1;
}

int createStyle(Context& context, const QJsonObject& params,
                const QJsonObject& target) {
  return executeDrawing(context, "palette.create_style",
                        {{"document_id", params.value("document_id")},
                         {"level_id", params.value("level_id")},
                         {"name", target.value("name")},
                         {"color", target.value("color")}})
      .toObject()
      .value("style_id")
      .toInt();
}

QJsonObject applyPreset(Context& context, Document& document,
                        const QJsonObject& params) {
  const QJsonObject record =
      executeBrushPreset(context, "brush.preset.inspect",
                         {{"root", params.value("root")},
                          {"engine", params.value("engine")},
                          {"name", params.value("name")},
                          {"occurrence", params.value("occurrence").toInt(1)}})
          .toObject();
  if (record.value("record_digest") != params.value("record_digest"))
    throw Error("stale_target", "The preset changed; inspect it again.",
                {{"record_digest", record.value("record_digest")}});
  requireAdmittedSnapshot(record);
  TXshSimpleLevel* level = simpleLevel(document, params);
  const QString engine   = params.value("engine").toString();
  if ((engine == "vector") != (level->getType() == PLI_XSHLEVEL) ||
      (engine == "fullcolor") != (level->getType() == OVL_XSHLEVEL))
    throw Error("unsupported_type",
                "The preset's engine does not paint this level",
                {{"engine", engine}});
  const QJsonObject target = params.value("target").toObject();
  const QString kind       = target.value("kind").toString();
  QString action;
  int style       = 0;
  TPixel32 colour = TPixel32::Black;
  if (engine == "fullcolor") {
    // A full-colour level has no palette: the brush takes a colour.
    if (kind != "create_style")
      throw Error("invalid_params",
                  "A full-colour preset takes target create_style for its "
                  "colour; no style is made",
                  {{"reason", "no_palette"}});
    colour = color(target.value("color").toObject(), false);
    action = "colour_only";
  } else {
    TPalette* palette = paletteFor(level, true);
    if (kind == "overwrite_style") {
      style = target.value("style_id").toInt();
      const TColorStyle* current =
          style < palette->getStyleCount() ? palette->getStyle(style) : nullptr;
      if (!solid(current))
        throw Error("unsupported_style", "Only a solid style is admitted",
                    {{"style_id", style}});
      if (palette->getKeyframeCount(style) > 0)
        throw Error("invalid_params", "An animated style is not overwritten",
                    {{"reason", "animated_style"}});
      action = "kept_style";
    } else if (kind == "match_existing") {
      style  = matchingStyle(palette);
      action = "matched";
      if (style < 0 && target.value("on_no_match") == "fail")
        throw Error("not_found", "No style of the preset's kind exists.");
      if (style < 0)
        style = createStyle(context, params, target), action = "created";
    } else {
      style  = createStyle(context, params, target);
      action = "created";
    }
    colour = palette->getStyle(style)->getMainColor();
  }
  const QJsonObject parameters = record.value("parameters").toObject();
  return {
      {"action", action},
      {"style_id", engine == "fullcolor" ? QJsonValue() : QJsonValue(style)},
      {"level_id", params.value("level_id")},
      {"brush", engine == "vector"
                    ? vectorBrush(parameters, style)
                    : rasterBrush(engine, parameters, style, colour)},
      {"defaults", engine == "vector"
                       ? QJsonArray{"auto_close", "auto_fill", "auto_group",
                                    "art_layer", "fitting"}
                       : QJsonArray()}};
}

QJsonObject targetSchema() {
  const QJsonObject color = rgbaSchema();
  // As palette.create_style takes a style name.
  const QJsonObject name{{"type", "string"},
                         {"minLength", 1},
                         {"maxLength", 128},
                         {"pattern", "^[^|\\x00][^\\x00]*$"}};
  auto shape = [](const QString& kind, const QJsonObject& properties,
                  const QStringList& required) {
    QJsonObject all = properties;
    all.insert("kind", choice({kind}));
    return QJsonObject{{"type", "object"},
                       {"additionalProperties", false},
                       {"properties", all},
                       {"required", QJsonArray::fromStringList(
                                        QStringList{"kind"} + required)}};
  };
  return {
      {"oneOf",
       QJsonArray{shape("overwrite_style",
                        {{"style_id", range(1, kMaxStyles - 1)}}, {"style_id"}),
                  shape("create_style", {{"name", name}, {"color", color}},
                        {"name", "color"}),
                  shape("match_existing",
                        {{"on_no_match", choice({"fail", "create"})},
                         {"name", name},
                         {"color", color}},
                        {"on_no_match"})}}};
}

}  // namespace

QJsonArray brushApplyOperations() {
  QJsonObject properties = target(false);
  properties.insert("root", choice({"brush_presets"}));
  properties.insert("engine", choice({"vector", "toonz_raster", "fullcolor"}));
  properties.insert("name", boundedNameSchema(256, true));
  properties.insert("occurrence", range(1, 4096));
  properties.insert("record_digest",
                    QJsonObject{{"type", "string"},
                                {"minLength", 71},
                                {"maxLength", 71},
                                {"pattern", "^sha256:[0-9a-f]{64}$"}});
  properties.insert("target", targetSchema());
  properties.insert(
      "expected_revision",
      QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 80}});
  return {operation(
      "brush.preset.apply",
      "Apply a brush preset to a level: pick the palette style it paints "
      "with (overwrite_style keeps a solid style, create_style adds one, "
      "match_existing takes the lowest solid style, as the editor matches "
      "ignoring colours) and return the preset's settings as the brush "
      "object brush.stroke or brush.stroke.raster takes, with the options a "
      "preset does not store listed in defaults. Style kinds other than "
      "solid colours are unsupported_style.",
      properties,
      {"document_id", "expected_revision", "operation_id", "level_id", "root",
       "engine", "name", "record_digest", "target"},
      true)};
}

QJsonValue executeBrushApply(Context& context, const QString& method,
                             const QJsonObject& params) {
  if (method != "brush.preset.apply")
    throw Error("method_not_found",
                "Unknown brush preset operation: " + method);
  return applyPreset(
      context, context.document(requiredString(params, "document_id")), params);
}

}  // namespace GroundzeroAutomation
