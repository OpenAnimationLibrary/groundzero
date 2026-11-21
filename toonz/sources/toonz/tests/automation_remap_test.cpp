#include "automation.h"
#include "automation_dispatch.h"
#include "automation_remap.h"

#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "tundo.h"
#include "toonz/timeremapcmd.h"
#include "toonz/toonzscene.h"
#include "toonz/txshcell.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshlevelcolumn.h"

#include <QJsonDocument>

#include <iostream>
#include <set>
#include <stdexcept>

namespace GroundzeroAutomation {
namespace {

void require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

QJsonObject request(Dispatcher& dispatcher, const QString& method,
                    QJsonObject params) {
  static int sequence = 0;
  params.insert("operation_id", "remap-test-" + QString::number(++sequence));
  return dispatcher.dispatch(
      {{"id", "fixture"}, {"method", method}, {"params", params}});
}

QJsonObject result(Dispatcher& dispatcher, const QString& method,
                   const QJsonObject& params) {
  const auto response = request(dispatcher, method, params);
  if (!response.contains("result"))
    throw std::runtime_error(
        QJsonDocument(response).toJson(QJsonDocument::Compact).toStdString());
  return response.value("result").toObject();
}

QJsonObject addressed(Document& document, QJsonObject params = {}) {
  params.insert("document_id", document.id);
  params.insert("expected_revision", document.revisionText());
  return params;
}

// A scene with one vector level and two level columns that each show
// drawings 1 to 4 on rows 0 to 3.
struct Fixture final {
  Document* document = nullptr;
  QString columns[2];
};

Fixture fixture(Context& context, Dispatcher& dispatcher) {
  const auto created = result(dispatcher, "scene.create",
                              {{"name", "Remap tests"},
                               {"width_px", 32},
                               {"height_px", 32},
                               {"frame_rate", 24}});
  Fixture result_;
  result_.document = &context.document(created.value("document_id").toString());
  Document& document = *result_.document;
  const auto level =
      result(dispatcher, "level.create",
             addressed(document, {{"name", "Cycle"}, {"format", "vector"}}));
  TXshLevel* native = document.level(level.value("level_id").toString());
  for (int index = 0; index < 2; ++index) {
    const auto column      = result(dispatcher, "column.create",
                                    addressed(document, {{"name", "Cycle"}}));
    result_.columns[index] = column.value("column_id").toString();
    TXshLevelColumn* cells =
        document.column(result_.columns[index])->getLevelColumn();
    for (int row = 0; row < 4; ++row)
      cells->setCell(row, TXshCell(native, TFrameId(row + 1)));
  }
  return result_;
}

TXshLevelColumn& cellsOf(Fixture& fixture, int index) {
  return *fixture.document->column(fixture.columns[index])->getLevelColumn();
}

QJsonObject setRemap(Dispatcher& dispatcher, Fixture& fixture, int index,
                     const QJsonObject& remap) {
  return result(
      dispatcher, "column.remap.set",
      addressed(*fixture.document,
                {{"column_id", fixture.columns[index]}, {"remap", remap}}));
}

void refused(Dispatcher& dispatcher, Fixture& fixture, const QJsonObject& remap,
             const QString& code, const QString& reason = {}) {
  Document& document  = *fixture.document;
  const auto revision = document.revision;
  const auto response =
      request(dispatcher, "column.remap.set",
              addressed(document,
                        {{"column_id", fixture.columns[0]}, {"remap", remap}}));
  const QJsonObject error = response.value("error").toObject();
  require(error.value("code").toString() == code,
          "column.remap.set refused with another code");
  require(reason.isEmpty() ||
              error.value("details").toObject().value("reason").toString() ==
                  reason,
          "column.remap.set refused without its reason");
  require(document.revision == revision,
          "A refused remap changed the document revision");
}

bool sameKeys(const TDoubleParam& left, const TDoubleParam& right) {
  if (left.getKeyframeCount() != right.getKeyframeCount() ||
      left.isCycleEnabled() != right.isCycleEnabled())
    return false;
  for (int index = 0; index < left.getKeyframeCount(); ++index) {
    const auto& a = left.getKeyframe(index);
    const auto& b = right.getKeyframe(index);
    if (a.m_frame != b.m_frame || a.m_value != b.m_value ||
        a.m_type != b.m_type || a.m_step != b.m_step)
      return false;
  }
  return true;
}

void clearNative(TXshLevelColumn& column) {
  column.getTimeRemapParam()->clearKeyframes();
  column.getTimeRemapParam()->enableCycle(false);
  column.setTimeRemapEnabled(false);
}

// P-TR-1: each worker preset writes what TimeRemapCmd::applyPreset writes on
// the same cells, and effective_source_row is getRemappedRow at rows -1 to
// twice the span.
void presetsMatchTheEditor(Context& context) {
  Dispatcher dispatcher(context);
  Fixture scene  = fixture(context, dispatcher);
  TXsheet* sheet = scene.document->scene->getXsheet();
  TXsheetHandle handle;
  handle.setXsheet(sheet);
  struct Case {
    TimeRemapCmd::Preset native;
    QJsonObject remap;
    int first, last;
  };
  const Case cases[] = {{TimeRemapCmd::Hold,
                         {{"kind", "preset"},
                          {"preset", "hold"},
                          {"row", 0},
                          {"length", 6},
                          {"source_row", 0}},
                         0,
                         5},
                        {TimeRemapCmd::Loop,
                         {{"kind", "preset"},
                          {"preset", "loop"},
                          {"start_row", 0},
                          {"length", 4}},
                         0,
                         3},
                        {TimeRemapCmd::Reverse,
                         {{"kind", "preset"},
                          {"preset", "reverse"},
                          {"start_row", 1},
                          {"length", 3}},
                         1,
                         3}};
  for (const Case& item : cases) {
    setRemap(dispatcher, scene, 0, item.remap);
    require(TimeRemapCmd::applyPreset(item.native, std::set<int>{1}, item.first,
                                      item.last, &handle) == 1,
            "The editor's preset changed no column");
    TXshLevelColumn& worker = cellsOf(scene, 0);
    TXshLevelColumn& editor = cellsOf(scene, 1);
    require(
        sameKeys(*worker.getTimeRemapParam(), *editor.getTimeRemapParam()) &&
            worker.isTimeRemapEnabled() == editor.isTimeRemapEnabled(),
        "A worker preset differs from the editor's");
    for (int row = -1; row <= 2 * (item.last - item.first + 2); ++row)
      require(automationEffectiveSourceRow(worker, row) ==
                  editor.getRemappedRow(row),
              "effective_source_row differs from the native remapped row");
    clearNative(editor);
  }
  TUndoManager::manager()->reset();
  context.removeDocument(scene.document->id);
}

void refusalsChangeNothing(Context& context) {
  Dispatcher dispatcher(context);
  Fixture scene = fixture(context, dispatcher);
  refused(dispatcher, scene,
          {{"kind", "preset"},
           {"preset", "hold"},
           {"row", 0},
           {"length", 2},
           {"source_row", 9}},
          "invalid_params", "empty_source");
  refused(
      dispatcher, scene,
      {{"kind", "preset"}, {"preset", "loop"}, {"start_row", 2}, {"length", 5}},
      "invalid_params", "outside_cells");
  refused(dispatcher, scene, {{"kind", "preset"}, {"preset", "loop"}},
          "invalid_params", "missing_field");
  const QJsonObject key{
      {"row", 2}, {"source_row", 0}, {"interpolation", "linear"}};
  refused(dispatcher, scene, {{"kind", "keys"}, {"keys", QJsonArray{key, key}}},
          "invalid_params", "keys_not_increasing");
  QJsonArray many;
  for (int row = 0; row < 1025; ++row)
    many.append(QJsonObject{
        {"row", row}, {"source_row", 0}, {"interpolation", "constant"}});
  refused(dispatcher, scene, {{"kind", "keys"}, {"keys", many}},
          "resource_limit");
  scene.document->column(scene.columns[0])->lock(true);
  refused(dispatcher, scene, {{"kind", "clear"}}, "locked");
  scene.document->column(scene.columns[0])->lock(false);
  context.removeDocument(scene.document->id);
}

// previous is the inverse; an identical state keeps the revision.
void previousIsTheInverse(Context& context) {
  Dispatcher dispatcher(context);
  Fixture scene      = fixture(context, dispatcher);
  Document& document = *scene.document;
  const QJsonObject keys{
      {"kind", "keys"},
      {"cycle", false},
      {"keys",
       QJsonArray{
           QJsonObject{
               {"row", 0}, {"source_row", 3}, {"interpolation", "constant"}},
           QJsonObject{
               {"row", 4}, {"source_row", 0}, {"interpolation", "linear"}}}}};
  const auto first = setRemap(dispatcher, scene, 0, keys);
  require(first.value("previous").toObject() == QJsonObject{{"kind", "clear"}},
          "previous of a cleared column is not clear");
  require(first.value("remap").toObject() == keys,
          "The stored remap is not the requested keys");
  require(first.value("raw_cells_changed").toInt() == 0 &&
              first.value("remap_active").toBool(),
          "The remap changed raw cells or is not active");
  const auto revision = document.revision;
  setRemap(dispatcher, scene, 0, keys);
  require(document.revision == revision,
          "An identical remap changed the revision");
  const auto undone =
      setRemap(dispatcher, scene, 0, first.value("previous").toObject());
  require(undone.value("previous").toObject() == keys &&
              !cellsOf(scene, 0).isTimeRemapUsed(),
          "Sending previous back did not restore the cleared state");
  context.removeDocument(document.id);
}

bool admitted(ToonzScene& scene) {
  try {
    validateAutomationRemaps(scene);
  } catch (const Error& error) {
    require(error.code == "invalid_params" &&
                error.details.value("reason").toString() == "time_remap_state",
            "Remap admission refused with another code");
    return false;
  }
  return true;
}

// R-3: only the active and cleared states are admitted.
void admissionTakesTwoStates(Context& context) {
  Dispatcher dispatcher(context);
  Fixture scene           = fixture(context, dispatcher);
  ToonzScene& owner       = *scene.document->scene;
  TXshLevelColumn& column = cellsOf(scene, 0);
  TDoubleParam& curve     = *column.getTimeRemapParam();
  require(admitted(owner), "A cleared remap was refused");
  column.setTimeRemapEnabled(true);
  require(!admitted(owner), "An enabled remap without keys was admitted");
  TDoubleKeyframe key(0, 2);
  key.m_type = TDoubleKeyframe::Linear;
  curve.setKeyframe(key);
  require(admitted(owner), "An active remap was refused");
  key.m_value = 2.5;
  curve.setKeyframe(key);
  require(!admitted(owner), "A fractional remap value was admitted");
  key.m_value = 2;
  key.m_type  = TDoubleKeyframe::SpeedInOut;
  curve.setKeyframe(key);
  require(!admitted(owner), "A speed remap key was admitted");
  key.m_type = TDoubleKeyframe::Linear;
  curve.setKeyframe(key);
  column.setTimeRemapEnabled(false);
  require(!admitted(owner), "Remap keys without the flag were admitted");
  clearNative(column);
  curve.setDefaultValue(2);
  require(!admitted(owner), "A remap default other than 1 was admitted");
  curve.setDefaultValue(1);
  context.removeDocument(scene.document->id);
}

}  // namespace

void runAutomationRemapTests(Context& context) {
  presetsMatchTheEditor(context);
  refusalsChangeNothing(context);
  previousIsTheInverse(context);
  admissionTakesTwoStates(context);
  std::cout << "automation-remap-test: presets, refusals, inverse and "
               "admission PASS\n";
}

}  // namespace GroundzeroAutomation
