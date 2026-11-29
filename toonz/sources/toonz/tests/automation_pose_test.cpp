#include "automation.h"
#include "automation_dispatch.h"
#include "automation_pose.h"

#include "tdoubleparam.h"
#include "toonz/poselibrary.h"
#include "toonz/rigmapping.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"

#include <QDir>
#include <QHash>
#include <QJsonDocument>

#include <cmath>
#include <functional>
#include <map>
#include <iostream>
#include <stdexcept>

// Poses (contract w6-rigs R7, RA-11 to RA-13) and probe P12.
namespace GroundzeroAutomation {
namespace {

void require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

void expectNear(double actual, double expected, const char* message) {
  require(std::isfinite(actual) && std::abs(actual - expected) <= 1e-9,
          message);
}

QJsonObject request(Dispatcher& dispatcher, const QString& method,
                    QJsonObject params) {
  static int sequence = 0;
  if (method != "pose.inspect" && method != "retarget.propose" &&
      !params.contains("operation_id"))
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
      expectNear(entry.value("offset").toDouble(), 1, "The x offset is wrong");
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
  expectNear(xAt(document, rig.peg, 10), 2.5,
             "Apply did not add half the offset");
  const auto replayed = request(dispatcher, "pose.apply", apply);
  require(replayed.value("result").toObject() == applied,
          "A retried apply did not replay its result");
  expectNear(xAt(document, rig.peg, 10), 2.5,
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
  expectNear(peg->getOffsetLayer(0).m_channels[TStageObject::T_X]->getValue(0),
             -1, "The layer does not hold weight x offset");
  expectNear(peg->getParam(TStageObject::T_X, 0), -1,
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
  const auto reach = capture(dispatcher, document, "Reach", 5);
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
  // The base that keeps only the spare column drops values the pose names
  // (W7CL-65): it is refused until the pose is gone.
  const auto onlySpare = [&] {
    return at(document,
              {{"object_ids", QJsonArray{spareObject}}, {"frame", 0}});
  };
  const auto stale = errorOf(request(dispatcher, "pose.base.set", onlySpare()));
  require(
      stale.value("code") == "revision_conflict" &&
          stale.value("details").toObject().value("reason") == "base_changed",
      "A base that drops what a stored pose names was not a conflict");
  result(dispatcher, "pose.delete",
         at(document, {{"pose_id", reach.value("pose_id")}}));
  result(dispatcher, "pose.base.set", onlySpare());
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

// W7CL-57: pose.update names the top sheet's pegbars, columns and cameras as
// pose.base.set does; an entry on the table refuses the whole update.
void poseTableIsNotATarget(Context& context) {
  Dispatcher dispatcher(context);
  Rig rig             = createRig(context, dispatcher);
  Document& document  = *rig.document;
  const auto pose     = capture(dispatcher, document, "Reach", 5);
  const QString table = document.idForObject(
      document.scene->getTopXsheet()->getStageObjectTree()->getStageObject(
          TStageObjectId::TableId));
  const QJsonObject onPeg{
      {"object_id", rig.peg}, {"channel", "x"}, {"offset", 1}};
  const QJsonObject onTable{
      {"object_id", table}, {"channel", "x"}, {"offset", 1}};
  require(
      errorOf(request(dispatcher, "pose.update",
                      at(document, {{"pose_id", pose.value("pose_id")},
                                    {"entries", QJsonArray{onPeg, onTable}}})))
              .value("code") == "unsupported_target",
      "pose.update accepted an entry on the table");
  require(errorOf(request(dispatcher, "pose.base.set",
                          at(document, {{"object_ids", QJsonArray{table}},
                                        {"frame", 0}})))
                  .value("code") == "unsupported_target",
          "pose.base.set accepted the table");
  // The check on the handle refuses the table by itself: a list that names the
  // table and then repeats an object is refused for the table, not as a repeat.
  require(errorOf(request(dispatcher, "pose.base.set",
                          at(document, {{"object_ids",
                                         QJsonArray{table, rig.peg, rig.peg}},
                                        {"frame", 0}})))
                  .value("code") == "unsupported_target",
          "pose.base.set read past the table to the rest of its list");
  require(document.scene->getPoseLibrary()->getPose(0).m_entries.size() == 2,
          "A refused pose.update changed the pose");
  context.removeDocument(document.id);
}

// ------------------------------------------------------------ retarget

// A part of a fixture rig: a column with its own name, the name of the only
// level it shows (levelName), or no name; parents come first.
struct PartSpec final {
  const char* name;
  int parent;
  bool levelName;
};

using RigSpec = std::vector<PartSpec>;

QString makeColumn(Dispatcher& dispatcher, Document& document,
                   const PartSpec& part, const QString& parent) {
  const auto column =
      result(dispatcher, "column.create",
             at(document,
                {{"name", part.levelName || !part.name ? "Part" : part.name}}));
  const QString object = column.value("object_id").toString();
  if (part.levelName || !part.name) document.object(object)->setName("");
  if (part.levelName) {
    const QString level =
        result(dispatcher, "level.create",
               at(document, {{"name", part.name}, {"format", "vector"}}))
            .value("level_id")
            .toString();
    result(dispatcher, "drawing.create",
           at(document,
              {{"level_id", level},
               {"drawing_id", QJsonObject{{"number", 1}, {"suffix", ""}}},
               {"format", "vector"}}));
    result(dispatcher, "column.expose",
           at(document,
              {{"column_id", column.value("column_id")},
               {"level_id", level},
               {"drawing_id", QJsonObject{{"number", 1}, {"suffix", ""}}},
               {"start_frame", 0},
               {"length", 1},
               {"overwrite", true}}));
  }
  if (!parent.isEmpty())
    result(dispatcher, "object.parent",
           at(document, {{"object_id", object},
                         {"parent_id", parent},
                         {"placement_policy", "preserve_local"}}));
  return object;
}

// Creates the parts in order, so each sibling group is in column order.
std::vector<QString> makeRig(Dispatcher& dispatcher, Document& document,
                             const RigSpec& spec) {
  std::vector<QString> objects;
  for (const PartSpec& part : spec)
    objects.push_back(
        makeColumn(dispatcher, document, part,
                   part.parent < 0 ? QString() : objects[part.parent]));
  return objects;
}

// The command's nodes, built from the fixture: names trimmed and case
// folded, a nameless column named by its single level.
std::vector<RigMapping::Node> specNodes(const RigSpec& spec) {
  std::vector<RigMapping::Node> nodes;
  for (const PartSpec& part : spec)
    nodes.push_back(RigMapping::Node(
        part.name ? QString(part.name).trimmed().toCaseFolded().toStdString()
                  : std::string(),
        part.parent));
  return nodes;
}

const char* expectedConfidence(const RigMapping::Pair& pair,
                               const RigSpec& source, const RigSpec& target) {
  if (pair.source == 0 && pair.target == 0) return "root";
  if (pair.confidence == RigMapping::Position) return "position";
  if (source[pair.source].levelName || target[pair.target].levelName)
    return "level_name";
  if (pair.confidence == RigMapping::Exact) return "exact_casefold";
  if (pair.confidence == RigMapping::Normalized) return "normalized";
  return "ignoring_number";
}

struct Proposal final {
  Document* document = nullptr;
  std::vector<QString> source;
  std::vector<QString> target;
  QJsonObject result;
};

Proposal propose(Context& context, Dispatcher& dispatcher,
                 const RigSpec& source, const RigSpec& target) {
  const auto created =
      result(dispatcher, "scene.create",
             {{"name", "Retarget"}, {"width_px", 32}, {"height_px", 32}});
  Proposal proposal;
  proposal.document =
      &context.document(created.value("document_id").toString());
  proposal.source = makeRig(dispatcher, *proposal.document, source);
  proposal.target = makeRig(dispatcher, *proposal.document, target);
  proposal.result =
      result(dispatcher, "retarget.propose",
             at(*proposal.document, {{"source_root_id", proposal.source[0]},
                                     {"target_root_id", proposal.target[0]}}));
  return proposal;
}

// Probe P-RT-1: retarget.propose pairs the parts RigMapping::match pairs on
// the command's nodes, with the confidence the contract names (RA-14).
void retargetMatchesNative(Context& context, const RigSpec& source,
                           const RigSpec& target,
                           const std::map<std::string, std::string>& sure) {
  Dispatcher dispatcher(context);
  const Proposal proposal = propose(context, dispatcher, source, target);
  std::map<QString, QString> expected;
  std::map<QString, QString> confidence;
  for (const RigMapping::Pair& pair :
       RigMapping::match(specNodes(source), specNodes(target))) {
    expected[proposal.source[pair.source]] = proposal.target[pair.target];
    confidence[proposal.source[pair.source]] =
        expectedConfidence(pair, source, target);
  }
  std::map<QString, QString> found;
  for (const QJsonValue& value : proposal.result.value("pairs").toArray()) {
    const QJsonObject pair = value.toObject();
    const QString from     = pair.value("source_object_id").toString();
    found[from]            = pair.value("target_object_id").toString();
    require(pair.value("confidence").toString() == confidence[from],
            "A pair's confidence differs from the native matcher's");
  }
  require(found == expected, "retarget.propose differs from RigMapping::match");
  // Pairs the contract fixes by name, independent of the matcher.
  for (const auto& entry : sure) {
    int index = 0;
    while (source[index].name != entry.first) ++index;
    require(confidence[proposal.source[index]].toStdString() == entry.second,
            "A fixture pair has another confidence than the contract's");
  }
  require(int(proposal.result.value("unmatched").toArray().size()) ==
              int(source.size() - expected.size()),
          "unmatched does not list every source part without a pair");
  context.removeDocument(proposal.document->id);
}

void retargetFixtures(Context& context) {
  const RigSpec arm{{"Body", -1, false},
                    {"Arm_L", 0, false},
                    {"Hand", 1, false},
                    {"Arm_R", 0, false},
                    {"Hand", 3, false}};
  // 1 exact names; 2 case; 3 separators; 4 trailing number.
  retargetMatchesNative(context, arm, arm, {{"Hand", "exact_casefold"}});
  retargetMatchesNative(context, arm,
                        {{"BODY", -1, false},
                         {"ARM_L", 0, false},
                         {"HAND", 1, false},
                         {"ARM_R", 0, false},
                         {"HAND", 3, false}},
                        {{"Arm_L", "exact_casefold"}});
  retargetMatchesNative(context, arm,
                        {{"Body", -1, false},
                         {"arm l", 0, false},
                         {"Hand", 1, false},
                         {"arm-r", 0, false},
                         {"Hand", 3, false}},
                        {{"Arm_L", "normalized"}});
  retargetMatchesNative(context, {{"Hip", -1, false}, {"Leg1", 0, false}},
                        {{"Hip", -1, false}, {"Leg", 0, false}},
                        {{"Leg1", "ignoring_number"}});
  // 5 position; 6 level name; 7 default names; 8 unequal counts.
  retargetMatchesNative(
      context, {{"Hip", -1, false}, {"Thigh", 0, false}, {"Shin", 1, false}},
      {{"Pelvis", -1, false}, {"Upper", 0, false}, {"Lower", 1, false}},
      {{"Thigh", "position"}});
  retargetMatchesNative(context, {{"Hip", -1, false}, {"Foot", 0, true}},
                        {{"Hip", -1, false}, {"foot", 0, false}},
                        {{"Foot", "level_name"}});
  retargetMatchesNative(
      context, {{"Hip", -1, false}, {"Col3", 0, false}, {"Toe", 0, false}},
      {{"Hip", -1, false}, {"Toe", 0, false}, {"Col3", 0, false}},
      {{"Toe", "exact_casefold"}, {"Col3", "position"}});
  retargetMatchesNative(context,
                        {{"Hip", -1, false}, {"A", 0, false}, {"B", 0, false}},
                        {{"Hip", -1, false}, {"C", 0, false}}, {});
  // 9 roots named differently; 10 duplicate siblings; 11 nameless parts;
  // 12 deeper groups after a name pass.
  retargetMatchesNative(context, {{"Hero", -1, false}, {"Arm", 0, false}},
                        {{"Villain", -1, false}, {"Arm", 0, false}},
                        {{"Hero", "root"}, {"Arm", "exact_casefold"}});
  retargetMatchesNative(
      context,
      {{"Hand", -1, false}, {"Finger", 0, false}, {"Finger", 0, false}},
      {{"Hand", -1, false}, {"Finger", 0, false}}, {});
  retargetMatchesNative(
      context, {{"Hip", -1, false}, {nullptr, 0, false}, {nullptr, 0, false}},
      {{"Hip", -1, false}, {nullptr, 0, false}, {nullptr, 0, false}}, {});
  retargetMatchesNative(context,
                        {{"Root", -1, false},
                         {"Spine", 0, false},
                         {"Neck", 1, false},
                         {"Head", 2, false},
                         {"Arm", 1, false},
                         {"Hand", 4, false}},
                        {{"Root", -1, false},
                         {"Spine2", 0, false},
                         {"Arm", 1, false},
                         {"Hand", 2, false},
                         {"Neck", 1, false},
                         {"Skull", 4, false}},
                        {{"Spine", "ignoring_number"}, {"Head", "position"}});
}

void nativeKey(TStageObject* object, TStageObject::Channel channel, int frame,
               double value) {
  TDoubleKeyframe key(frame, value);
  key.m_type       = TDoubleKeyframe::Linear;
  key.m_isKeyframe = true;
  object->getParam(channel)->setKeyframe(key);
}

QJsonObject applyParams(const Proposal& proposal, const QString& values,
                        const QString& keys, const QJsonValue& range) {
  QJsonObject params =
      at(*proposal.document,
         {{"source_root_id", proposal.source[0]},
          {"target_root_id", proposal.target[0]},
          {"mapping_digest", proposal.result.value("mapping_digest")},
          {"pairs",
           QJsonArray{QJsonObject{{"source_object_id", proposal.source[1]},
                                  {"target_object_id", proposal.target[1]}}}},
          {"channels", QJsonArray{"x", "scale_x", "rotation"}},
          {"value_mode", values},
          {"key_mode", keys}});
  if (range.isObject()) params.insert("frame_range", range);
  return params;
}

std::vector<std::pair<double, double>> keysOf(const TDoubleParam& curve) {
  std::vector<std::pair<double, double>> keys;
  for (int index = 0; index < curve.getKeyframeCount(); ++index)
    keys.push_back(
        {curve.getKeyframe(index).m_frame, curve.getKeyframe(index).m_value});
  return keys;
}

// RA-14 and the command's copy rules: relative values start from the
// target's value at the first copied key (a ratio for scales), absolute
// values copy, merge keeps the target's other keys, a frame range copies
// only its keys, expression keys leave a curve out, and a changed rig makes
// the digest stale.
void retargetApplyRules(Context& context) {
  Dispatcher dispatcher(context);
  Proposal proposal =
      propose(context, dispatcher, {{"Hip", -1, false}, {"Leg", 0, false}},
              {{"Pelvis", -1, false}, {"Leg", 0, false}});
  Document& document = *proposal.document;
  TStageObject* from = document.object(proposal.source[1]);
  TStageObject* to   = document.object(proposal.target[1]);
  nativeKey(from, TStageObject::T_X, 0, 1);
  nativeKey(from, TStageObject::T_X, 10, 3);
  nativeKey(from, TStageObject::T_ScaleX, 0, 1);
  nativeKey(from, TStageObject::T_ScaleX, 10, 2);
  nativeKey(to, TStageObject::T_X, 0, 5);
  nativeKey(to, TStageObject::T_X, 20, 9);
  nativeKey(to, TStageObject::T_ScaleX, 0, 2);
  const auto stale = errorOf(
      request(dispatcher, "retarget.apply",
              applyParams(proposal, "relative", "replace", QJsonValue())));
  require(stale.value("code") == "stale_target",
          "A digest taken before the keys changed was accepted");
  proposal.result =
      result(dispatcher, "retarget.propose",
             at(document, {{"source_root_id", proposal.source[0]},
                           {"target_root_id", proposal.target[0]}}));
  QJsonObject params = applyParams(proposal, "relative", "merge", QJsonValue());
  params.insert("operation_id", "retarget-once");
  const auto applied = result(dispatcher, "retarget.apply", params);
  require(applied.value("curves_written").toInt() == 2 &&
              applied.value("keys_written").toInt() == 4,
          "Relative merge did not write two curves of two keys");
  const std::vector<std::pair<double, double>> merged{{0, 5}, {10, 7}, {20, 9}};
  require(keysOf(*to->getParam(TStageObject::T_X)) == merged,
          "Relative merge did not offset x and keep the other key");
  const std::vector<std::pair<double, double>> scaled{{0, 2}, {10, 4}};
  require(keysOf(*to->getParam(TStageObject::T_ScaleX)) == scaled,
          "Relative scale did not keep the ratio");
  require(request(dispatcher, "retarget.apply", params).value("result") ==
                  QJsonValue(applied) &&
              keysOf(*to->getParam(TStageObject::T_X)) == merged,
          "A retried apply did not replay its result");
  proposal.result =
      result(dispatcher, "retarget.propose",
             at(document, {{"source_root_id", proposal.source[0]},
                           {"target_root_id", proposal.target[0]}}));
  result(dispatcher, "retarget.apply",
         applyParams(proposal, "absolute", "replace",
                     QJsonObject{{"start_frame", 5}, {"end_frame", 15}}));
  const std::vector<std::pair<double, double>> ranged{{0, 5}, {10, 3}, {20, 9}};
  require(keysOf(*to->getParam(TStageObject::T_X)) == ranged,
          "A frame range copied keys outside it or dropped keys outside it");
  TDoubleKeyframe expression(4, 0);
  expression.m_type           = TDoubleKeyframe::Expression;
  expression.m_expressionText = "frame";
  from->getParam(TStageObject::T_Angle)->setKeyframe(expression);
  proposal.result =
      result(dispatcher, "retarget.propose",
             at(document, {{"source_root_id", proposal.source[0]},
                           {"target_root_id", proposal.target[0]}}));
  const QJsonArray listed = proposal.result.value("skipped_curves").toArray();
  require(listed.size() == 1 &&
              listed[0].toObject().value("reason") == "expression" &&
              listed[0].toObject().value("channel") == "rotation",
          "An expression curve was not reported as skipped");
  const auto overlapping =
      errorOf(request(dispatcher, "retarget.propose",
                      at(document, {{"source_root_id", proposal.source[0]},
                                    {"target_root_id", proposal.source[1]}})));
  require(overlapping.value("details").toObject().value("reason") ==
              "overlapping_rigs",
          "Overlapping rigs were not refused");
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
  requireRefused(context, "pose-table", [](PoseLibrary& library, ToonzScene&) {
    PoseLibrary::Pose pose;
    pose.m_name = "Floor";
    pose.m_entries.push_back(
        PoseLibrary::Entry(TStageObjectId::TableId, "x", 1));
    library.addPose(pose);
  });
  requireRefused(
      context, "pose-base-table", [](PoseLibrary& library, ToonzScene&) {
        std::vector<PoseLibrary::Entry> base = library.getBase();
        base.push_back(PoseLibrary::Entry(TStageObjectId::TableId, "x", 0));
        library.setBase(base);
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
  poseTableIsNotATarget(context);
  poseAdmission(context);
  retargetFixtures(context);
  retargetApplyRules(context);
  std::cout
      << "automation-pose-test: capture, apply, retry, reopen, remap, "
         "dropped columns, table refusal, admission and retargeting (P-RT-1) "
         "PASS\n";
}

}  // namespace GroundzeroAutomation
