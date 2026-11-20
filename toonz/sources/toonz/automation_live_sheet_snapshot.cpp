#include "automation_live_sheet.h"

#include "automation_live_core.h"
#include "automation_live_limits.h"
#include "automation_live_snapshot.h"

#include "tdoublekeyframe.h"
#include "tfxattributes.h"
#include "toutputproperties.h"
#include "trasterfx.h"
#include "toonz/sceneproperties.h"
#include "toonz/tcamera.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "tfx.h"

#include <cmath>

namespace GroundzeroAutomation {
namespace Live {
namespace {

constexpr int LastRow    = 999999;
constexpr int CheckEvery = 1024;

double finite(double value) {
  if (!std::isfinite(value))
    throw Error("unsupported_target",
                "Native metadata contains a nonfinite number.");
  return value;
}

QJsonObject colorRecord(const TPixel32& color) {
  return {{"r", int(color.r)},
          {"g", int(color.g)},
          {"b", int(color.b)},
          {"a", int(color.m)}};
}

void writeRun(SceneState& state, SnapshotWriter& writer, int start, int length,
              const TXshCell& cell) {
  writer.object(nullptr, [&]() {
    writer.integer("start", start);
    writer.integer("length", length);
    TXshLevel* level = cell.m_level.getPointer();
    writer.handle("level_id", level, levelHandle(state, level));
    writer.object("drawing_id", [&]() {
      writer.integer("number", cell.m_frameId.getNumber());
      writer.string("suffix", cell.m_frameId.getLetter());
    });
  });
}

bool sameCell(const TXshCell& left, const TXshCell& right) {
  return left.m_level.getPointer() == right.m_level.getPointer() &&
         left.m_frameId == right.m_frameId;
}

// AM-LS-1: maximal runs of one held cell; blank rows are not listed. Written
// straight into the snapshot: a write's freshness check builds no JSON.
void writeExposureRuns(SceneState& state, SnapshotWriter& writer,
                       TXshColumn* column, SnapshotReader& reader) {
  auto* cells = column->getCellColumn();
  if (!cells) return;
  int first = 0, last = -1;
  cells->getRange(first, last);
  if (first < 0 || last > LastRow)
    throw Error("resource_limit",
                "A live column exposes rows past frame 999999.");
  int start = first;
  TXshCell held;
  for (int row = first; row <= last + 1; ++row) {
    if ((row - first) % CheckEvery == 0) reader.check();
    const TXshCell cell = row <= last ? cells->getCell(row) : TXshCell();
    if (sameCell(cell, held)) continue;
    if (!held.isEmpty()) {
      if (++reader.runs > MaxExposureRuns)
        throw Error("resource_limit",
                    QString("Live inspection exceeds %1 exposure runs.")
                        .arg(MaxExposureRuns));
      writeRun(state, writer, start, row - start, held);
    }
    held  = cell;
    start = row;
  }
}

QString columnKind(TXshColumn* column) {
  if (column->getSoundColumn()) return "sound";
  if (column->getZeraryFxColumn()) return "generator";
  return "level";
}

QJsonObject groupStack(const QStack<int>& ids,
                       const QStack<std::wstring>& names) {
  QJsonArray idList, nameList;
  for (int id : ids) idList.append(id);
  for (const std::wstring& name : names)
    nameList.append(QString::fromStdWString(name).left(4096));
  return {{"ids", idList}, {"names", nameList}};
}

QJsonObject outputBlock(TOutputProperties& output) {
  int first = 0, last = -1, step = 1;
  output.getRange(first, last, step);
  const TRenderSettings& render = output.getRenderSettings();
  return {{"range", QJsonObject{{"first", first}, {"last", last}}},
          {"step", step},
          {"shrink", render.m_shrinkX},
          {"bpp", render.m_bpp},
          {"linear_color_space", render.m_linearColorSpace},
          {"aspect_export",
           QJsonObject{{"mode", output.getAspectMode()},
                       {"ratio", finite(output.getAspectRatio())},
                       {"color", colorRecord(output.getAspectColor())}}},
          {"frame_rate", finite(output.getFrameRate())}};
}

QJsonValue objectOrNull(SceneState& state, TStageObjectTree& tree,
                        const TStageObjectId& id) {
  TStageObject* object = tree.getStageObject(id, false);
  return object ? QJsonValue(objectHandle(state, object)) : QJsonValue();
}

}  // namespace

bool readableKey(const TDoubleKeyframe& key) {
  const bool readableType = key.m_type == TDoubleKeyframe::Constant ||
                            key.m_type == TDoubleKeyframe::Linear ||
                            key.m_type == TDoubleKeyframe::EaseInOut ||
                            key.m_type == TDoubleKeyframe::SpeedInOut;
  return readableType && key.m_isKeyframe && key.m_step >= 1 &&
         key.m_frame >= 0 && key.m_frame <= LastRow &&
         std::floor(key.m_frame) == key.m_frame &&
         key.m_expressionText.empty() && key.m_fileParams.m_path.isEmpty();
}

void writeSheetColumnFields(SceneState& state, SnapshotWriter& writer,
                            TXsheet& sheet, int index, SnapshotReader& reader) {
  TXshColumn* column = sheet.getColumn(index);
  // Reading never creates the column's stage object (a user scene can lack
  // one); the editor's default name stands in.
  TStageObject* object = sheet.getStageObjectTree()->getStageObject(
      TStageObjectId::ColumnId(index), false);
  TFx* fx = column->getFx();
  writer.array("exposures", [&]() {
    writeExposureRuns(state, writer, column, reader);
  });
  writer.string("name",
                object ? QString::fromStdString(object->getName()).left(4096)
                       : QString("Col%1").arg(index + 1));
  writer.string("kind", columnKind(column));
  writer.boolean("camstand_visible", column->isCamstandVisible());
  writer.boolean("preview_visible", column->isPreviewVisible());
  writer.number("opacity", column->getOpacity() / 255.0);
  writer.integer("color_filter_id", column->getColorFilterId());
  writer.boolean("object_locked", object ? object->isLocked() : false);
  writer.json("group_stack", object ? groupStack(object->getGroupIdStack(),
                                                 object->getGroupNameStack())
                                    : groupStack({}, {}));
  writer.json("fx_group_stack",
              fx ? groupStack(fx->getAttributes()->getGroupIdStack(),
                              fx->getAttributes()->getGroupNameStack())
                 : groupStack({}, {}));
}

QJsonObject sheetStageFields(TStageObject& object) {
  QJsonObject result{{"group_stack", groupStack(object.getGroupIdStack(),
                                                object.getGroupNameStack())},
                     {"cycle", object.isCycleEnabled()}};
  if (TCamera* camera = object.getCamera()) {
    const TRect interest = camera->getInterestRect();
    result.insert("x_prevalence", camera->isXPrevalence());
    result.insert("interest_rect", QJsonArray{interest.x0, interest.y0,
                                              interest.x1, interest.y1});
  }
  return result;
}

QJsonObject sheetSceneProperties(SceneState& state) {
  TSceneProperties& scope = *sceneOf(state)->getProperties();
  return {{"output", outputBlock(*scope.getOutputProperties())},
          {"preview", outputBlock(*scope.getPreviewProperties())},
          {"background_color", colorRecord(scope.getBgColor())},
          {"column_filters_on_render",
           scope.isColumnColorFilterOnRenderEnabled()},
          {"sync_color_settings",
           scope.getPreviewProperties()->isColorSettingsSynced()}};
}

QJsonObject sheetCameraRoles(SceneState& state) {
  TStageObjectTree& tree = *rootSheet(state)->getStageObjectTree();
  return {{"output_camera_id",
           objectOrNull(state, tree, tree.getCurrentCameraId())},
          {"preview_camera_id",
           objectOrNull(state, tree, tree.getCurrentPreviewCameraId())}};
}

}  // namespace Live
}  // namespace GroundzeroAutomation
