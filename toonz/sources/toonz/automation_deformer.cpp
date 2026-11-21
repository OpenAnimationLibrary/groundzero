#include "automation.h"
#include "automation_consequences.h"
#include "automation_deformer.h"
#include "automation_drawing_common.h"
#include "automation_drawing_digest.h"
#include "automation_fx.h"
#include "automation_vector_regions.h"

#include "tfx.h"
#include "tfxattributes.h"
#include "tstroke.h"
#include "tvectorimage.h"
#include "toonz/fxdag.h"
#include "toonz/hook.h"
#include "toonz/multiplanedepth.h"
#include "toonz/sceneproperties.h"
#include "toonz/tcolumnfx.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/tdeformer.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/txsheet.h"
#include "toonz/txshcell.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <QElapsedTimer>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <set>
#include <vector>

namespace GroundzeroAutomation {
namespace {

// The longest chain walked, as the native walks (strokedeformerdata.cpp).
constexpr int kMaxChain       = 64;
constexpr int kMaxFrames      = 64;
constexpr int kMaxRows        = 10000;
constexpr int kMaxDrawings    = 4096;
constexpr int kMaxExposures   = 4096;
constexpr int kMaxLevelFrames = 4096;
constexpr int kMaxRuns        = 256;
constexpr int kFoldGrid       = 16;
constexpr qint64 kDeadlineMs  = 10000;

const QStringList& bakeLossKinds() {
  static const QStringList kinds{"overwritten_drawings", "unbaked_rows_changed",
                                 "folded_cells"};
  return kinds;
}

QJsonObject handleSchema() {
  return {{"type", "string"}, {"minLength", 1}, {"maxLength", 128}};
}

QJsonObject integerSchema(int minimum, int maximum) {
  return {{"type", "integer"}, {"minimum", minimum}, {"maximum", maximum}};
}

QJsonObject enumSchema(const QStringList& values) {
  return {{"type", "string"}, {"enum", QJsonArray::fromStringList(values)}};
}

QJsonObject strictSchema(const QJsonObject& properties,
                         const QJsonArray& required) {
  return {{"type", "object"},
          {"properties", properties},
          {"required", required},
          {"additionalProperties", false}};
}

QJsonObject tool(const QString& name, const QString& description,
                 QJsonObject fields, QJsonArray required, bool writes) {
  fields.insert("document_id", handleSchema());
  fields.insert("expected_revision", handleSchema());
  required.prepend("expected_revision");
  required.prepend("document_id");
  if (writes) {
    fields.insert("operation_id", handleSchema());
    required.insert(2, "operation_id");
  }
  QJsonObject descriptor = operation(name, description, {}, {}, writes);
  descriptor.insert("inputSchema", strictSchema(fields, required));
  return descriptor;
}

void addChainTools(QJsonArray& catalog) {
  catalog.append(tool(
      "deformer.chain.inspect",
      "Read the deformer chain a level column feeds through Source ports, "
      "and per frame whether the deformers bend the vector strokes live or "
      "warp the rendered image, with the reason.",
      {{"column_id", handleSchema()},
       {"frames", QJsonObject{{"type", "array"},
                              {"items", integerSchema(0, 999999)},
                              {"minItems", 1},
                              {"maxItems", kMaxFrames}}}},
      {"column_id", "frames"}, false));
  const QJsonObject overwrite = strictSchema(
      {{"kind", QJsonObject{{"type", "string"},
                            {"enum", QJsonArray{"overwrite_drawings"}}}}},
      {"kind"});
  const QJsonObject fresh = strictSchema(
      {{"kind",
        QJsonObject{{"type", "string"}, {"enum", QJsonArray{"new_drawings"}}}},
       {"first_number", integerSchema(1, 9999)}},
      {"kind", "first_number"});
  QJsonObject fields{
      {"column_id", handleSchema()},
      {"start_row", integerSchema(0, 999999)},
      {"end_row", integerSchema(0, 999999)},
      {"exposure_policy",
       QJsonObject{{"type", "string"},
                   {"enum", QJsonArray{"first_row_per_drawing"}}}},
      {"output", QJsonObject{{"oneOf", QJsonArray{overwrite, fresh}}}},
      {"fx_policy", enumSchema({"keep_enabled", "disable_baked_deformers"})},
      {"fold_policy", enumSchema({"reject", "report"})}};
  const QJsonObject protocol = consequenceInputProperties(bakeLossKinds());
  for (auto it = protocol.begin(); it != protocol.end(); ++it)
    fields.insert(it.key(), it.value());
  catalog.append(tool(
      "deformer.bake",
      "Bake a column's live vector deformation into its drawings over a row "
      "range: each drawing takes the deformation of its first row there. "
      "Refuses chains the render does not deform live; dry_run gives the "
      "plan and its losses.",
      fields,
      {"column_id", "start_row", "end_row", "exposure_policy", "output",
       "fx_policy", "fold_policy"},
      true));
}

// ---------------------------------------------------------------------------
// The chain a column's drawings go through, as the render builds it.

struct ChainLink final {
  TFx* fx                         = nullptr;
  const TDeformerSource* deformer = nullptr;
  bool enabled                    = false;
};

struct Chain final {
  TXshLevelColumn* column = nullptr;
  int columnIndex         = -1;
  std::vector<ChainLink> links;
  bool branched  = false;
  bool rendered  = true;
  bool truncated = false;
};

// Follows the column effect's single output connection while it enters the
// next effect through its first port (its Source), as the render carries a
// column's placement and the stroke deformers (deformerbake.cpp,
// strokedeformerdata.cpp). A node also rendered by the xsheet, or with two
// outputs, makes the chain branched; a last node neither rendered by the
// xsheet nor by an output leaves the column out of the render.
Chain walkChain(TXsheet* sheet, TXshLevelColumn* column) {
  Chain chain;
  chain.column      = column;
  chain.columnIndex = column->getIndex();
  FxDag* dag        = sheet->getFxDag();
  TFx* fx           = column->getLevelColumnFx();
  for (int depth = 0; fx; ++depth) {
    if (depth == kMaxChain) {
      chain.truncated = true;
      break;
    }
    const int outputs   = fx->getOutputConnectionCount();
    const bool terminal = dag->getTerminalFxs()->containsFx(fx);
    if (outputs > 1 || (terminal && outputs > 0)) {
      chain.branched = true;
      break;
    }
    if (outputs == 0) {
      chain.rendered = terminal;
      break;
    }
    TFxPort* port = fx->getOutputConnection(0);
    TFx* next     = port ? port->getOwnerFx() : nullptr;
    if (!next || !dag->getInternalFxs()->containsFx(next) ||
        next->getInputPortCount() == 0 || next->getInputPort(0) != port)
      break;
    chain.links.push_back({next, dynamic_cast<TDeformerSource*>(next),
                           next->getAttributes()->isEnabled()});
    fx = next;
  }
  return chain;
}

// Whether the column's drawings are deformed at row by the Plastic skeleton
// of a mesh parent column (FxBuilder::addPlasticDeformerFx).
bool plasticParented(TXsheet* sheet, int column, int row) {
  TStageObject* object =
      sheet->getStageObject(TStageObjectId::ColumnId(column));
  const TStageObjectId parent = object->getParent();
  if (!parent.isColumn() || object->getParentHandle()[0] == 'H') return false;
  if (!sheet->getStageObject(parent)->getPlasticSkeletonDeformation())
    return false;
  TXshSimpleLevel* level =
      sheet->getCell(row, parent.getIndex()).getSimpleLevel();
  return level && level->getType() == MESH_XSHLEVEL;
}

// The multiplane depth of the scene blurs the column (FxBuilder::addDepthFx),
// which the render inserts between the column and its effects.
bool depthBlurred(ToonzScene& scene, TXsheet* sheet, TXshColumn* column) {
  const MultiplaneDepth::Settings& depth =
      scene.getProperties()->getMultiplaneDepth();
  return depth.enabled && depth.blurPerUnit > 0 && depth.maxBlur > 0 &&
         !column->isDepthExcluded() && sheet == scene.getTopXsheet();
}

struct RowMode final {
  QString mode;
  QString reason;
  TXshCell cell;
  // Indices of the links whose deformer changes the drawing at the row.
  std::vector<int> deforming;
};

RowMode rowMode(const QString& mode, const QString& reason,
                const TXshCell& cell, std::vector<int> deforming = {}) {
  return {mode, reason, cell, std::move(deforming)};
}

std::vector<int> deformingLinks(const Chain& chain, int row) {
  std::vector<int> result;
  for (int index = 0; index < static_cast<int>(chain.links.size()); ++index) {
    const ChainLink& link = chain.links[index];
    if (link.enabled && link.deformer &&
        link.deformer->makeDeformer(row, TAffine()))
      result.push_back(index);
  }
  return result;
}

bool anyEnabledDeformer(const Chain& chain) {
  return std::any_of(
      chain.links.begin(), chain.links.end(),
      [](const ChainLink& link) { return link.enabled && link.deformer; });
}

// Why the enabled effects up to the last deforming one do not pass the
// strokes on, or an empty string when they all do (rendersVectorStrokes):
// every one must be a deformer with Deform Strokes on.
QString linkReason(const Chain& chain, const std::vector<int>& deforming) {
  const int last = deforming.back();
  for (int index = 0; index <= last; ++index) {
    const ChainLink& link = chain.links[index];
    if (!link.enabled) continue;
    if (!link.deformer) return "intervening_fx";
    if (link.deformer->deformsStrokes()) continue;
    const bool deforms =
        std::find(deforming.begin(), deforming.end(), index) != deforming.end();
    return deforms ? "deform_strokes_off" : "intervening_deformer_strokes_off";
  }
  return QString();
}

// How the render draws the column at row: the drawing is the remapped cell,
// as the render reads it.
RowMode classifyRow(ToonzScene& scene, TXsheet* sheet, const Chain& chain,
                    int row) {
  const TXshCell cell = chain.column->getRemappedCell(row);
  if (!chain.rendered)
    return rowMode("no_active_deformer", "source_disconnected", cell);
  if (!anyEnabledDeformer(chain))
    return rowMode("no_active_deformer", "no_enabled_deformer", cell);
  if (cell.isEmpty()) return rowMode("no_active_deformer", "empty_cell", cell);
  std::vector<int> deforming = deformingLinks(chain, row);
  if (deforming.empty())
    return rowMode("no_active_deformer", "rest_equals_deformed", cell);
  const char* warp = "raster_warp";
  if (cell.getChildLevel()) return rowMode(warp, "subxsheet", cell, deforming);
  if (plasticParented(sheet, chain.columnIndex, row))
    return rowMode(warp, "plastic_parented", cell, deforming);
  if (depthBlurred(scene, sheet, chain.column))
    return rowMode(warp, "depth_blur", cell, deforming);
  TXshSimpleLevel* level = cell.getSimpleLevel();
  if (!level || level->getType() != PLI_XSHLEVEL)
    return rowMode(warp, "non_vector_drawing", cell, deforming);
  const QString reason = linkReason(chain, deforming);
  if (!reason.isEmpty()) return rowMode(warp, reason, cell, deforming);
  return rowMode("live_vector", "qualified", cell, deforming);
}

TXshLevelColumn* levelColumn(Document& document, const QJsonObject& params) {
  TXshColumn* column = document.column(requiredString(params, "column_id"));
  auto* result       = column ? column->getLevelColumn() : nullptr;
  if (!result || !result->getLevelColumnFx())
    throw Error("unsupported_target",
                "Deformer chains start at a level column.",
                {{"reason", "not_a_level_column"}});
  if (result->getXsheet() != document.scene->getXsheet() ||
      result->getIndex() < 0)
    throw Error("unsupported_target",
                "The column is not in the document's current sheet.");
  return result;
}

QJsonValue drawingJson(const TXshCell& cell) {
  if (cell.isEmpty() || !cell.getSimpleLevel()) return QJsonValue();
  return DrawingCommon::frameJson(cell.getFrameId());
}

QJsonArray chainJson(Document& document, const Chain& chain) {
  QJsonArray links;
  for (const ChainLink& link : chain.links)
    links.append(QJsonObject{
        {"fx_id", document.idForFx(link.fx)},
        {"type", QString::fromStdString(link.fx->getFxType())},
        {"enabled", link.enabled},
        {"deform_strokes", link.deformer
                               ? QJsonValue(link.deformer->deformsStrokes())
                               : QJsonValue()}});
  return links;
}

QJsonValue inspectDeformerChain(Context& context, const QJsonObject& params) {
  Document& document      = automationDeformerDocument(context, params);
  TXshLevelColumn* column = levelColumn(document, params);
  TXsheet* sheet          = document.scene->getXsheet();
  const Chain chain       = walkChain(sheet, column);
  QJsonArray modes;
  for (const QJsonValue& frame : params.value("frames").toArray()) {
    const RowMode mode =
        classifyRow(*document.scene, sheet, chain, frame.toInt());
    modes.append(QJsonObject{{"frame", frame.toInt()},
                             {"drawing_id", drawingJson(mode.cell)},
                             {"mode", mode.mode},
                             {"reason", mode.reason}});
  }
  return QJsonObject{{"document_id", document.id},
                     {"revision", document.revisionText()},
                     {"column_id", params.value("column_id")},
                     {"chain", chainJson(document, chain)},
                     {"branched", chain.branched},
                     {"time_remap_active", column->isTimeRemapActive()},
                     {"render_modes", modes}};
}

// ---------------------------------------------------------------------------
// deformer.bake

struct BakeRequest final {
  int start       = 0;
  int end         = 0;
  bool overwrite  = true;
  int firstNumber = 0;
  bool disable    = false;
  bool reportFold = false;
  ConsequenceRequest consequences;
};

BakeRequest bakeRequest(const QJsonObject& params) {
  BakeRequest request;
  request.start = params.value("start_row").toInt();
  request.end   = params.value("end_row").toInt();
  if (request.end < request.start)
    throw Error("invalid_params", "end_row must be at least start_row.");
  if (request.end - request.start + 1 > kMaxRows)
    throw Error("resource_limit", "A bake covers at most 10000 rows.");
  const QJsonObject output = params.value("output").toObject();
  request.overwrite        = output.value("kind") == "overwrite_drawings";
  request.firstNumber      = output.value("first_number").toInt();
  request.disable =
      params.value("fx_policy").toString() == "disable_baked_deformers";
  request.reportFold   = params.value("fold_policy").toString() == "report";
  request.consequences = consequenceRequest(params, bakeLossKinds());
  return request;
}

[[noreturn]] void refuseChain(const QString& reason, const QString& message) {
  throw Error("unsupported_target", message, {{"reason", reason}});
}

void requireBakeableChain(const Chain& chain) {
  if (chain.column->isTimeRemapActive())
    refuseChain("time_remap_active",
                "The column's time remap is active: the render reads "
                "remapped cells, a bake would read raw ones.");
  if (chain.branched)
    refuseChain("branched",
                "The column's chain splits or is also rendered by the xsheet "
                "before its end; its drawings render more than once.");
  if (chain.truncated)
    throw Error("resource_limit", "A deformer chain has at most 64 effects.");
  if (!chain.rendered)
    refuseChain("source_disconnected",
                "The chain reaches neither the xsheet nor an output.");
  for (const ChainLink& link : chain.links) {
    if (!link.enabled) continue;
    if (!link.deformer)
      refuseChain("intervening_fx",
                  "An enabled effect that is not a deformer sits in the "
                  "chain; disable or remove it first.");
    if (!link.deformer->deformsStrokes())
      refuseChain("deform_strokes_off",
                  "An enabled deformer has Deform Strokes off, so it warps "
                  "the rendered image rather than the strokes.");
  }
  if (!anyEnabledDeformer(chain))
    refuseChain("no_enabled_deformer",
                "No enabled deformer is in the column's chain.");
}

struct Target final {
  TXshSimpleLevel* level = nullptr;
  TFrameId fid;
  int row = 0;
  std::vector<int> deforming;
};

void refuseRow(const RowMode& mode, int row) {
  const QJsonObject details{{"reason", mode.reason}, {"row", row}};
  if (mode.reason == "non_vector_drawing" || mode.reason == "subxsheet")
    throw Error("unsupported_level",
                "A cell in the range is not a vector drawing.", details);
  throw Error("unsupported_target",
              "A row in the range does not render as a live vector "
              "deformation.",
              details);
}

// The distinct drawings of the range, each at its first row that the
// deformers change; rows the deformers leave unchanged bake nothing.
std::vector<Target> bakeTargets(ToonzScene& scene, TXsheet* sheet,
                                const Chain& chain,
                                const BakeRequest& request) {
  std::vector<Target> targets;
  std::set<std::pair<TXshSimpleLevel*, TFrameId>> seen;
  for (int row = request.start; row <= request.end; ++row) {
    const RowMode mode = classifyRow(scene, sheet, chain, row);
    if (mode.mode == "raster_warp") refuseRow(mode, row);
    if (mode.mode != "live_vector") continue;
    TXshSimpleLevel* level = mode.cell.getSimpleLevel();
    const TFrameId fid     = mode.cell.getFrameId();
    if (!seen.insert({level, fid}).second) continue;
    if (static_cast<int>(targets.size()) == kMaxDrawings)
      throw Error("resource_limit", "A bake changes at most 4096 drawings.");
    targets.push_back({level, fid, row, mode.deforming});
  }
  if (targets.empty())
    refuseChain("rest_equals_deformed",
                "The deformers change no drawing in the range.");
  return targets;
}

// The deformers of the target's row, nearest to the column first, as the
// render applies them (applyStrokeDeformers).
std::vector<std::shared_ptr<const TDeformer>> rowDeformers(
    const Chain& chain, const Target& target) {
  std::vector<std::shared_ptr<const TDeformer>> deformers;
  for (int index : target.deforming)
    deformers.push_back(
        chain.links[index].deformer->makeDeformer(target.row, TAffine()));
  return deformers;
}

TPointD deformed(const std::vector<std::shared_ptr<const TDeformer>>& layers,
                 TPointD point, int row) {
  for (const auto& layer : layers) point = layer->deform(point, row);
  return point;
}

double turn(const TPointD& a, const TPointD& b) {
  return a.x * b.y - a.y * b.x;
}

// The cells of a 16 by 16 grid over the drawing's bounds whose deformed
// image is folded or flattened: a triangle of the cell turns over.
int invertedCells(const std::vector<std::shared_ptr<const TDeformer>>& layers,
                  const TRectD& box, int row) {
  if (box.isEmpty()) return 0;
  std::vector<TPointD> grid;
  for (int j = 0; j <= kFoldGrid; ++j)
    for (int i = 0; i <= kFoldGrid; ++i)
      grid.push_back(deformed(layers,
                              TPointD(box.x0 + box.getLx() * i / kFoldGrid,
                                      box.y0 + box.getLy() * j / kFoldGrid),
                              row));
  const auto at = [&grid](int i, int j) {
    return grid[j * (kFoldGrid + 1) + i];
  };
  int inverted = 0;
  for (int j = 0; j < kFoldGrid; ++j)
    for (int i = 0; i < kFoldGrid; ++i) {
      const TPointD p00 = at(i, j), p10 = at(i + 1, j);
      const TPointD p01 = at(i, j + 1), p11 = at(i + 1, j + 1);
      if (!(turn(p10 - p00, p01 - p00) > 0) ||
          !(turn(p01 - p11, p10 - p11) > 0))
        ++inverted;
    }
  return inverted;
}

void requireFinitePoints(const TVectorImage& image, const Target& target) {
  for (UINT stroke = 0; stroke < image.getStrokeCount(); ++stroke) {
    const TStroke* native = image.getStroke(stroke);
    for (int index = 0; index < native->getControlPointCount(); ++index) {
      const TThickPoint point = native->getControlPoint(index);
      if (std::isfinite(point.x) && std::isfinite(point.y) &&
          std::abs(point.x) <= DrawingCommon::kMaxCoordinate &&
          std::abs(point.y) <= DrawingCommon::kMaxCoordinate)
        continue;
      throw Error("unsupported_geometry",
                  "The deformation moves a stroke point to a non-finite "
                  "position or outside the admitted drawing range.",
                  {{"reason", "out_of_bounds"},
                   {"row", target.row},
                   {"drawing_id", DrawingCommon::frameJson(target.fid)}});
    }
  }
}

struct Baked final {
  Target target;
  TFrameId output;
  VectorBase::CanonicalVector canonical;
  QString digest;
  int inverted  = 0;
  int hooksKept = 0;
  QJsonArray exposures;
};

int appliedHooks(TXshSimpleLevel* level) {
  HookSet* hooks = level->getHookSet();
  int count      = 0;
  for (int index = 0; hooks && index < hooks->getHookCount(); ++index)
    if (Hook* hook = hooks->getHook(index); hook && !hook->isEmpty()) ++count;
  return count;
}

// Every exposure of a drawing in the sheet's level columns other than the
// row the bake reads it at.
QJsonArray otherExposures(Document& document, TXsheet* sheet,
                          const Chain& chain, const Target& target) {
  QJsonArray exposures;
  for (int index = 0; index < sheet->getColumnCount(); ++index) {
    TXshColumn* column     = sheet->getColumn(index);
    TXshLevelColumn* cells = column ? column->getLevelColumn() : nullptr;
    int first = 0, last = -1;
    if (!cells || !cells->getRange(first, last)) continue;
    for (int row = first; row <= last; ++row) {
      const TXshCell cell = cells->getCell(row);
      if (cell.getSimpleLevel() != target.level ||
          cell.getFrameId() != target.fid ||
          (index == chain.columnIndex && row == target.row))
        continue;
      if (exposures.size() == kMaxExposures)
        throw Error("resource_limit",
                    "A baked drawing has at most 4096 other exposures.");
      exposures.append(QJsonObject{{"column_id", document.idForColumn(column)},
                                   {"row", row}});
    }
  }
  return exposures;
}

TFrameId outputFrame(const BakeRequest& request, const Target& target,
                     int index) {
  if (request.overwrite) return target.fid;
  return TFrameId(request.firstNumber + index);
}

void requireNewFrames(const BakeRequest& request,
                      const std::vector<Target>& targets) {
  if (request.overwrite) return;
  if (request.firstNumber + static_cast<int>(targets.size()) - 1 > 9999)
    throw Error("invalid_params", "The new drawing numbers would pass 9999.");
  std::map<TXshSimpleLevel*, int> added;
  for (int index = 0; index < static_cast<int>(targets.size()); ++index) {
    TXshSimpleLevel* level = targets[index].level;
    const TFrameId fid(request.firstNumber + index);
    if (level->isFid(fid))
      throw Error("name_conflict", "A new drawing number is already in use.",
                  {{"drawing_id", DrawingCommon::frameJson(fid)}});
    if (level->getFrameCount() + ++added[level] > kMaxLevelFrames)
      throw Error("resource_limit", "A level holds at most 4096 drawings.");
  }
}

// Rounds every control point to the nearest step of the native PLI grid
// (1/128 native unit). The native writer truncates coordinates toward zero,
// so a deformed point just inside a grid line would be stored one step away;
// a point on the grid is stored exactly and the live render, which draws the
// unrounded points, differs by at most half a step.
void roundToStoredGrid(TVectorImage& image) {
  std::vector<int> changed;
  std::vector<TStroke*> before;
  std::vector<TThickPoint> points;
  for (UINT index = 0; index < image.getStrokeCount(); ++index) {
    TStroke* stroke = image.getStroke(index);
    before.push_back(new TStroke(*stroke));
    changed.push_back(static_cast<int>(index));
    points.clear();
    stroke->getControlPoints(points);
    for (TThickPoint& point : points) {
      point.x = std::round(point.x * REGION_COMPUTING_PRECISION) /
                REGION_COMPUTING_PRECISION;
      point.y = std::round(point.y * REGION_COMPUTING_PRECISION) /
                REGION_COMPUTING_PRECISION;
    }
    stroke->reshape(points.data(), static_cast<int>(points.size()));
  }
  if (!changed.empty()) image.notifyChangedStrokes(changed, before);
  for (TStroke* stroke : before) delete stroke;
}

Baked bakeTarget(Context& context, Document& document, TXsheet* sheet,
                 const Chain& chain, const Target& target,
                 const TFrameId& output) {
  const TVectorImageP source =
      DrawingCommon::vectorFor(target.level, target.fid);
  TVectorImageP candidate(source->clone());
  const auto layers = rowDeformers(chain, target);
  for (const auto& layer : layers)
    deformVectorImage(*candidate, *layer, target.row);
  requireFinitePoints(*candidate, target);
  roundToStoredGrid(*candidate);
  Baked baked{target, output};
  baked.inverted  = invertedCells(layers, source->getBBox(), target.row);
  baked.canonical = VectorBase::canonicalVector(
      context, candidate, DrawingCommon::paletteFor(target.level), output);
  baked.digest =
      drawingContentDigest(TImageP(baked.canonical.image.getPointer()));
  baked.hooksKept = appliedHooks(target.level);
  baked.exposures = otherExposures(document, sheet, chain, target);
  return baked;
}

QJsonObject bakedJson(const Baked& baked) {
  return {{"source", DrawingCommon::frameJson(baked.target.fid)},
          {"output", DrawingCommon::frameJson(baked.output)},
          {"row_used", baked.target.row},
          {"other_exposures", baked.exposures},
          {"inverted_cells", baked.inverted},
          {"hooks_kept", baked.hooksKept},
          {"content_digest", baked.digest}};
}

// The deformers that change at least one baked drawing.
std::vector<int> usedLinks(const std::vector<Target>& targets) {
  std::set<int> used;
  for (const Target& target : targets)
    used.insert(target.deforming.begin(), target.deforming.end());
  return {used.begin(), used.end()};
}

// Rows of the column outside the range whose drawing a deformer the bake
// disables still changes: disabling it changes how they render.
QJsonArray unbakedRows(const Chain& chain, const std::vector<int>& used,
                       const BakeRequest& request) {
  QJsonArray runs;
  int first = 0, last = -1;
  if (!request.disable || !chain.column->getRange(first, last)) return runs;
  int runStart     = -1;
  const auto close = [&runs, &runStart](int row) {
    if (runStart < 0) return;
    if (runs.size() == kMaxRuns)
      throw Error("resource_limit",
                  "At most 256 runs of unbaked rows can change.");
    runs.append(
        QJsonObject{{"start_row", runStart}, {"length", row - runStart}});
    runStart = -1;
  };
  for (int row = first; row <= last + 1; ++row) {
    bool changes = false;
    if (row <= last && (row < request.start || row > request.end) &&
        !chain.column->getCell(row).isEmpty())
      for (int index : used)
        if (chain.links[index].deformer->makeDeformer(row, TAffine()))
          changes = true;
    if (changes && runStart < 0) runStart = row;
    if (!changes) close(row);
  }
  return runs;
}

struct BakePlan final {
  std::vector<Baked> drawings;
  std::vector<TFx*> disabled;
  QJsonArray unbaked;
  Plan plan;
};

QJsonObject planJson(Document& document, const BakePlan& bake, int rows) {
  QJsonArray drawings, disabled;
  for (const Baked& baked : bake.drawings) {
    if (drawings.size() == rows) break;
    drawings.append(bakedJson(baked));
  }
  for (TFx* fx : bake.disabled) disabled.append(document.idForFx(fx));
  return {{"drawings", drawings},
          {"disabled_fx", disabled},
          {"unbaked_rows_changed", bake.unbaked},
          {"losses", QJsonArray::fromStringList(bake.plan.unrequested)}};
}

BakePlan planBake(Context& context, Document& document, const Chain& chain,
                  const BakeRequest& request) {
  TXsheet* sheet = document.scene->getXsheet();
  const std::vector<Target> targets =
      bakeTargets(*document.scene, sheet, chain, request);
  requireNewFrames(request, targets);
  QElapsedTimer clock;
  clock.start();
  BakePlan bake;
  bool folded = false;
  for (int index = 0; index < static_cast<int>(targets.size()); ++index) {
    const Target& target = targets[index];
    bake.drawings.push_back(bakeTarget(context, document, sheet, chain, target,
                                       outputFrame(request, target, index)));
    if (bake.drawings.back().inverted > 0) {
      if (!request.reportFold)
        throw Error("unsupported_geometry",
                    "The deformation folds a drawing over itself.",
                    {{"reason", "folded"},
                     {"row", target.row},
                     {"inverted_cells", bake.drawings.back().inverted}});
      folded = true;
    }
    if (clock.elapsed() > kDeadlineMs)
      throw Error("deadline_exceeded",
                  "The bake did not finish computing within 10 s; bake a "
                  "smaller range.");
  }
  const std::vector<int> used = usedLinks(targets);
  if (request.disable)
    for (int index : used) bake.disabled.push_back(chain.links[index].fx);
  bake.unbaked = unbakedRows(chain, used, request);
  if (request.overwrite) bake.plan.unrequested.append("overwritten_drawings");
  if (!bake.unbaked.isEmpty())
    bake.plan.unrequested.append("unbaked_rows_changed");
  if (folded) bake.plan.unrequested.append("folded_cells");
  const QJsonObject full = planJson(document, bake, kMaxDrawings);
  bake.plan.digest       = planDigest(full);
  bake.plan.reported     = planJson(document, bake, VectorBase::kMaxPlanRows);
  return bake;
}

void copyHooks(TXshSimpleLevel* level, const TFrameId& from,
               const TFrameId& to) {
  HookSet* hooks = level->getHookSet();
  for (int index = 0; hooks && index < hooks->getHookCount(); ++index) {
    Hook* hook = hooks->getHook(index);
    if (!hook || hook->isEmpty()) continue;
    const TPointD a = hook->getAPos(from), b = hook->getBPos(from);
    hook->setAPos(to, a);
    hook->setBPos(to, b);
  }
}

// Publishes every baked drawing, then points the range's cells at new
// drawings and disables the baked deformers: one mutation.
void commitBake(Context& context, const Chain& chain, const BakePlan& bake,
                const BakeRequest& request) {
  for (const Baked& baked : bake.drawings) {
    DrawingCommon::publish(context, baked.target.level, baked.output,
                           baked.canonical);
    if (request.overwrite) continue;
    copyHooks(baked.target.level, baked.target.fid, baked.output);
    for (int row = request.start; row <= request.end; ++row) {
      const TXshCell cell = chain.column->getCell(row);
      if (cell.getSimpleLevel() == baked.target.level &&
          cell.getFrameId() == baked.target.fid)
        chain.column->setCell(row, TXshCell(baked.target.level, baked.output));
    }
  }
  for (TFx* fx : bake.disabled) fx->getAttributes()->enable(false);
}

QJsonValue bakeDeformers(Context& context, const QJsonObject& params) {
  Document& document        = automationDeformerDocument(context, params);
  TXshLevelColumn* column   = levelColumn(document, params);
  const BakeRequest request = bakeRequest(params);
  const Chain chain         = walkChain(document.scene->getXsheet(), column);
  automationRequireColumnEditable(document, column->getLevelColumnFx());
  requireBakeableChain(chain);
  const BakePlan bake = planBake(context, document, chain, request);
  if (!request.consequences.dryRun) {
    requireAcceptedPlan(bake.plan, request.consequences);
    commitBake(context, chain, bake, request);
  }
  QJsonObject result = planJson(document, bake, kMaxDrawings);
  result.insert("document_id", document.id);
  result.insert("revision", document.revisionText());
  result.insert("operation_id", params.value("operation_id"));
  result.insert("dry_run", request.consequences.dryRun);
  result.insert("plan_digest", bake.plan.digest);
  result.insert("graph_delta", QJsonValue());
  return result;
}

}  // namespace

Document& automationDeformerDocument(Context& context,
                                     const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  if (document.revisionText() != requiredString(params, "expected_revision"))
    throw Error(
        "revision_conflict",
        "The document changed; inspect its current revision first.",
        {{"document_id", document.id}, {"revision", document.revisionText()}});
  return document;
}

QJsonArray deformerOperations() {
  QJsonArray catalog;
  addChainTools(catalog);
  addDeformerWeightTools(catalog);
  return catalog;
}

QJsonValue executeDeformer(Context& context, const QString& method,
                           const QJsonObject& params) {
  static const std::map<QString, QJsonValue (*)(Context&, const QJsonObject&)>
      handlers{{"deformer.chain.inspect", inspectDeformerChain},
               {"deformer.weights.get", getDeformerWeights},
               {"deformer.weights.set", setDeformerWeights},
               {"deformer.bake", bakeDeformers}};
  const auto found = handlers.find(method);
  if (found == handlers.end())
    throw Error("method_not_found", "Unknown deformer tool.");
  return found->second(context, params);
}

}  // namespace GroundzeroAutomation
