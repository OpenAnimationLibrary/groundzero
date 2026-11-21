#include "automation.h"
#include "automation_dispatch.h"
#include "automation_pose.h"

#include "tdoubleparam.h"
#include "toonz/poselibrary.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"

#include <QDir>
#include <QHash>
#include <QJsonDocument>

#include <cmath>
#include <functional>
#include <iostream>
#include <stdexcept>

// Poses (contract w6-rigs R7, RA-11 to RA-13) and probe P12.
namespace GroundzeroAutomation {
namespace {

void require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

void near(double actual, double expected, const char* message) {
  require(std::isfinite(actual) && std::abs(actual - expected) <= 1e-9,
          message);
}

QJsonObject request(Dispatcher& dispatcher, const QString& method,
                    QJsonObject params) {
  static int sequence = 0;
  if (method != "pose.inspect" && !params.contains("operation_id"))
    params.insert("operation_id", "pose-test-" + QString::number(++sequence));
  return dispatcher.dispatch(
      {{"id", "pose"}, {"method", method}, {"params", params}});
}

QJsonObject result(Dispatcher& dispatcher, const QString& method,
                   const QJsonObject& params) {
  const auto response = request(dispatcher, method, params);
  if (!response.contains("result"))
    throw std::runtime_error(
        QJsonDocument(response).toJson(QJsonDocument::Compact).toStdString());
  return response.value("result").toObject();
}

QJsonObject errorOf(const QJsonObject& response) {
  return response.value("error").toObject();
}

QJsonObject at(Document& document, QJsonObject params = {}) {
  params.insert("document_id", document.id);
  params.insert("expected_revision", document.revisionText());
  return params;
}

// Columns need a cell: a save drops trailing empty columns.
void exposeDrawing(Dispatcher& dispatcher, Document& document,
                   const QString& column) {
  static QHash<QString, QString> levels;
  QString level = levels.value(document.id);
  if (level.isEmpty()) {
    level = result(dispatcher, "level.create",
                   at(document, {{"name", "Art"}, {"format", "vector"}}))
                .value("level_id")
                .toString();
    result(dispatcher, "drawing.create",
           at(document,
              {{"level_id", level},
               {"drawing_id", QJsonObject{{"number", 1}, {"suffix", ""}}},
               {"format", "vector"}}));
    levels.insert(document.id, level);
  }
  result(
      dispatcher, "column.expose",
      at(document, {{"column_id", column},
                    {"level_id", level},
                    {"drawing_id", QJsonObject{{"number", 1}, {"suffix", ""}}},
                    {"start_frame", 0},
                    {"length", 1},
                    {"overwrite", true}}));
}

struct Rig final {
  Document* document = nullptr;
  QString peg;
  QString column;
  QString columnObject;
};

void key(Dispatcher& dispatcher, Document& document, const QString& object,
         const QString& channel, int frame, double value) {
  result(dispatcher, "animation.set_keys",
         at(document,
            {{"object_id", object},
             {"channel", channel},
             {"unit", channel == "rotation" ? "degree" : "inch"},
             {"keys", QJsonArray{QJsonObject{{"frame", frame},
                                             {"value", value},
                                             {"interpolation", "linear"}}}}}));
}

Rig createRig(Context& context, Dispatcher& dispatcher) {
  Rig rig;
  const auto created =
      result(dispatcher, "scene.create",
             {{"name", "Poses"}, {"width_px", 32}, {"height_px", 32}});
  rig.document = &context.document(created.value("document_id").toString());
  Document& document = *rig.document;
  rig.peg = result(dispatcher, "object.create",
                   at(document, {{"name", "Rig"}, {"kind", "pegbar"}}))
                .value("object_id")
                .toString();
  const auto column =
      result(dispatcher, "column.create", at(document, {{"name", "Arm"}}));
  rig.column       = column.value("column_id").toString();
  rig.columnObject = column.value("object_id").toString();
  exposeDrawing(dispatcher, document, rig.column);
  key(dispatcher, document, rig.peg, "x", 0, 0);
  key(dispatcher, document, rig.peg, "x", 5, 1);
  key(dispatcher, document, rig.columnObject, "rotation", 0, 0);
  key(dispatcher, document, rig.columnObject, "rotation", 5, 30);
  result(dispatcher, "pose.base.set",
         at(document, {{"object_ids", QJsonArray{rig.peg, rig.columnObject}},
                       {"frame", 0}}));
  return rig;
}

QJsonObject capture(Dispatcher& dispatcher, Document& document,
                    const QString& name, int frame) {
  return result(dispatcher, "pose.capture",
                at(document, {{"name", name}, {"frame", frame}}))
      .value("pose")
      .toObject();
}

double xAt(Document& document, const QString& object, int frame) {
  return document.object(object)->getParam(TStageObject::T_X)->getValue(frame);
}

// RA-11 and RA-12: capture stores current minus base; apply keys current
// plus weight x offset; a retry replays the receipt.
void captureAndApply(Context& context) {
  Dispatcher dispatcher(context);
  Rig rig            = createRig(context, dispatcher);
  Document& document = *rig.document;
  const auto pose    = capture(dispatcher, document, "Reach", 5);
  const auto entries = pose.value("entries").toArray();
  if (entries.size() != 2)
    throw std::runtime_error(
        "The pose does not hold the two offsets: " +
        QJsonDocument(entries).toJson(QJsonDocument::Compact).toStdString());
  for (const auto& value : entries) {
    const auto entry = value.toObject();
    if (entry.value("channel") == "x")
      near(entry.value("offset").toDouble(), 1, "The x offset is wrong");
    else
      require(entry.value("channel") == "rot" &&
                  entry.value("offset").toDouble() == 30,
              "The rotation offset is wrong");
  }
  require(errorOf(request(dispatcher, "pose.capture",
                          at(document, {{"name", "Reach"}, {"frame", 5}})))
                  .value("code") == "name_conflict",
          "A duplicate pose name was accepted");
  require(errorOf(request(dispatcher, "pose.capture",
                          at(document, {{"name", "Rest"}, {"frame", 0}})))
                  .value("details")
                  .toObject()
                  .value("reason") == "no_difference",
          "A pose equal to the base was captured");
  key(dispatcher, document, rig.peg, "x", 10, 2);
  QJsonObject apply =
      at(document, {{"pose_id", pose.value("pose_id")},
                    {"frame", 10},
                    {"weight", 0.5},
                    {"mode", QJsonObject{{"kind", "keys"},
                                         {"new_key_interpolation", "linear"}}},
                    {"operation_id", "apply-once"}});
  const auto applied = result(dispatcher, "pose.apply", apply);
  near(xAt(document, rig.peg, 10), 2.5, "Apply did not add half the offset");
  const auto replayed = request(dispatcher, "pose.apply", apply);
  require(replayed.value("result").toObject() == applied,
          "A retried apply did not replay its result");
  near(xAt(document, rig.peg, 10), 2.5,
       "A retried apply added the offset twice");
  const auto layered = result(
      dispatcher, "pose.apply",
      at(document, {{"pose_id", pose.value("pose_id")},
                    {"frame", 0},
                    {"weight", -1},
                    {"mode", QJsonObject{{"kind", "offset_layer"},
                                         {"layer_name", "Reach layer"}}}}));
  TStageObject* peg = document.object(rig.peg);
  require(peg->getOffsetLayerCount() == 1 &&
              layered.value("written").toArray().size() == 2,
          "Layer mode did not create the layer on each object");
  near(peg->getOffsetLayer(0).m_channels[TStageObject::T_X]->getValue(0), -1,
       "The layer does not hold weight x offset");
  near(peg->getParam(TStageObject::T_X, 0), -1,
       "The effective value does not include the layer");
  require(errorOf(request(dispatcher, "pose.apply",
                          at(document,
                             {{"pose_id", pose.value("pose_id")},
                              {"frame", 0},
                              {"weight", 0},
                              {"mode", QJsonObject{{"kind", "keys"},
                                                   {"new_key_interpolation",
                                                    "linear"}}}})))
                  .value("code") == "invalid_params",
          "A zero weight was applied");
  context.removeDocument(document.id);
}

// Probe P12: <poses> through a worker package, and the native remap of
// entries after column insert, move and delete (txsheet.cpp).
void posesReopenAndRemap(Context& context) {
  Dispatcher dispatcher(context);
  Rig rig            = createRig(context, dispatcher);
  Document& document = *rig.document;
  const auto pose    = capture(dispatcher, document, "Reach", 5);
  result(
      dispatcher, "pose.update",
      at(document, {{"pose_id", pose.value("pose_id")}, {"name", "Stretch"}}));
  const QString package = result(dispatcher, "scene.save_copy",
                                 at(document, {{"directory", "poses"}}))
                              .value("package_directory")
                              .toString();
  auto& reopened =
      context.document(result(dispatcher, "scene.open", {{"path", package}})
                           .value("document_id")
                           .toString());
  const auto listed = result(dispatcher, "pose.inspect", at(reopened));
  require(listed.value("poses").toArray().size() == 1 &&
              listed.value("poses").toArray()[0].toObject().value("name") ==
                  "Stretch" &&
              listed.value("base").toArray().size() == 22,
          "The reopened library differs");
  context.removeDocument(reopened.id);
  key(dispatcher, document, rig.peg, "x", 7, 3);
  const auto spare = capture(dispatcher, document, "Spare", 7);
  result(dispatcher, "pose.delete",
         at(document, {{"pose_id", spare.value("pose_id")}}));
  require(
      document.scene->getPoseLibrary()->getPoseCount() == 1 &&
          errorOf(request(dispatcher, "pose.inspect",
                          at(document, {{"pose_id", spare.value("pose_id")}})))
                  .value("code") == "invalid_handle",
      "The pose was not deleted");
  // Native column edits, as the editor's: the library follows them.
  TXsheet* sheet         = document.scene->getXsheet();
  PoseLibrary* library   = document.scene->getPoseLibrary();
  const auto columnEntry = [library] {
    for (const auto& entry : library->getPose(0).m_entries)
      if (entry.m_objectId.isColumn()) return entry.m_objectId.getIndex();
    return -1;
  };
  require(columnEntry() == 0, "The pose does not name column 0");
  sheet->insertColumn(0);
  require(columnEntry() == 1, "Inserting a column did not remap the pose");
  sheet->moveColumn(1, 0);
  require(columnEntry() == 0, "Moving a column did not remap the pose");
  sheet->removeColumn(0);
  require(columnEntry() == -1, "Deleting a column kept its pose entries");
  context.removeDocument(document.id);
}

int entriesOnColumn(const std::vector<PoseLibrary::Entry>& entries, int index) {
  int count = 0;
  for (const auto& entry : entries)
    if (entry.m_objectId == TStageObjectId::ColumnId(index)) ++count;
  return count;
}

// W6R-6: a save drops the empty columns after the last used one with their
// stage objects; it drops the pose entries on them too, as removing the
// column would, and leaves the open document's library as it was.
void posesOnDroppedColumns(Context& context) {
  Dispatcher dispatcher(context);
  Rig rig            = createRig(context, dispatcher);
  Document& document = *rig.document;
  const auto spare =
      result(dispatcher, "column.create", at(document, {{"name", "Spare"}}));
  const QString spareObject = spare.value("object_id").toString();
  key(dispatcher, document, spareObject, "rotation", 0, 0);
  key(dispatcher, document, spareObject, "rotation", 5, 10);
  result(dispatcher, "pose.base.set",
         at(document,
            {{"object_ids", QJsonArray{rig.peg, rig.columnObject, spareObject}},
             {"frame", 0}}));
  capture(dispatcher, document, "Reach", 5);
  const auto saved = result(dispatcher, "scene.save_copy",
                            at(document, {{"directory", "poses-dropped"}}));
  require(saved.value("trailing_empty_columns_dropped").toArray() ==
              QJsonArray{spare.value("column_id")},
          "The spare column was not dropped by the save");
  auto& reopened =
      context.document(result(dispatcher, "scene.open",
                              {{"path", saved.value("package_directory")}})
                           .value("document_id")
                           .toString());
  const PoseLibrary& kept = *reopened.scene->getPoseLibrary();
  require(kept.getBase().size() == 22 && kept.getPoseCount() == 1 &&
              kept.getPose(0).m_entries.size() == 2 &&
              entriesOnColumn(kept.getBase(), 1) == 0,
          "The reopened library kept entries on the dropped column");
  context.removeDocument(reopened.id);
  const PoseLibrary& source = *document.scene->getPoseLibrary();
  require(source.getBase().size() == 33 &&
              entriesOnColumn(source.getBase(), 1) == 11 &&
              entriesOnColumn(source.getPose(0).m_entries, 1) == 1,
          "Saving changed the open document's library");
  result(dispatcher, "pose.base.set",
         at(document, {{"object_ids", QJsonArray{spareObject}}, {"frame", 0}}));
  const auto refused =
      errorOf(request(dispatcher, "scene.save_copy",
                      at(document, {{"directory", "poses-no-base"}})));
  require(refused.value("code") == "unsupported_column" &&
              refused.value("details").toObject().value("reason") ==
                  "pose_base_dropped",
          "A base only on dropped columns was not refused before writing");
  require(!QDir(context.workspace() + "/poses-no-base").exists() &&
              source.getBase().size() == 11,
          "A refused save published a package or changed the library");
  context.removeDocument(document.id);
}

using Breaker = std::function<void(PoseLibrary&, ToonzScene&)>;

void requireRefused(Context& context, const char* name,
                    const Breaker& breaker) {
  Dispatcher dispatcher(context);
  Rig rig = createRig(context, dispatcher);
  capture(dispatcher, *rig.document, "Reach", 5);
  breaker(*rig.document->scene->getPoseLibrary(), *rig.document->scene);
  const auto response = request(dispatcher, "scene.save_copy",
                                at(*rig.document, {{"directory", name}}));
  if (!response.contains("error"))
    throw std::runtime_error(std::string("Pose admission accepted ") + name);
  require(!QDir(context.workspace() + "/" + name).exists(),
          "A refused package was published");
  context.removeDocument(rig.document->id);
}

// RA-13: the <poses> shapes admission refuses.
void poseAdmission(Context& context) {
  requireRefused(
      context, "pose-no-base",
      [](PoseLibrary& library, ToonzScene&) { library.setBase({}); });
  requireRefused(context, "pose-twice", [](PoseLibrary& library, ToonzScene&) {
    library.addPose(library.getPose(0));
  });
  requireRefused(
      context, "pose-missing", [](PoseLibrary& library, ToonzScene&) {
        PoseLibrary::Pose pose;
        pose.m_name = "Ghost";
        pose.m_entries.push_back(
            PoseLibrary::Entry(TStageObjectId::PegbarId(40), "x", 1));
        library.addPose(pose);
      });
  requireRefused(context, "pose-plastic",
                 [](PoseLibrary& library, ToonzScene&) {
                   PoseLibrary::Pose pose;
                   pose.m_name = "Bend";
                   pose.m_entries.push_back(PoseLibrary::Entry(
                       TStageObjectId::PegbarId(0), "plasticAngle:v1", 1));
                   library.addPose(pose);
                 });
  requireRefused(context, "pose-huge", [](PoseLibrary& library, ToonzScene&) {
    PoseLibrary::Pose pose;
    pose.m_name = "Far";
    pose.m_entries.push_back(
        PoseLibrary::Entry(TStageObjectId::PegbarId(0), "x", 2e6));
    library.addPose(pose);
  });
}

}  // namespace

void runAutomationPoseTests(Context& context) {
  captureAndApply(context);
  posesReopenAndRemap(context);
  posesOnDroppedColumns(context);
  poseAdmission(context);
  std::cout << "automation-pose-test: capture, apply, retry, reopen, remap, "
               "dropped columns and admission PASS\n";
}

}  // namespace GroundzeroAutomation
