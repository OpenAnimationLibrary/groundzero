#include "automation.h"
#include "automation_drawing.h"
#include "automation_drawing_analysis.h"
#include "automation_drawing_common.h"
#include "automation_drawing_digest.h"
#include "automation_hook.h"
#include "automation_level_lifecycle.h"
#include "automation_vector_geometry.h"
#include "automation_vector_fill.h"
#include "automation_meta_model.h"
#include "automation_vector_opacity.h"
#include "automation_vector_roles.h"

#include "trasterimage.h"
#include "ttoonzimage.h"
#include "tvectorimage.h"
#include "toonz/toonzscene.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <map>
#include <set>

namespace GroundzeroAutomation {
using namespace DrawingCommon;
namespace {

TImageP emptyVector(TXshSimpleLevel* level, const QJsonObject& params) {
  if (level->getType() != PLI_XSHLEVEL)
    invalid("Vector drawings require a vector level");
  if (params.contains("width") || params.contains("height") ||
      params.contains("dpi"))
    invalid("Vector drawings do not accept raster dimensions or DPI");
  requireAssetGrowth(*level->getScene(), AutomationDrawingOverheadBytes, 1);
  return TVectorImageP(new TVectorImage);
}

TImageP emptyMeta(TXshSimpleLevel* level, const QJsonObject& params) {
  if (!Meta::isMetaLevel(level)) invalid("META drawings require a META level");
  if (params.contains("width") || params.contains("height") ||
      params.contains("dpi"))
    invalid("META drawings do not accept raster dimensions or DPI");
  return Meta::drawingOf({});
}

TImageP emptyImage(Context& context, TXshSimpleLevel* level,
                   const QJsonObject& params) {
  const QString format = requiredString(params, "format");
  if (format == "vector") return emptyVector(level, params);
  if (format == "meta") return emptyMeta(level, params);
  if ((format != "rgba8" || level->getType() != OVL_XSHLEVEL) &&
      (format != "toonzRaster" || level->getType() != TZP_XSHLEVEL))
    invalid("Drawing format must match the native level type");
  const int width  = integer(params, "width", 1, 8192);
  const int height = integer(params, "height", 1, 8192);
  const double dpi = number(params, "dpi", 1.0, 2400.0);
  rasterDimensions(width, height);
  compatibleRaster(level, TDimension(width, height), dpi);
  requireAssetGrowth(*level->getScene(), automationRasterBytes(width, height),
                     1);
  TImageP image;
  if (format == "rgba8") {
    TRaster32P raster(width, height);
    raster->clear();
    TRasterImageP result(raster);
    result->setDpi(dpi, dpi);
    result->setSavebox(raster->getBounds());
    image = result;
  } else {
    TRasterCM32P raster(width, height);
    raster->fill(TPixelCM32());
    TToonzImageP result(raster, raster->getBounds());
    result->setDpi(dpi, dpi);
    image = result;
  }
  initializeRaster(context, level, TDimension(width, height), dpi);
  return image;
}

QJsonObject createDrawing(Context& context, Document& document,
                          const QJsonObject& params) {
  auto* level      = simpleLevel(document, params);
  const auto frame = frameId(params);
  validateFrameNumber(level, frame);
  if (requiredString(params, "format") == "vector")
    for (const char* name : {"width", "height", "dpi"})
      if (params.contains(name))
        invalid("A vector drawing takes no width, height or dpi");
  if (level->isFid(frame))
    throw Error("already_exists", "Drawing identity already exists");
  if (level->getFrameCount() >= 4096)
    throw Error("resource_limit", "Level already has 4096 drawings");
  const auto image = emptyImage(context, level, params);
  if (Meta::isMetaLevel(level)) {
    Meta::publishDrawing(context, level, frame, image);
    return Meta::drawingSummary(level, frame);
  }
  publish(context, level, frame, image);
  return imageSummary(level, frame);
}

QJsonObject cloneDrawing(Context& context, Document& document,
                         const QJsonObject& params) {
  auto* level            = simpleLevel(document, params);
  const auto source      = frameId(params);
  const auto destination = frameId(params, "destination_drawing_id");
  validateFrameNumber(level, destination);
  if (level->isFid(destination))
    throw Error("already_exists", "Destination drawing exists");
  if (level->getFrameCount() >= 4096)
    throw Error("resource_limit", "Level already has 4096 drawings");
  const auto image = imageFor(level, source);
  const bool meta  = Meta::isMetaLevel(level);
  if (!meta) imageFormat(image);
  requireAssetGrowth(*document.scene, automationImageBytes(image), 1);
  if (meta)
    Meta::publishDrawing(context, level, destination,
                         TImageP(image->cloneImage()));
  else
    publish(context, level, destination, TImageP(image->cloneImage()));
  auto result = meta ? Meta::drawingSummary(level, destination)
                     : imageSummary(level, destination);
  result.insert("source_hook_keys_not_copied",
                automationHookKeys(*level, source));
  return result;
}

// The drawing exposures are rewritten to: none for refuse and clear, the
// policy's drawing for remap.
TFrameId remapTarget(TXshSimpleLevel* level, const TFrameId& frame,
                     const QJsonObject& policy) {
  if (policy.value("kind").toString() != "remap") return TFrameId();
  const TFrameId target = frameId(policy, "drawing_id");
  if (target == frame)
    throw Error("invalid_params", "Remap to another drawing.",
                {{"reason", "same_drawing"}});
  if (!level->isFid(target))
    throw Error("not_found", "The remap drawing does not exist");
  return target;
}

QJsonArray topColumns(Document& document, const LevelUsage& usage) {
  QJsonArray ids;
  for (const LevelUsageColumn& column : usage.columns)
    if (!column.sheetLevel)
      ids.append(document.idForColumn(column.sheet->getColumn(column.index)));
  return ids;
}

QJsonObject removeDrawing(Context& context, Document& document,
                          const QJsonObject& params) {
  auto* level                = simpleLevel(document, params);
  const auto frame           = frameId(params);
  const QJsonObject exposure = params.value("exposure_policy").toObject();
  const QString policy = exposure.isEmpty() ? QString("refuse")
                                            : exposure.value("kind").toString();
  imageFor(level, frame);
  const TFrameId target        = remapTarget(level, frame, exposure);
  const std::set<TFrameId> one = {frame};
  const LevelUsage usage       = scanLevelUsage(document, level, &one);
  if (usage.complete && policy == "refuse" && usage.cells > 0)
    throw Error("in_use",
                "The drawing is exposed; remove its exposures first or "
                "choose clear or remap",
                {{"usage", levelUsageJson(document, usage)}});
  requireEditableUsage(document, usage);
  requireAutomationHookRemoval(document, *level, frame);
  const int hookKeys = automationHookKeys(*level, frame);
  context.markMutationStarted();
  const qint64 rewritten =
      rewriteLevelUsage(usage, policy == "remap" ? level : nullptr, target);
  level->eraseFrame(frame);
  level->setDirtyFlag(true);
  if (automationHookKeys(*level, frame) != 0)
    throw Error("native_error", "Native drawing removal kept hook keys");
  return {{"removed", frameJson(frame)},
          {"hook_keys_removed", hookKeys},
          {"exposure_policy", policy},
          {"exposures_cleared", policy == "clear" ? rewritten : 0},
          {"exposures_remapped", policy == "remap" ? rewritten : 0},
          {"columns", topColumns(document, usage)},
          {"usage", levelUsageJson(document, usage)}};
}

QJsonObject exposurePolicy() {
  auto kind = [](const char* name) {
    return QJsonObject{{"type", "string"}, {"enum", QJsonArray{name}}};
  };
  auto policy = [](const QJsonObject& properties, const QJsonArray& required) {
    return QJsonObject{{"type", "object"},
                       {"additionalProperties", false},
                       {"properties", properties},
                       {"required", required}};
  };
  return {{"oneOf", QJsonArray{policy({{"kind", kind("refuse")}}, {"kind"}),
                               policy({{"kind", kind("clear")}}, {"kind"}),
                               policy({{"kind", kind("remap")},
                                       {"drawing_id", drawingIdentity()}},
                                      {"kind", "drawing_id"})}}};
}

void drawingCatalog(QJsonArray& tools) {
  auto properties = target();
  properties.insert("format",
                    choice({"vector", "rgba8", "toonzRaster", "meta"}));
  properties.insert("width", range(1, 8192));
  properties.insert("height", range(1, 8192));
  properties.insert(
      "dpi",
      QJsonObject{{"type", "number"}, {"minimum", 1}, {"maximum", 2400}});
  tools.append(operation(
      "drawing.create",
      "Create an empty native drawing in an existing level. format vector "
      "takes drawing numbers 1..65535 and no width, height or dpi; rgba8 and "
      "toonzRaster take numbers up to 999999 and require width, height and "
      "dpi; meta makes an empty META drawing of a META level and takes no "
      "width, height or dpi.",
      properties, {"document_id", "level_id", "drawing_id", "format"}, true));
  tools.append(operation(
      "drawing.inspect",
      "Load and describe one native drawing. It returns content_digest, the "
      "canonical drawing digest v1 a saved package records and its reopen "
      "compares, and for vector drawings gap_tolerance_centi, the gap "
      "tolerance in hundredths.",
      target(), {"document_id", "level_id", "drawing_id"}));
  properties = target();
  properties.insert("destination_drawing_id", drawingIdentity());
  tools.append(operation(
      "drawing.clone", "Clone a drawing within its level without exposing it",
      properties,
      {"document_id", "level_id", "drawing_id", "destination_drawing_id"},
      true));
  properties = target();
  properties.insert("exposure_policy", exposurePolicy());
  tools.append(operation(
      "drawing.remove",
      "Remove a drawing. exposure_policy {kind: refuse} (the default) "
      "rejects a drawing that any sheet exposes; {kind: clear} blanks those "
      "exposures without shifting later cells; {kind: remap, drawing_id} "
      "shows another drawing of the same level there instead. Locked "
      "exposures refuse.",
      properties, {"document_id", "level_id", "drawing_id"}, true));
}

QJsonObject inspectDrawing(Context&, Document& document,
                           const QJsonObject& params) {
  auto* level      = simpleLevel(document, params);
  const auto frame = frameId(params);
  auto result = Meta::isMetaLevel(level) ? Meta::drawingSummary(level, frame)
                                         : imageSummary(level, frame);
  const auto image = imageFor(level, frame);
  result.insert("content_digest", drawingContentDigest(image));
  if (const TVectorImageP vector = image)
    result.insert("gap_tolerance_centi", gapToleranceCenti(*vector));
  return result;
}

}  // namespace

QJsonArray drawingOperations() {
  QJsonArray tools;
  drawingCatalog(tools);
  renumberCatalog(tools);
  vectorEditCatalog(tools);
  vectorFillCatalog(tools);
  vectorTransformCatalog(tools);
  for (const auto& tool : vectorOpacityOperations()) tools.append(tool);
  vectorGroupCatalog(tools);
  paletteCatalog(tools);
  palettePageCatalog(tools);
  paletteStyleCatalog(tools);
  rasterCatalog(tools);
  tools.append(drawingAnalysisOperation());
  return tools;
}

// Each w5-vector lane appends its catalog here (VF: vector.regions,
// vector.gap_tolerance.set; VG: vector.shape.add, vector.stroke.edit; VR:
// vector.role.set, vector.strokes.copy) and its handlers in executeDrawing.
QJsonArray vectorToolsetOperations() {
  QJsonArray tools;
  vectorGeometryCatalog(tools);
  for (const auto& tool : vectorFillToolsetOperations()) tools.append(tool);
  vectorRolesCatalog(tools);
  return tools;
}

const QSet<QString>& vectorWriteTools() {
  static const QSet<QString> names{"vector.edit",
                                   "vector.fill",
                                   "vector.transform",
                                   "vector.opacity.set",
                                   "vector.opacity.profile.set",
                                   "vector.group.create",
                                   "vector.group.remove",
                                   "vector.order.move",
                                   "vector.text.create",
                                   "vector.region.isolate_style"};
  return names;
}

QJsonValue executeDrawing(Context& context, const QString& method,
                          const QJsonObject& params) {
  auto& document = context.document(requiredString(params, "document_id"));
  static const DrawingHandlers handlers = [] {
    DrawingHandlers result{{"drawing.create", createDrawing},
                           {"drawing.inspect", inspectDrawing},
                           {"drawing.clone", cloneDrawing},
                           {"drawing.remove", removeDrawing},
                           {"drawing.analysis.submit", submitDrawingAnalysis}};
    addRenumberHandlers(result);
    addVectorEditHandlers(result);
    addVectorFillHandlers(result);
    addVectorTransformHandlers(result);
    addVectorSelectionHandlers(result);
    addVectorGroupHandlers(result);
    addVectorGeometryHandlers(result);
    addVectorRolesHandlers(result);
    addPaletteHandlers(result);
    addRasterHandlers(result);
    return result;
  }();
  const auto handler = handlers.find(method);
  if (handler == handlers.end())
    throw Error("method_not_found", "Unknown drawing operation: " + method);
  return handler->second(context, document, params);
}

}  // namespace GroundzeroAutomation
