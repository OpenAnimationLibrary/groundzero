#include "automation_live_sheet.h"

#include "automation_live_core.h"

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

// P-LS12: inspection reads about 1024 runs in 13 ms and 2048 in 22 ms of
// its 25 ms budget on the reference machine; 1024 keeps the margin.
constexpr int MaxRuns    = 1024;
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

QJsonObject runRecord(SceneState& state, int start, int length,
                      const TXshCell& cell) {
  return {{"start", start},
          {"length", length},
          {"level_id", levelHandle(state, cell.m_level.getPointer())},
          {"drawing_id", QJsonObject{{"number", cell.m_frameId.getNumber()},
                                     {"suffix", cell.m_frameId.getLetter()}}}};
}

bool sameCell(const TXshCell& left, const TXshCell& right) {
  return left.m_level.getPointer() == right.m_level.getPointer() &&
         left.m_frameId == right.m_frameId;
}

// AM-LS-1: maximal runs of one held cell; blank rows are not listed.
QJsonArray exposureRuns(SceneState& state, TXshColumn* column,
                        SnapshotReader& reader) {
  auto* cells = column->getCellColumn();
  if (!cells) return {};
  int first = 0, last = -1;
  cells->getRange(first, last);
  if (first < 0 || last > LastRow)
    throw Error("resource_limit",
                "A live column exposes rows past frame 999999.");
  QJsonArray result;
  int start = first;
  TXshCell held;
  for (int row = first; row <= last + 1; ++row) {
    if ((row - first) % CheckEvery == 0) reader.check();
    const TXshCell cell = row <= last ? cells->getCell(row) : TXshCell();
    if (sameCell(cell, held)) continue;
    if (!held.isEmpty()) {
      if (++reader.runs > MaxRuns)
        throw Error("resource_limit",
                    "Live inspection exceeds 1024 exposure runs.");
      result.append(runRecord(state, start, row - start, held));
    }
    held  = cell;
    start = row;
  }
  return result;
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

QJsonObject sheetColumnFields(SceneState& state, TXsheet& sheet, int index,
                              SnapshotReader& reader) {
  TXshColumn* column = sheet.getColumn(index);
  // Reading never creates the column's stage object (a user scene can lack
  // one); the editor's default name stands in.
  TStageObject* object = sheet.getStageObjectTree()->getStageObject(
      TStageObjectId::ColumnId(index), false);
  TFx* fx = column->getFx();
  return {{"exposures", exposureRuns(state, column, reader)},
          {"name", object ? QString::fromStdString(object->getName()).left(4096)
                          : QString("Col%1").arg(index + 1)},
          {"kind", columnKind(column)},
          {"camstand_visible", column->isCamstandVisible()},
          {"preview_visible", column->isPreviewVisible()},
          {"opacity", column->getOpacity() / 255.0},
          {"color_filter_id", column->getColorFilterId()},
          {"object_locked", object ? object->isLocked() : false},
          {"group_stack", object ? groupStack(object->getGroupIdStack(),
                                              object->getGroupNameStack())
                                 : groupStack({}, {})},
          {"fx_group_stack",
           fx ? groupStack(fx->getAttributes()->getGroupIdStack(),
                           fx->getAttributes()->getGroupNameStack())
              : groupStack({}, {})}};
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

void addSheetSections(SceneState& state, QJsonObject& snapshot) {
  ToonzScene* scene            = sceneOf(state);
  TSceneProperties& scope      = *scene->getProperties();
  TStageObjectTree& tree       = *rootSheet(state)->getStageObjectTree();
  snapshot["scene_properties"] = QJsonObject{
      {"output", outputBlock(*scope.getOutputProperties())},
      {"preview", outputBlock(*scope.getPreviewProperties())},
      {"background_color", colorRecord(scope.getBgColor())},
      {"column_filters_on_render", scope.isColumnColorFilterOnRenderEnabled()},
      {"sync_color_settings",
       scope.getPreviewProperties()->isColorSettingsSynced()}};
  snapshot["camera_roles"] = QJsonObject{
      {"output_camera_id",
       objectOrNull(state, tree, tree.getCurrentCameraId())},
      {"preview_camera_id",
       objectOrNull(state, tree, tree.getCurrentPreviewCameraId())}};
}

}  // namespace Live
}  // namespace GroundzeroAutomation
