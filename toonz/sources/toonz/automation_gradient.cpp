#include "automation_gradient.h"

#include "automation_consequences.h"
#include "automation_drawing.h"
#include "automation_drawing_common.h"
#include "automation_drawing_digest.h"
#include "automation_jobs.h"
#include "automation_style_keys.h"
#include "automation_vector_regions.h"

#include "tools/gradienthandles.h"
#include "tools/styleanimationcopy.h"

#include "tlevel_io.h"
#include "tpalette.h"
#include "tregion.h"
#include "tstream.h"
#include "tvectorimage.h"
#include "toonz/toonzscene.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <QDir>
#include <QTemporaryDir>

#include <algorithm>
#include <array>
#include <cmath>

namespace GroundzeroAutomation {
namespace Gradients {

namespace {

struct Param final {
  const char* name;
  double minimum;
  double maximum;
};

// The native parameters in index order (regionstyles.cpp getParamRange).
const std::array<Param, 4> kLinear{{{"angle_deg", -180.0, 180.0},
                                    {"x_percent", -100.0, 100.0},
                                    {"y_percent", -100.0, 100.0},
                                    {"size", 1.0, 500.0}}};
const std::array<Param, 4> kRadial{{{"x_percent", -100.0, 100.0},
                                    {"y_percent", -100.0, 100.0},
                                    {"radius_percent", 0.01, 100.0},
                                    {"smooth_percent", 0.01, 100.0}}};

const std::array<Param, 4>& paramsOf(const QString& kind) {
  return kind == "linear_gradient" ? kLinear : kRadial;
}

TPixel32 pixel(const QJsonObject& color) {
  return TPixel32(color.value("r").toInt(), color.value("g").toInt(),
                  color.value("b").toInt(), color.value("a").toInt());
}

}  // namespace

bool isGradient(const TColorStyle& style) {
  return GradientHandles::kindFromTagId(style.getTagId()) !=
         GradientHandles::NoGradient;
}

QString kindName(const TColorStyle& style) {
  switch (GradientHandles::kindFromTagId(style.getTagId())) {
  case GradientHandles::Linear:
    return "linear_gradient";
  case GradientHandles::Radial:
    return "radial_gradient";
  case GradientHandles::NoGradient:
    break;
  }
  return {};
}

QJsonObject value(const TColorStyle& style) {
  const QString kind = kindName(style);
  QJsonObject result{
      {"kind", kind},
      {"point_color", DrawingCommon::colorJson(style.getColorParamValue(0))},
      {"main_color", DrawingCommon::colorJson(style.getColorParamValue(1))}};
  const auto& params = paramsOf(kind);
  for (int index = 0; index < 4; ++index)
    result.insert(params[size_t(index)].name,
                  style.getParamValue(TColorStyle::double_tag(), index));
  return result;
}

QJsonObject valueSchema(const QString& kind) {
  QJsonObject properties{{"kind", QJsonObject{{"const", kind}}},
                         {"main_color", DrawingCommon::rgbaSchema()},
                         {"point_color", DrawingCommon::rgbaSchema()}};
  QJsonArray required{"kind", "main_color", "point_color"};
  for (const Param& param : paramsOf(kind)) {
    properties.insert(param.name, QJsonObject{{"type", "number"},
                                              {"minimum", param.minimum},
                                              {"maximum", param.maximum}});
    required.append(param.name);
  }
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties", properties},
          {"required", required}};
}

namespace {

// A requested parameter: finite and inside the native range, never clamped.
double checkedParam(const QJsonObject& value, const Param& param) {
  const double number = value.value(param.name).toDouble(std::nan(""));
  if (!std::isfinite(number) || number < param.minimum ||
      number > param.maximum)
    throw Error("invalid_params",
                QString("%1 must be within %2..%3; nothing is clamped.")
                    .arg(param.name)
                    .arg(param.minimum)
                    .arg(param.maximum),
                {{"param", param.name},
                 {"value", value.value(param.name)},
                 {"minimum", param.minimum},
                 {"maximum", param.maximum}});
  return number;
}

// The style a saved vector level gives back for `style`. Gradients live in
// vector palettes, which the PLI writer stores inside the level file with
// each parameter in 16.16 fixed point (pli_io.cpp writeFloatData), so the
// round trip runs through the level writer and reader a package uses.
TColorStyleP roundTrip(const Context& context, const TColorStyle& style) {
  QTemporaryDir directory(
      QDir(context.scratchDirectory()).filePath("gradient-XXXXXX"));
  if (!directory.isValid())
    throw Error("native_error",
                "No scratch folder for the gradient round trip.");
  const TFilePath path(directory.filePath("gradient.pli").toStdWString());
  TPaletteP palette(new TPalette());
  const int id = palette->addStyle(style.clone());
  palette->getPage(0)->addStyle(id);
  {
    TLevelWriterP writer(path);
    if (!writer) throw Error("native_error", "No vector level writer.");
    writer->setPalette(palette.getPointer());
    TVectorImageP image(new TVectorImage());
    image->setPalette(palette.getPointer());
    writer->getFrameWriter(TFrameId(1))->save(TImageP(image.getPointer()));
    writer->finalize();
  }
  TLevelReaderP reader(path);
  const TLevelP info = reader ? reader->loadInfo() : TLevelP();
  TPalette* reopened = info ? info->getPalette() : nullptr;
  TColorStyle* read  = reopened && id < reopened->getStyleCount()
                           ? reopened->getStyle(id)
                           : nullptr;
  if (!read || read->getTagId() != style.getTagId())
    throw Error("native_error",
                "The vector level did not give the gradient back.",
                {{"reason", "canonical_round_trip"}});
  TColorStyleP result(read->clone());
  result->assignNames(&style);
  return result;
}

}  // namespace

Canonical canonicalStyle(const Context& context, const TColorStyle& style,
                         double maxError) {
  Canonical result;
  result.style = roundTrip(context, style);
  for (int index = 0; index < 4; ++index) {
    const double before = style.getParamValue(TColorStyle::double_tag(), index);
    const double after =
        result.style->getParamValue(TColorStyle::double_tag(), index);
    result.error = std::max(result.error, std::fabs(after - before));
  }
  for (int index = 0; index < 2; ++index)
    if (result.style->getColorParamValue(index) !=
        style.getColorParamValue(index))
      throw Error("native_error",
                  "The palette serializer changed a gradient color.",
                  {{"reason", "canonical_round_trip"}});
  if (result.error > maxError)
    throw Error("invalid_params",
                "The palette file stores these parameters with a larger "
                "change than max_param_error allows.",
                {{"reason", "param_error"},
                 {"max_param_error", maxError},
                 {"observed", result.error}});
  return result;
}

Canonical canonicalValue(const Context& context, const TColorStyle& base,
                         const QJsonObject& value, double maxError) {
  const QString kind = kindName(base);
  if (value.value("kind").toString() != kind)
    throw Error("unsupported_style",
                "The value kind " + value.value("kind").toString() +
                    " differs from the style kind " + kind + ".",
                {{"kind", kind}});
  TColorStyleP style(base.clone());
  style->setColorParamValue(0, pixel(value.value("point_color").toObject()));
  style->setColorParamValue(1, pixel(value.value("main_color").toObject()));
  const auto& params = paramsOf(kind);
  for (int index = 0; index < 4; ++index)
    style->setParamValue(index, checkedParam(value, params[size_t(index)]));
  return canonicalStyle(context, *style, maxError);
}

// ---------------------------------------------------------------- handles

namespace {

constexpr double kFlat = 1e-9;

QJsonObject boxJson(const TRectD& box) {
  return {{"x0", box.x0}, {"y0", box.y0}, {"x1", box.x1}, {"y1", box.y1}};
}

TPointD pointOf(const QJsonObject& object) {
  return TPointD(object.value("x").toDouble(), object.value("y").toDouble());
}

[[noreturn]] void degenerate(const TRectD& box, const QString& handle) {
  throw Error("unsupported_geometry",
              "The region box has no extent along an axis the " + handle +
                  " handle needs.",
              {{"cause", "degenerate_region_bounds"},
               {"handle", handle},
               {"box", boxJson(box)}});
}

double percentAlong(double coordinate, double low, double high,
                    const TRectD& box) {
  if (!(high - low > kFlat)) degenerate(box, "center");
  return (coordinate - 0.5 * (low + high)) / ((high - low) * 0.005);
}

void moveCenter(QJsonObject& value, const TRectD& box, const TPointD& center) {
  value.insert("x_percent", percentAlong(center.x, box.x0, box.x1, box));
  value.insert("y_percent", percentAlong(center.y, box.y0, box.y1, box));
}

TPointD centerOf(const QJsonObject& value, const TRectD& box) {
  return GradientHandles::gradientCenter(box,
                                         value.value("x_percent").toDouble(),
                                         value.value("y_percent").toDouble());
}

// A linear end handle: the line points at it and its length follows. An end
// on the centre leaves the angle as it is and gives size 0, which is refused
// as out of range.
void moveLinearEnd(QJsonObject& value, const TRectD& box, TPointD target,
                   bool tail) {
  const TPointD center = centerOf(value, box);
  TPointD delta        = target - center;
  if (tail) delta = -delta;
  const double length = std::hypot(delta.x, delta.y);
  if (length > kFlat)
    value.insert("angle_deg",
                 GradientHandles::normalizeAngle(std::atan2(delta.y, delta.x) *
                                                 180.0 / GradientHandles::Pi));
  value.insert("size", length);
}

void moveRadialOuter(QJsonObject& value, const TRectD& box,
                     const TPointD& target) {
  const double unit = GradientHandles::radialReferenceLength(box) * 0.005;
  if (!(unit > kFlat)) degenerate(box, "outer");
  const TPointD center = centerOf(value, box);
  value.insert("radius_percent",
               std::hypot(target.x - center.x, target.y - center.y) / unit);
}

void moveRadialInner(QJsonObject& value, const TRectD& box,
                     const TPointD& target) {
  const double outer = 0.5 * GradientHandles::radialReferenceLength(box) *
                       value.value("radius_percent").toDouble() * 0.01;
  if (!(outer > kFlat)) degenerate(box, "inner");
  const TPointD center = centerOf(value, box);
  value.insert(
      "smooth_percent",
      100.0 *
          (1.0 - std::hypot(target.x - center.x, target.y - center.y) / outer));
}

}  // namespace

void applyHandles(QJsonObject& value, const TRectD& box,
                  const QJsonObject& geometry) {
  const bool linear = value.value("kind") == "linear_gradient";
  const QStringList ends =
      linear ? QStringList{"head", "tail"} : QStringList{"outer", "inner"};
  if (!geometry.contains("center") && !geometry.contains(ends[0]) &&
      !geometry.contains(ends[1]))
    throw Error("invalid_params", "Name at least one handle to move.");
  if (linear && geometry.contains("head") && geometry.contains("tail"))
    throw Error("invalid_params",
                "Move head or tail, not both: each sets angle and size.");
  if (geometry.contains("center"))
    moveCenter(value, box, pointOf(geometry.value("center").toObject()));
  if (linear) {
    for (const QString& end : ends)
      if (geometry.contains(end))
        moveLinearEnd(value, box, pointOf(geometry.value(end).toObject()),
                      end == "tail");
    return;
  }
  if (geometry.contains("outer"))
    moveRadialOuter(value, box, pointOf(geometry.value("outer").toObject()));
  if (geometry.contains("inner"))
    moveRadialInner(value, box, pointOf(geometry.value("inner").toObject()));
}

}  // namespace Gradients

namespace {

using namespace DrawingCommon;
using Animation = TPalette::StyleAnimation;

using Gradients::applyHandles;

QJsonObject pointJson(const TPointD& point) {
  return {{"x", point.x}, {"y", point.y}};
}

QJsonObject boxJson(const TRectD& box) {
  return {{"x0", box.x0}, {"y0", box.y0}, {"x1", box.x1}, {"y1", box.y1}};
}

// ---------------------------------------------------------------- regions

// One region of one drawing, named by a vector.regions handle.
struct RegionTarget final {
  TFrameId frame;
  QJsonObject drawingId;
  VectorBase::RegionSet regions;
  size_t index = 0;
  TVectorImageP image;

  const VectorBase::RegionRow& row() const { return regions.rows[index]; }
};

// `selector` holds drawing_id and region_id (a vector.regions handle).
RegionTarget regionTarget(Document& document, TXshSimpleLevel* level,
                          const QString& levelId, const QJsonObject& selector) {
  const QJsonObject& params = selector;
  RegionTarget target;
  target.frame      = frameId(params);
  target.drawingId  = params.value("drawing_id").toObject();
  target.image      = vectorFor(level, target.frame);
  target.regions    = VectorBase::drawingRegions(*target.image);
  const QString key = VectorBase::resolveRegionHandle(
      document, requiredString(params, "region_id"), levelId, target.drawingId,
      target.regions.topologyDigest);
  const auto& rows = target.regions.rows;
  const auto found = std::find_if(
      rows.begin(), rows.end(),
      [&key](const VectorBase::RegionRow& row) { return row.key == key; });
  if (found == rows.end())
    throw Error("stale_handle", "The region is no longer in the drawing.",
                {{"reason", "boundary_changed"}});
  target.index = size_t(found - rows.begin());
  return target;
}

int regionsWithStyle(const VectorBase::RegionSet& regions, int style) {
  return int(std::count_if(regions.rows.begin(), regions.rows.end(),
                           [style](const VectorBase::RegionRow& row) {
                             return row.style == style;
                           }));
}

QJsonObject handlesJson(const QJsonObject& value, const TRectD& box) {
  if (value.value("kind") == "linear_gradient") {
    const GradientHandles::LinearParams params(
        value.value("angle_deg").toDouble(),
        value.value("x_percent").toDouble(),
        value.value("y_percent").toDouble(), value.value("size").toDouble());
    const auto handles = GradientHandles::linearParamsToHandles(box, params);
    return {{"center", pointJson(handles.center)},
            {"head", pointJson(handles.head)},
            {"tail", pointJson(handles.tail)}};
  }
  const GradientHandles::RadialParams params(
      value.value("x_percent").toDouble(), value.value("y_percent").toDouble(),
      value.value("radius_percent").toDouble(),
      value.value("smooth_percent").toDouble());
  const auto handles = GradientHandles::radialParamsToHandles(box, params);
  return {{"center", pointJson(handles.center)},
          {"outer", pointJson(handles.outer)},
          {"inner", pointJson(handles.inner)}};
}

// ---------------------------------------------------------------- usage

[[noreturn]] void staleUsage(const QString& reason) {
  throw Error("stale_target",
              "usage_job_id must name a complete style_usage analysis of this "
              "level at the expected revision that covers the style.",
              {{"reason", reason}});
}

QJsonObject usageTotals(Context& context, Job& job, int style) {
  QJsonObject totals{{"drawings", 0}, {"regions", 0}, {"strokes", 0}};
  for (int offset = 0;;) {
    const QJsonObject page =
        job.result(context, {{"offset", offset}, {"limit", 256}}).toObject();
    if (page.value("complete") != QJsonValue(true)) staleUsage("incomplete");
    for (const QJsonValue& row : page.value("rows").toArray())
      if (row.toObject().value("row_kind") == "style_total" &&
          row.toObject().value("style_id").toInt() == style)
        for (const char* name : {"drawings", "regions", "strokes"})
          totals.insert(name, row.toObject().value(name).toDouble());
    if (page.value("next_offset").isNull()) return totals;
    offset = page.value("next_offset").toInt();
  }
}

QJsonObject levelUsage(Context& context, const Document& document,
                       const QJsonObject& params, int style) {
  if (!params.contains("usage_job_id")) return {{"source", "not_computed"}};
  const QString id = requiredString(params, "usage_job_id");
  const auto job   = jobRegistry(context).find(id);
  if (!job) staleUsage("unknown_job");
  const QJsonObject record = job->record();
  const QJsonObject request =
      record.value("inputs").toObject().value("request").toObject();
  if (record.value("kind") != "drawing_analysis" ||
      request.value("check") != "style_usage")
    staleUsage("not_style_usage");
  if (record.value("document_id") != document.id ||
      request.value("level_id") != params.value("level_id") ||
      request.contains("drawing_ids"))
    staleUsage("other_level_or_partial");
  if (record.value("source_revision") != params.value("expected_revision"))
    staleUsage("other_revision");
  if (request.contains("style_ids") &&
      !request.value("style_ids").toArray().contains(style))
    staleUsage("style_not_covered");
  if (record.value("status") != "completed") staleUsage("not_completed");
  QJsonObject result = usageTotals(context, *job, style);
  result.insert("source", "analysis_job");
  result.insert("job_id", id);
  return result;
}

// ---------------------------------------------------------------- set

TColorStyle* gradientStyle(TPalette* palette, int id) {
  TColorStyle* style =
      id < palette->getStyleCount() ? palette->getStyle(id) : nullptr;
  if (!style)
    throw Error("not_found", "The palette has no style " + QString::number(id),
                {{"style_id", id}});
  if (!Gradients::isGradient(*style))
    throw Error("unsupported_style",
                "palette.gradient.set edits linear and radial gradients only.",
                {{"style_id", id}, {"native_tag", style->getTagId()}});
  if (!style->getGlobalName().empty() || !style->getOriginalName().empty())
    throw Error("unsupported_style", "The style is linked to a studio palette.",
                {{"style_id", id}, {"reason", "linked"}});
  return style;
}

TXshSimpleLevel* vectorLevel(Document& document, const QJsonObject& params) {
  auto* level = simpleLevel(document, params);
  if (level->getType() != PLI_XSHLEVEL)
    throw Error("unsupported_type",
                "Gradient styles live in vector level palettes.");
  return level;
}

// The style or key the edit changes, and whether it is a key.
TColorStyleP editedBase(TPalette* palette, int id, const QJsonObject& target) {
  const Animation keys = palette->getStyleAnimation(id);
  if (target.value("kind") == "static") {
    if (!keys.empty())
      throw Error("invalid_params",
                  "The style is animated: target one of its keys.",
                  {{"reason", "animated_style"}});
    return TColorStyleP(palette->getStyle(id)->clone());
  }
  const int frame = target.value("frame").toInt();
  const auto key  = keys.find(frame);
  if (key == keys.end())
    throw Error("missing_key", "The frame is not a key of the style.",
                {{"frames", QJsonArray{frame}}});
  return TColorStyleP(key->second.style->clone());
}

struct GradientEdit final {
  QJsonObject value;
  /// The drawing and box of a handle geometry; empty for native parameters.
  QJsonObject region;
  TRectD box;
  QJsonValue sameDrawingRegions;
};

GradientEdit requestedEdit(Document& document, TXshSimpleLevel* level,
                           const QJsonObject& params, const TColorStyle& base,
                           int id) {
  GradientEdit edit{Gradients::value(base), {}, TRectD(), QJsonValue()};
  const QJsonObject geometry = params.value("geometry").toObject();
  const QJsonObject colors   = params.value("colors").toObject();
  if (geometry.isEmpty() && colors.isEmpty())
    throw Error("invalid_params", "Give geometry, colors or both.");
  for (const char* name : {"main_color", "point_color"})
    if (colors.contains(name)) edit.value.insert(name, colors.value(name));
  if (geometry.isEmpty()) return edit;
  const QString space = geometry.value("space").toString();
  const bool linear   = edit.value.value("kind") == "linear_gradient";
  if (space.endsWith("_linear") != linear)
    throw Error("invalid_params",
                "geometry.space does not match the gradient kind.",
                {{"kind", edit.value.value("kind")}});
  if (space.startsWith("native_")) {
    for (auto it = geometry.begin(); it != geometry.end(); ++it)
      if (it.key() != "space") edit.value.insert(it.key(), it.value());
    return edit;
  }
  const RegionTarget region = regionTarget(
      document, level, requiredString(params, "level_id"), geometry);
  if (region.row().style != id)
    throw Error("invalid_params", "The region is painted with another style.",
                {{"region_style", region.row().style}});
  applyHandles(edit.value, region.row().box, geometry);
  edit.box                = region.row().box;
  edit.region             = QJsonObject{{"drawing_id", region.drawingId},
                                        {"box", boxJson(region.row().box)}};
  edit.sameDrawingRegions = regionsWithStyle(region.regions, id);
  return edit;
}

void installGradient(Context& context, TXshSimpleLevel* level,
                     TPalette* palette, int id, const QJsonObject& target,
                     const TColorStyleP& style) {
  context.markMutationStarted();
  if (target.value("kind") == "static") {
    palette->replaceStyleAnimation(id, {}, *style);
  } else {
    Animation keys                            = palette->getStyleAnimation(id);
    keys[target.value("frame").toInt()].style = style;
    palette->replaceStyleAnimation(id, keys, *palette->getStyle(id));
  }
  palette->getStyle(id)->invalidateIcon();
  palette->setDirtyFlag(true);
  level->setDirtyFlag(true);
}

QJsonObject setGradient(Context& context, Document& document,
                        const QJsonObject& params) {
  auto* level       = vectorLevel(document, params);
  TPalette* palette = paletteFor(level, true);
  const int id      = params.value("style_id").toInt();
  gradientStyle(palette, id);
  const QJsonObject target = params.value("target").toObject();
  const TColorStyleP base  = editedBase(palette, id, target);
  GradientEdit edit        = requestedEdit(document, level, params, *base, id);
  const auto canonical     = Gradients::canonicalValue(
      context, *base, edit.value, params.value("max_param_error").toDouble());
  const QJsonObject value = Gradients::value(*canonical.style);
  const QJsonObject usage = levelUsage(context, document, params, id);
  if (value != Gradients::value(*base))
    installGradient(context, level, palette, id, target, canonical.style);
  if (!edit.region.isEmpty())
    edit.region.insert("handles", handlesJson(value, edit.box));
  return {{"level_id", params.value("level_id")},
          {"style", StyleKeys::styleRecord(palette, id)},
          {"value", value},
          {"max_param_error", canonical.error},
          {"region", edit.region.isEmpty() ? QJsonValue() : edit.region},
          {"style_scope", "all_users_of_style"},
          {"same_drawing_regions", edit.sameDrawingRegions},
          {"level_usage", usage}};
}

// ---------------------------------------------------------------- isolate

TColorStyle* isolatedSource(TPalette* palette, int id) {
  if (id == 0)
    throw Error("invalid_params", "The region is not painted.",
                {{"reason", "unpainted"}});
  TColorStyle* style =
      id < palette->getStyleCount() ? palette->getStyle(id) : nullptr;
  if (!style)
    throw Error("not_found", "The region's style is not in the palette.",
                {{"style_id", id}});
  const bool admitted = Gradients::isGradient(*style) ||
                        StyleKeys::styleValue(*style).value("kind") == "solid";
  if (!admitted)
    throw Error("unsupported_style",
                "Only solid and gradient region styles are isolated.",
                {{"style_id", id}, {"native_tag", style->getTagId()}});
  if (!style->getGlobalName().empty() || !style->getOriginalName().empty())
    throw Error("unsupported_style", "The style is linked to a studio palette.",
                {{"style_id", id}, {"reason", "linked"}});
  return style;
}

std::wstring isolatedName(const QJsonObject& params) {
  const QString name = requiredString(params, "name");
  if (name.size() > 128 || name.startsWith('|') || name.contains(QChar::Null))
    invalid(
        "Style names have at most 128 characters, no NUL, and do not begin "
        "with the native studio-palette marker |");
  return name.toStdWString();
}

// The palette as it is after the isolation: the copy appended to the page,
// with the source's keys when the animation is copied.
struct StagedCopy final {
  TPaletteP palette;
  int id   = 0;
  int keys = 0;
};

StagedCopy stageCopy(TPalette* palette, int source, const QJsonObject& params) {
  if (palette->getStyleCount() >= kMaxStyles)
    throw Error("resource_limit", "Palette already contains 4096 styles");
  const int page =
      integer(params, "page_index", 0, palette->getPageCount() - 1);
  TColorStyleP copy(palette->getStyle(source)->clone());
  copy->setName(isolatedName(params));
  copy->setGlobalName(L"");
  copy->setOriginalName(L"");
  copy->setIsEditedFlag(false);
  const Animation keys =
      params.value("animation") == "copy"
          ? StyleAnimationCopy::capture(palette, source, *copy)
          : Animation{};
  StagedCopy staged{TPaletteP(palette->clone()), 0, int(keys.size())};
  staged.id = staged.palette->addStyle(copy->clone());
  if (staged.id < 0)
    throw Error("resource_limit", "Native palette refused the copied style");
  staged.palette->getPage(page)->addStyle(staged.id);
  if (!keys.empty())
    staged.palette->replaceStyleAnimation(staged.id, keys,
                                          *staged.palette->getStyle(staged.id));
  return staged;
}

QJsonObject isolationResult(const RegionTarget& region,
                            const StagedCopy& staged,
                            const VectorBase::VectorPlan& plan,
                            const TVectorImageP& after, bool applied,
                            bool dryRun) {
  const int source = region.row().style;
  return {
      {"changed", applied},
      {"dry_run", dryRun},
      {"drawing_id", region.drawingId},
      {"source_style_id", source},
      {"new_style_id", staged.id},
      {"keys_copied", staged.keys},
      {"same_drawing_regions_before", regionsWithStyle(region.regions, source)},
      {"same_drawing_regions_after",
       regionsWithStyle(VectorBase::drawingRegions(*after), source)},
      {"style", StyleKeys::styleRecord(staged.palette.getPointer(), staged.id)},
      {"plan", plan.plan.reported},
      {"plan_digest", plan.plan.digest},
      {"content_digest", drawingContentDigest(TImageP(after.getPointer()))}};
}

QJsonObject isolateStyle(Context& context, Document& document,
                         const QJsonObject& params) {
  sharing(params);
  const auto request =
      consequenceRequest(params, VectorBase::vectorLossKinds());
  auto* level       = vectorLevel(document, params);
  TPalette* palette = paletteFor(level, true);
  RegionTarget region =
      regionTarget(document, level, requiredString(params, "level_id"), params);
  const int source = region.row().style;
  isolatedSource(palette, source);
  const StagedCopy staged = stageCopy(palette, source, params);
  region.row().region->setStyle(staged.id);
  VectorBase::PlanRequest planRequest;
  planRequest.regionsRestyled      = 1;
  planRequest.restyleRequestedKeys = {region.row().key};
  auto canonical                   = VectorBase::canonicalVector(
      context, region.regions.clone, staged.palette.getPointer(), region.frame);
  const auto plan =
      VectorBase::vectorPlan(*region.image, *canonical.image, planRequest);
  if (request.dryRun)
    return isolationResult(region, staged, plan, region.image, false, true);
  requireAcceptedPlan(plan.plan, request);
  requireAssetGrowth(*document.scene,
                     qint64(staged.keys + 1) * AutomationStyleBytes);
  context.markMutationStarted();
  level->setPalette(staged.palette.getPointer());
  for (const auto& frame : level->getFids())
    if (frame != region.frame)
      imageFor(level, frame)->setPalette(staged.palette.getPointer());
  canonical.image->setPalette(staged.palette.getPointer());
  publish(context, level, region.frame, canonical);
  staged.palette->setDirtyFlag(true);
  level->setDirtyFlag(true);
  return isolationResult(region, staged, plan, canonical.image, true, false);
}

// ---------------------------------------------------------------- catalog

QJsonObject object(const QJsonObject& properties, const QJsonArray& required) {
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties", properties},
          {"required", required}};
}

QJsonObject constant(const QString& value) { return {{"const", value}}; }

QJsonObject numberIn(double minimum, double maximum) {
  return {{"type", "number"}, {"minimum", minimum}, {"maximum", maximum}};
}

QJsonObject pointSchema() {
  return object({{"x", numberIn(-kMaxCoordinate, kMaxCoordinate)},
                 {"y", numberIn(-kMaxCoordinate, kMaxCoordinate)}},
                {"x", "y"});
}

QJsonObject nativeGeometry(const QString& kind, const QString& space) {
  QJsonObject properties =
      Gradients::valueSchema(kind).value("properties").toObject();
  for (const char* name : {"kind", "main_color", "point_color"})
    properties.remove(name);
  properties.insert("space", constant(space));
  return object(properties, {"space"});
}

QJsonObject handleGeometry(const QString& space, const QStringList& ends) {
  QJsonObject properties{{"space", constant(space)},
                         {"drawing_id", drawingIdentity(kMaxVectorFrame)},
                         {"region_id", typed("string")},
                         {"center", pointSchema()}};
  for (const QString& end : ends) properties.insert(end, pointSchema());
  return object(properties, {"space", "drawing_id", "region_id"});
}

void gradientCatalog(QJsonArray& tools) {
  auto properties = target(false);
  properties.insert("style_id", range(1, kMaxStyles - 1));
  properties.insert(
      "target",
      QJsonObject{
          {"oneOf", QJsonArray{object({{"kind", constant("static")}}, {"kind"}),
                               object({{"kind", constant("key")},
                                       {"frame", range(0, kMaxVectorFrame)}},
                                      {"kind", "frame"})}}});
  properties.insert("param_policy", constant("native_roundtrip"));
  properties.insert("max_param_error", numberIn(0, 1));
  properties.insert("style_scope", constant("all_users_of_style"));
  properties.insert("usage_job_id", typed("string"));
  properties.insert(
      "geometry",
      QJsonObject{
          {"oneOf",
           QJsonArray{
               nativeGeometry("linear_gradient", "native_linear"),
               nativeGeometry("radial_gradient", "native_radial"),
               handleGeometry("region_handles_linear", {"head", "tail"}),
               handleGeometry("region_handles_radial", {"outer", "inner"})}}});
  properties.insert("colors", object({{"main_color", rgbaSchema()},
                                      {"point_color", rgbaSchema()}},
                                     {}));
  tools.append(operation(
      "palette.gradient.set",
      "Edit a linear or radial gradient style for every user of the style. "
      "geometry is the native parameters, or handle positions (center, "
      "head/tail or outer/inner) in the box of a region named by a "
      "vector.regions handle; nothing is clamped, and values are stored as "
      "the palette file stores them, within max_param_error. An animated "
      "style needs a key target. usage_job_id echoes a finished style_usage "
      "analysis of the level.",
      properties,
      {"document_id", "level_id", "style_id", "target", "param_policy",
       "max_param_error", "style_scope"},
      true));
}

void isolateCatalog(QJsonArray& tools) {
  auto properties = target(true);
  properties.insert("sharing", choice({"all_exposures"}));
  properties.insert("region_id", typed("string"));
  properties.insert("name", QJsonObject{{"type", "string"},
                                        {"minLength", 1},
                                        {"maxLength", 128},
                                        {"pattern", "^[^|\\x00][^\\x00]*$"}});
  properties.insert("page_index", range(0, kMaxPages - 1));
  properties.insert("animation", choice({"copy", "appearance_only"}));
  const auto consequences =
      consequenceInputProperties(VectorBase::vectorLossKinds());
  for (auto it = consequences.begin(); it != consequences.end(); ++it)
    properties.insert(it.key(), it.value());
  tools.append(operation(
      "vector.region.isolate_style",
      "Give one painted region, named by a vector.regions handle, its own "
      "copy of its style (native Make Unique Style) with an explicit name, "
      "page and animation (copy the keys, or appearance_only). The source "
      "style and every other region keep theirs; the drawing change comes "
      "back as a plan, previewed with dry_run.",
      properties,
      {"document_id", "level_id", "drawing_id", "sharing", "region_id", "name",
       "page_index", "animation"},
      true));
}

}  // namespace

QJsonArray gradientOperations() {
  QJsonArray tools;
  gradientCatalog(tools);
  isolateCatalog(tools);
  return tools;
}

QJsonValue executeGradient(Context& context, const QString& method,
                           const QJsonObject& params) {
  static const DrawingHandlers handlers{
      {"palette.gradient.set", setGradient},
      {"vector.region.isolate_style", isolateStyle}};
  const auto handler = handlers.find(method);
  if (handler == handlers.end())
    throw Error("method_not_found", "Unknown gradient operation: " + method);
  auto& document = context.document(requiredString(params, "document_id"));
  return handler->second(context, document, params);
}

}  // namespace GroundzeroAutomation
