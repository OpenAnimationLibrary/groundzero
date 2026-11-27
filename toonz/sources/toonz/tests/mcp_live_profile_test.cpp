#include "tests/mcp_live_profile_test.h"

#include "automation_live.h"
#include "automation_live_core.h"
#include "automation_live_domains.h"
#include "automation_live_history.h"

#include "tapp.h"
#include "tconvert.h"
#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "tfx.h"
#include "trasterimage.h"
#include "tundo.h"
#include "toonz/fxdag.h"
#include "toonz/hook.h"
#include "toonz/levelset.h"
#include "toonz/poselibrary.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/timeremap.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txsheet.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QString>

#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

// Amendment AM-LC-2 (BUGS W6J-5): a root scene holding W6 data is inside the
// live profile; ordinary writes succeed beside it, each write that would
// change or depend on it is refused by its own reason, and a person's change
// to it makes the agent's read stale.

namespace {

using GroundzeroAutomation::Error;
namespace Live = GroundzeroAutomation::Live;

const QString instance       = "00000000-0000-4000-8000-0000000000e6";
const char* const Expression = "col1.rot / 4";

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

QString operation(int value) {
  return "00000000-0000-4000-8000-" +
         QString::number(0x600 + value, 16).rightJustified(12, '0');
}

ToonzScene* scene() { return TApp::instance()->getCurrentScene()->getScene(); }

TXsheet* sheet() { return scene()->getTopXsheet(); }

TStageObjectTree* tree() { return sheet()->getStageObjectTree(); }

class Session final {
public:
  Session() : m_state(Live::createSceneState(instance)) {}

  QString epoch() {
    return Live::refreshScene(*m_state).value("scene_epoch").toString();
  }
  Live::SceneState& state() {
    epoch();
    return *m_state;
  }
  QJsonObject inspect() {
    return Live::inspectScene(*m_state, {{"scene_epoch", epoch()}});
  }
  QJsonObject write(const QString& method, const QJsonObject& read,
                    QJsonObject fields) {
    fields["instance_id"]          = instance;
    fields["scene_epoch"]          = epoch();
    fields["operation_id"]         = operation(++m_operations);
    fields["expected_fingerprint"] = read.value("document_fingerprint");
    return Live::runDomainTool(*m_state, method, fields);
  }
  // Agent undo (or redo) of `entry` with the current history token.
  void step(const QString& entry, bool redo) {
    Live::historyStep(
        *m_state,
        {{"instance_id", instance},
         {"scene_epoch", epoch()},
         {"operation_id", operation(++m_operations)},
         {"entry_id", entry},
         {"history_token",
          Live::historyStatus(state()).value("token").toString()}},
        redo);
  }
  // code/reason of a write that must be refused; the document fingerprint
  // and the history stay as they were.
  QString refused(const QString& method, const QJsonObject& fields) {
    const QJsonObject read = inspect();
    try {
      write(method, read, fields);
    } catch (const Error& error) {
      require(inspect().value("document_fingerprint") ==
                  read.value("document_fingerprint"),
              method.toStdString() + " was refused but changed the document");
      return error.code + "/" + error.details.value("reason").toString();
    }
    throw std::runtime_error(method.toStdString() + " was accepted");
  }

private:
  std::shared_ptr<Live::SceneState> m_state;
  int m_operations = 0;
};

// The handle of the first record of that name.
QString named(const QJsonObject& read, const char* section, const QString& name,
              const char* key) {
  for (const QJsonValue& row : read.value(section).toArray())
    if (row.toObject().value("name") == name)
      return row.toObject().value(key).toString();
  throw std::runtime_error(std::string("No live ") + section + " record " +
                           name.toStdString());
}

QJsonObject record(const QJsonObject& read, const char* section,
                   const QString& name) {
  for (const QJsonValue& row : read.value(section).toArray())
    if (row.toObject().value("name") == name) return row.toObject();
  throw std::runtime_error(std::string("No live ") + section + " record " +
                           name.toStdString());
}

void setKey(TDoubleParam* curve, int frame, double value) {
  TDoubleKeyframe key(frame, value);
  key.m_type       = TDoubleKeyframe::Linear;
  key.m_isKeyframe = true;
  curve->setKeyframe(key);
}

TStageObject* columnObject(int index) {
  return sheet()->getStageObject(TStageObjectId::ColumnId(index));
}

TXshSimpleLevel* rasterLevel() {
  auto* level = new TXshSimpleLevel(L"Profile drawings");
  level->setScene(scene());
  level->setType(OVL_XSHLEVEL);
  for (int frame = 1; frame <= 2; ++frame) {
    TRaster32P raster(2, 2);
    raster->clear();
    TRasterImageP image(new TRasterImage(raster));
    image->setDpi(120, 120);
    level->setFrame(TFrameId(frame), image);
  }
  scene()->getLevelSet()->insertLevel(level);
  return level;
}

void expose(int column, TXshLevel* level, const char* name) {
  for (int row = 0; row < 4; ++row)
    sheet()->setCell(row, column, TXshCell(level, TFrameId(1)));
  columnObject(column)->setName(name);
}

// Columns Plain (0), Remapped (1) and Instance (2); a hook on the drawings
// that the pegbar Rig hangs from; an offset layer, a published channel and an
// expression naming Plain on Rig; a pose naming Plain.
void buildW6Scene() {
  TXshSimpleLevel* drawings = rasterLevel();
  drawings->getHookSet()->touchHook(0)->setAPos(TFrameId(1), TPointD(4, 0));
  expose(0, drawings, "Plain");
  expose(1, drawings, "Remapped");
  TXshLevelColumn* remapped = sheet()->getColumn(1)->getLevelColumn();
  remapped->getTimeRemapParam()->setValue(0, TimeRemap::rowToValue(0));
  remapped->getTimeRemapParam()->setValue(3, TimeRemap::rowToValue(0));
  remapped->setTimeRemapEnabled(true);
  TXshLevel* nest = scene()->createNewLevel(CHILD_XSHLEVEL, L"Nest");
  expose(2, nest, "Instance");
  TStageObject* rig = tree()->getStageObject(TStageObjectId::PegbarId(3));
  rig->setName("Rig");
  rig->setParent(TStageObjectId::ColumnId(0));
  rig->setParentHandle("H1");
  rig->insertOffsetLayer(0, rig->createOffsetLayer(L"Sway"));
  setKey(rig->getOffsetLayer(0).m_weight.getPointer(), 0, 1);
  TStageObject::PublishedChannel port;
  port.m_name    = L"Turn";
  port.m_channel = TStageObject::T_Angle;
  rig->insertPublishedChannel(0, port);
  TDoubleKeyframe key(0, 0);
  key.m_type           = TDoubleKeyframe::Expression;
  key.m_expressionText = Expression;
  key.m_isKeyframe     = true;
  rig->getParam(TStageObject::T_Angle)->setKeyframe(key);
  scene()->getPoseLibrary()->setBase(
      {PoseLibrary::Entry(TStageObjectId::ColumnId(0), "x", 0)});
  TUndoManager::manager()->reset();
}

// The scene is inside the profile and the snapshot shows every W6 field.
void w6ContentIsAdmittedAsPresent() {
  Session session;
  const QJsonObject read = session.inspect();
  require(read.value("unsupported").toArray().isEmpty(),
          "W6 content left the live profile: " +
              QJsonDocument(read.value("unsupported").toArray())
                  .toJson(QJsonDocument::Compact)
                  .toStdString());
  require(Live::refreshScene(session.state()).value("write_admission") == true,
          "live.status refuses writes on a W6 scene");
  require(record(read, "levels", "Nest").value("kind") == "sub_xsheet" &&
              record(read, "levels", "Profile drawings")
                      .value("hooks")
                      .toArray()
                      .size() == 1,
          "The sub-xsheet or the hook is not in the snapshot");
  const QJsonObject rig = record(read, "stage_objects", "Rig");
  require(rig.value("offset_layers").toArray().size() == 1 &&
              rig.value("published").toArray().size() == 1 &&
              rig.value("parent_handle") == "H1",
          "The rig's layer, control or hook handle is not in the snapshot");
  require(read["scene_content"]["poses"]["base"].toArray().size() == 1,
          "The pose library is not in the snapshot");
}

// W8-28: an expression that names an effect is inside the profile only when
// the sheet's own checker finds that effect's curve, as expression.validate
// reads it. The scan alone reads the shape of an effect that is not there.
void effectReferencesNeedTheSheetsResolution() {
  Session session;
  TStageObject* rig   = tree()->getStageObject(TStageObjectId::PegbarId(3));
  TDoubleParam* angle = rig->getParam(TStageObject::T_Angle);
  const TDoubleKeyframe original = angle->getKeyframe(0);
  TFxP blur(TFx::create("STD_blurFx"));
  require(blur.getPointer(), "The blur effect type is not registered");
  FxDag* dag = sheet()->getFxDag();
  dag->assignUniqueId(blur.getPointer());
  dag->getInternalFxs()->addFx(blur.getPointer());
  const std::string token = "fx." + ::to_string(blur->getFxId());
  const auto leavesProfile = [&](const std::string& text) {
    TDoubleKeyframe key  = original;
    key.m_expressionText = text;
    angle->setKeyframe(0, key);
    return !session.inspect().value("unsupported").toArray().isEmpty();
  };
  const bool resolved = leavesProfile(token + ".value * 0 + 3");
  const bool noEffect = leavesProfile("fx.nosuchfx99.value + 1");
  const bool noCurve  = leavesProfile(token + ".nosuchparameter + 1");
  angle->setKeyframe(0, original);
  dag->getInternalFxs()->removeFx(blur.getPointer());
  dag->removeFxId(blur.getPointer());
  require(!resolved, "A resolved effect reference left the live profile");
  require(noEffect, "A reference to an effect the sheet lacks was admitted");
  require(noCurve, "A reference to a curve the effect lacks was admitted");
}

// An ordinary cell edit beside the W6 data is one history entry; agent undo
// and redo step it exactly. A column created at the end moves no expression
// and keeps the pose entry on its column.
void ordinaryWritesSucceed() {
  Session session;
  const QJsonObject read = session.inspect();
  const QJsonObject run{
      {"level_id", named(read, "levels", "Profile drawings", "level_id")},
      {"drawing_id", QJsonObject{{"number", 2}, {"suffix", ""}}},
      {"length", 1}};
  const QJsonObject edited = session.write(
      "live.cells.set", read,
      {{"columns",
        QJsonArray{QJsonObject{
            {"column_id", named(read, "columns", "Plain", "column_id")},
            {"start_frame", 6},
            {"runs", QJsonArray{run}}}}},
       {"overwrite", true}});
  require(edited["history"]["entries_added"].toInt() == 1 &&
              sheet()->getCell(6, 0).m_frameId == TFrameId(2),
          "The cell edit beside W6 data was not one history entry");
  const QString entry = edited["history"]["entry_id"].toString();
  session.step(entry, false);
  require(sheet()->getCell(6, 0).isEmpty(), "Agent undo left the cell");
  session.step(entry, true);
  require(sheet()->getCell(6, 0).m_frameId == TFrameId(2),
          "Agent redo did not restore the cell");
  const QJsonObject created =
      session.write("live.column.create", session.inspect(),
                    {{"name", "Added"}, {"position", 3}});
  require(created["history"]["entries_added"].toInt() == 1,
          "A column created after the W6 columns was refused");
}

// Each write that would change or depend on the W6 data is refused by its
// own reason, before any change.
void w6WritesRefusedByReason() {
  Session session;
  const QJsonObject read = session.inspect();
  const QString plain    = named(read, "columns", "Plain", "column_id");
  const QString remapped = named(read, "columns", "Remapped", "column_id");
  const QString nested   = named(read, "columns", "Instance", "column_id");
  const QString rig      = named(read, "stage_objects", "Rig", "object_id");
  const QJsonObject retime{
      {"column_ids", QJsonArray{remapped}},
      {"start_frame", 0},
      {"length", 2},
      {"operation", QJsonObject{{"kind", "step"}, {"factor", 2}}}};
  const QJsonObject key{
      {"frame", 4}, {"value", 1}, {"interpolation", "linear"}};
  const QJsonObject keys{{"object_id", rig},
                         {"channel", "rotation"},
                         {"unit", "degree"},
                         {"keys", QJsonArray{key}}};
  QJsonObject layer = keys;
  layer["channel"]  = "x";
  layer["unit"]     = "inch";
  layer["layer_id"] = "layer";
  const struct {
    const char* tool;
    QJsonObject fields;
    const char* refusal;
  } cases[] = {
      {"live.cells.retime", retime, "unsupported_target/time_remap_active"},
      {"live.animation.set_keys", keys,
       "unsupported_interpolation/expression_keys_not_live"},
      {"live.animation.set_keys", layer, "unsupported_target/offset_layer"},
      {"live.column.delete",
       {{"column_id", nested}},
       "unsupported_target/sub_xsheet_instance"},
      {"live.column.duplicate",
       {{"column_id", remapped}},
       "unsupported_target/time_remap_active"},
      {"live.column.create",
       {{"name", "First"}, {"position", 0}},
       "unsupported_target/expression_rewrite"},
      {"live.column.move",
       {{"column_ids", QJsonArray{plain}}, {"before_position", 3}},
       "unsupported_target/expression_rewrite"},
      {"live.column.delete",
       {{"column_id", plain}, {"children_policy", "reattach_to_parent"}},
       "has_dependents/expression_references"}};
  for (const auto& entry : cases) {
    const QString refusal = session.refused(entry.tool, entry.fields);
    require(refusal == entry.refusal, std::string(entry.tool) + " answered " +
                                          refusal.toStdString() + ", not " +
                                          entry.refusal);
  }
  const QJsonObject run{
      {"level_id", named(read, "levels", "Profile drawings", "level_id")},
      {"drawing_id", QJsonObject{{"number", 1}, {"suffix", ""}}},
      {"length", 1}};
  const QString instanceCells = session.refused(
      "live.cells.set",
      {{"columns", QJsonArray{QJsonObject{{"column_id", nested},
                                          {"start_frame", 6},
                                          {"runs", QJsonArray{run}}}}},
       {"overwrite", true}});
  require(instanceCells.startsWith("incompatible_column"),
          "A cell edit on an instance column was not incompatible_column");
}

// A change to W6 data the person makes without an undo entry still makes
// the agent's read stale (content_changed): the data is in the fingerprint.
void personW6EditsMakeReadsStale() {
  Session session;
  TStageObject* rig = tree()->getStageObject(TStageObjectId::PegbarId(3));
  TXshLevelColumn* remapped = sheet()->getColumn(1)->getLevelColumn();
  TXshLevel* drawings =
      scene()->getLevelSet()->getLevel(std::wstring(L"Profile drawings"));
  const std::function<void(bool)> edits[] = {
      [rig](bool on) {
        setKey(rig->getOffsetLayer(0).m_weight.getPointer(), 0, on ? 2 : 1);
      },
      [remapped](bool on) {
        remapped->getTimeRemapParam()->setValue(
            3, TimeRemap::rowToValue(on ? 1 : 0));
      },
      [](bool on) {
        scene()->getPoseLibrary()->setBase(
            {PoseLibrary::Entry(TStageObjectId::ColumnId(0), "x", on ? 1 : 0)});
      },
      [drawings](bool on) {
        drawings->getHookSet()->getHook(0)->setAPos(TFrameId(1),
                                                    TPointD(on ? 6 : 4, 0));
      },
      [rig](bool on) {
        TDoubleKeyframe key =
            rig->getParam(TStageObject::T_Angle)->getKeyframe(0);
        key.m_expressionText = on ? "col1.rot / 2" : Expression;
        rig->getParam(TStageObject::T_Angle)->setKeyframe(0, key);
      }};
  for (const auto& edit : edits) {
    const QJsonObject read = session.inspect();
    edit(true);
    QString reason;
    try {
      session.write(
          "live.column.update", read,
          {{"column_id", named(read, "columns", "Plain", "column_id")},
           {"opacity", 0.5}});
    } catch (const Error& error) {
      reason = error.code + "/" + error.details.value("reason").toString();
    }
    edit(false);
    require(reason == "stale_target/content_changed",
            "A person's W6 change did not make the read stale: " +
                reason.toStdString());
  }
}

void namedTest(const char* name, void (*test)()) {
  try {
    test();
  } catch (const Error& error) {
    throw std::runtime_error(std::string(name) + ": " +
                             error.message.toStdString() + " " +
                             QJsonDocument(error.details)
                                 .toJson(QJsonDocument::Compact)
                                 .toStdString());
  } catch (const std::exception& error) {
    throw std::runtime_error(std::string(name) + ": " + error.what());
  }
}

}  // namespace

void runNativeLiveProfileTests() {
  buildW6Scene();
  namedTest("w6ContentIsAdmittedAsPresent", w6ContentIsAdmittedAsPresent);
  namedTest("effectReferencesNeedTheSheetsResolution",
            effectReferencesNeedTheSheetsResolution);
  namedTest("w6WritesRefusedByReason", w6WritesRefusedByReason);
  namedTest("personW6EditsMakeReadsStale", personW6EditsMakeReadsStale);
  namedTest("ordinaryWritesSucceed", ordinaryWritesSucceed);
  TUndoManager::manager()->reset();
  std::cout << "mcp-live-profile-native: PASS" << std::endl;
}
