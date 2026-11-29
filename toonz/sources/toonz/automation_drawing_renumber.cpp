#include "automation_drawing_common.h"
#include "automation_meta_model.h"
#include "automation_hook.h"
#include "automation_level_lifecycle.h"

#include "toonz/levelset.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txshsimplelevel.h"

#include <map>
#include <set>
#include <vector>

namespace GroundzeroAutomation {
namespace DrawingCommon {

namespace {

struct DrawingExposure final {
  TXshCellColumn* column;
  TStageObject* object;
  int row;
  TXshCell cell;
};

struct ExposureScan final {
  TXshSimpleLevel* level;
  std::set<TFrameId> frames;
  bool firstOnly;
  qint64 remaining = 1000000;
  std::set<TXsheet*> visited;
  std::vector<DrawingExposure> exposures;
};

bool referencesInColumn(TXsheet* sheet, int index, ExposureScan& scan);

bool referencesInSheet(TXsheet* sheet, ExposureScan& scan) {
  if (!sheet || !scan.visited.insert(sheet).second) return false;
  if (scan.visited.size() > 128)
    throw Error("resource_limit", "Exposure scan exceeds 128 nested sheets");
  for (int index = 0; index < sheet->getColumnCount(); ++index)
    if (referencesInColumn(sheet, index, scan)) return true;
  return false;
}

bool referencesInCell(TXsheet* sheet, int index, int row, ExposureScan& scan) {
  auto* column     = sheet->getColumn(index)->getCellColumn();
  const auto& cell = column->getCell(row);
  if (cell.getSimpleLevel() == scan.level &&
      scan.frames.count(cell.m_frameId)) {
    auto* object = sheet->getStageObjectTree()->getStageObject(
        TStageObjectId::ColumnId(index), false);
    scan.exposures.push_back({column, object, row, cell});
    if (scan.firstOnly) return true;
  }
  auto* child = cell.getChildLevel();
  return child && referencesInSheet(child->getXsheet(), scan);
}

bool referencesInColumn(TXsheet* sheet, int index, ExposureScan& scan) {
  auto* entry = sheet->getColumn(index);
  // Sound clips expose no drawings, and their getCell() allocates per call.
  if (entry && entry->getSoundColumn()) return false;
  auto* column = entry ? entry->getCellColumn() : nullptr;
  int first = 0, last = -1;
  if (!column || !column->getRange(first, last)) return false;
  scan.remaining -= static_cast<qint64>(last) - first + 1;
  if (scan.remaining < 0)
    throw Error("resource_limit", "Exposure scan exceeds one million cells");
  for (int row = first; row <= last; ++row)
    if (referencesInCell(sheet, index, row, scan)) return true;
  return false;
}

void scanExposures(Document& document, ExposureScan& scan) {
  if (referencesInSheet(document.scene->getXsheet(), scan)) return;
  auto* levels = document.scene->getLevelSet();
  for (int i = 0; i < levels->getLevelCount(); ++i) {
    auto* child = levels->getLevel(i)->getChildLevel();
    if (child && referencesInSheet(child->getXsheet(), scan)) return;
  }
}

using DrawingMapping = std::map<TFrameId, TFrameId>;

DrawingMapping drawingMapping(TXshSimpleLevel* level,
                              const QJsonObject& params) {
  DrawingMapping mapping;
  for (const auto& item : array(params, "mapping", 1, 4096)) {
    if (!item.isObject()) invalid("Each mapping entry must be an object");
    const auto entry = item.toObject();
    keys(entry, {"drawing_id", "destination_drawing_id"});
    const auto source      = frameId(entry);
    const auto destination = frameId(entry, "destination_drawing_id");
    validateFrameNumber(level, destination);
    if (!level->isFid(source))
      throw Error("not_found", "A source drawing identity does not exist");
    if (!mapping.emplace(source, destination).second)
      invalid("A source drawing appears more than once in mapping");
  }
  return mapping;
}

std::vector<TFrameId> renamedFrames(TXshSimpleLevel* level,
                                    const DrawingMapping& mapping) {
  std::vector<TFrameId> frames = level->getFids();
  std::set<TFrameId> destinations;
  for (auto& frame : frames) {
    const auto renamed = mapping.find(frame);
    if (renamed != mapping.end()) frame = renamed->second;
    if (!destinations.insert(frame).second)
      throw Error("already_exists",
                  "A destination collides with another drawing; include all "
                  "moved drawings in the same mapping");
  }
  return frames;
}

void prepareRenumberExposures(ExposureScan& scan,
                              const DrawingMapping& mapping) {
  for (auto& exposure : scan.exposures) {
    if (exposure.column->isLocked() ||
        (exposure.object && exposure.object->isLocked()))
      throw Error("locked",
                  "An affected drawing exposure is in a locked column");
    exposure.cell.m_frameId = mapping.at(exposure.cell.m_frameId);
    if (!exposure.column->canSetCell(exposure.cell))
      throw Error("incompatible_column",
                  "An exposure cannot accept its renamed drawing");
  }
}

// Under exposures stay (a reorder) every affected cell keeps its id and now
// shows the artwork moved to that id, as the filmstrip drag leaves the sheet
// (FilmstripCmd::reorder skips the xsheet).
void requireReorderExposures(const ExposureScan& scan) {
  for (const auto& exposure : scan.exposures)
    if (exposure.column->isLocked() ||
        (exposure.object && exposure.object->isLocked()))
      throw Error("locked",
                  "An exposure that would show moved artwork is in a locked "
                  "column");
}

void requirePermutation(const DrawingMapping& mapping) {
  std::set<TFrameId> sources, destinations;
  for (const auto& entry : mapping) {
    sources.insert(entry.first);
    destinations.insert(entry.second);
  }
  if (sources != destinations)
    throw Error("invalid_params",
                "exposures stay reorders drawings: the destinations must be "
                "exactly the source drawings, so every id keeps its cells",
                {{"reason", "not_permutation"}});
}

void applyRenumber(Context& context, TXshSimpleLevel* level,
                   const std::vector<TFrameId>& frames, ExposureScan& scan,
                   const AutomationHookRenumber& hooks, bool cellsFollow) {
  std::vector<TImageP> images;
  for (const auto& frame : level->getFids())
    images.push_back(imageFor(level, frame));
  context.markMutationStarted();
  level->renumber(frames);
  verifyAutomationHookRenumber(*level, hooks);
  for (const auto& exposure : scan.exposures)
    if (cellsFollow && !exposure.column->setCell(exposure.row, exposure.cell))
      throw Error("native_error",
                  "A preflighted drawing exposure could not be renamed");
  for (size_t index = 0; index < frames.size(); ++index)
    if (imageFor(level, frames[index]).getPointer() !=
        images[index].getPointer())
      throw Error("native_error",
                  "Native renumbering changed a drawing's image binding");
  level->setDirtyFlag(true);
}

bool exposuresFollow(const QJsonObject& params) {
  if (!params.contains("exposures")) return true;
  const QString mode = params.value("exposures").toString();
  if (mode != "follow" && mode != "stay")
    invalid("exposures must be follow or stay");
  return mode == "follow";
}

QJsonObject renumberDrawing(Context& context, Document& document,
                            const QJsonObject& params) {
  sharing(params);
  const bool follow  = exposuresFollow(params);
  auto* level        = simpleLevel(document, params);
  const auto mapping = drawingMapping(level, params);
  if (!follow) requirePermutation(mapping);
  const auto frames = renamedFrames(level, mapping);
  ExposureScan scan{level, {}, false, 1000000, {}, {}};
  QJsonArray resultMapping;
  for (const auto& entry : mapping) {
    resultMapping.append(
        QJsonObject{{"drawing_id", frameJson(entry.first)},
                    {"destination_drawing_id", frameJson(entry.second)}});
    if (entry.first != entry.second) scan.frames.insert(entry.first);
  }
  AutomationHookRenumber hooks;
  if (!scan.frames.empty()) {
    if (level->isReadOnly())
      throw Error("locked", "The drawing level is read-only");
    if (Meta::isMetaLevel(level))
      Meta::validateLevel(level);
    else
      validateDrawingProfile(level);
    requireAssetGrowth(*document.scene, 0);
    hooks = prepareAutomationHookRenumber(*level, mapping);
    scanExposures(document, scan);
    if (follow)
      prepareRenumberExposures(scan, mapping);
    else
      requireReorderExposures(scan);
    applyRenumber(context, level, frames, scan, hooks, follow);
  }
  const int exposures = static_cast<int>(scan.exposures.size());
  return {{"mapping", resultMapping},
          {"drawings_renumbered", static_cast<int>(scan.frames.size())},
          {"exposures_mode", follow ? "follow" : "stay"},
          {"exposures_updated", follow ? exposures : 0},
          {"exposures_now_showing_moved_artwork", follow ? 0 : exposures},
          {"hook_keys_renumbered", hooks.moved},
          {"sharing", "all_exposures"}};
}

}  // namespace

void renumberCatalog(QJsonArray& tools) {
  const QJsonObject entry{
      {"type", "object"},
      {"additionalProperties", false},
      {"properties",
       QJsonObject{{"drawing_id", drawingIdentity()},
                   {"destination_drawing_id", drawingIdentity()}}},
      {"required", QJsonArray{"drawing_id", "destination_drawing_id"}}};
  auto properties = target(false);
  properties.insert("mapping", boundedArray(entry, 1, 4096));
  properties.insert("sharing", choice({"all_exposures"}));
  properties.insert("exposures", choice({"follow", "stay"}));
  tools.append(operation(
      "drawing.renumber",
      "Rename drawings simultaneously, including swaps and cycles. exposures "
      "follow (the default) updates every held exposure to the new ids; "
      "exposures stay reorders: the mapping must be a permutation of existing "
      "ids, artwork and hooks move among them and every cell keeps its id, so "
      "it shows the moved artwork. Locked uses and final identity collisions "
      "reject",
      properties, {"document_id", "level_id", "mapping", "sharing"}, true));
}

void addRenumberHandlers(DrawingHandlers& handlers) {
  handlers.insert({{"drawing.renumber", renumberDrawing}});
}

}  // namespace DrawingCommon
}  // namespace GroundzeroAutomation
