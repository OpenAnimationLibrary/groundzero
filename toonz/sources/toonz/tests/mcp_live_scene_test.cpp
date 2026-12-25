#include "tests/mcp_live_scene_test.h"
#include "automation_live_domains.h"
#include "automation_live_drawing.h"
#include "tests/mcp_live_drawing_test.h"

#include <QByteArray>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QString>
#include <QtGlobal>
#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "automation_live.h"
#include "automation_live_core.h"
#include "automation_live_domains.h"
#include "automation_live_limits.h"
#include "automation_live_snapshot.h"
#include "tapp.h"
#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "tfx.h"
#include "tparamcontainer.h"
#include "tundo.h"
#include "toonz/fxdag.h"
#include "toonz/levelproperties.h"
#include "toonz/levelset.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/toonzscene.h"
#include "toonz/txsheethandle.h"
#include "toonz/tobjecthandle.h"
#include "toonz/tfxhandle.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

namespace {

using GroundzeroAutomation::Error;
namespace Live = GroundzeroAutomation::Live;

const QString instance = "00000000-0000-4000-8000-0000000000e1";

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

QString operation(int value) {
  return "00000000-0000-4000-8000-" +
         QString::number(value, 16).rightJustified(12, '0');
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

  QJsonObject inspect() {
    return Live::inspectScene(*m_state, {{"scene_epoch", epoch()}});
  }

  // The refusal code of an inspection that must fail.
  QString refusedInspect() {
    try {
      inspect();
    } catch (const Error& error) {
      return error.code;
    }
    return "accepted";
  }

  QString digest() {
    epoch();
    return Live::documentDigest(*m_state);
  }

  Live::SceneState& state() {
    epoch();
    return *m_state;
  }

  // The write envelope of `fields` from a fresh read `inspected`.
  QJsonObject request(const QJsonObject& inspected, QJsonObject fields) {
    fields["instance_id"]          = instance;
    fields["scene_epoch"]          = epoch();
    fields["operation_id"]         = operation(++m_operations);
    fields["expected_fingerprint"] = inspected.value("document_fingerprint");
    return fields;
  }

  // One domain write from a fresh read `inspected`.
  QJsonObject write(const QString& method, const QJsonObject& inspected,
                    QJsonObject fields) {
    return Live::runDomainTool(*m_state, method, request(inspected, fields));
  }

  // live.animation.set_keys on the camera x key at frame 10.
  QJsonObject editCameraX(const QJsonObject& target, double value) {
    return Live::runDomainTool(
        *m_state, "live.animation.set_keys",
        {{"instance_id", instance},
         {"scene_epoch", epoch()},
         {"operation_id", operation(++m_operations)},
         {"expected_fingerprint", target.value("expected_fingerprint")},
         {"object_id", target.value("object_id")},
         {"channel", "x"},
         {"unit", "inch"},
         {"keys",
          QJsonArray{QJsonObject{
              {"frame", 10}, {"value", value}, {"interpolation", "linear"}}}}});
  }

private:
  std::shared_ptr<Live::SceneState> m_state;
  int m_operations = 0;
};

TDoubleParam* cameraX() {
  return tree()
      ->getStageObject(tree()->getCurrentCameraId(), false)
      ->getParam(TStageObject::T_X);
}

void setLinearKey(TDoubleParam* curve, int frame, double value) {
  TDoubleKeyframe key(frame, value);
  key.m_type       = TDoubleKeyframe::Linear;
  key.m_isKeyframe = true;
  curve->setKeyframe(key);
}

TXshSimpleLevel* addLevel(int index) {
  auto* level =
      new TXshSimpleLevel(QString("Limit level %1").arg(index).toStdWString());
  level->setScene(scene());
  level->setType(OVL_XSHLEVEL);
  scene()->getLevelSet()->insertLevel(level);
  return level;
}

TFx* addBlur() {
  std::unique_ptr<TPersist> created(TPersist::create("STD_blurFx"));
  auto* effect = dynamic_cast<TFx*>(created.get());
  require(effect != nullptr, "The native Blur factory is unavailable");
  created.release();
  auto* graph = sheet()->getFxDag();
  graph->assignUniqueId(effect);
  effect->setNewIdentifier();
  graph->getInternalFxs()->addFx(effect);
  return effect;
}

int documentObjects() {
  int count = 0;
  for (int index = 0; index < tree()->getStageObjectCount(); ++index) {
    const auto id = tree()->getStageObject(index)->getId();
    if (!id.isColumn() || id.getIndex() < sheet()->getColumnCount()) ++count;
  }
  return count;
}

// Keys already in the scene: stage channels and the FX's scalar parameters.
int sceneKeys() {
  int keys = 0;
  for (int index = 0; index < tree()->getStageObjectCount(); ++index)
    for (int channel = 0; channel < TStageObject::T_ChannelCount; ++channel)
      keys += tree()
                  ->getStageObject(index)
                  ->getParam(TStageObject::Channel(channel))
                  ->getKeyframeCount();
  auto* effects = sheet()->getFxDag()->getInternalFxs();
  for (int index = 0; index < effects->getFxCount(); ++index) {
    auto* params = effects->getFx(index)->getParams();
    for (int param = 0; param < params->getParamCount(); ++param)
      if (auto* curve = dynamic_cast<TDoubleParam*>(params->getParam(param)))
        keys += curve->getKeyframeCount();
  }
  return keys;
}

// Rows each column of the limit scene exposes and keys.
constexpr int LimitRows = 64;

// Every root limit reached at once: 64 columns with 1024 exposure runs, 256
// levels, 128 stage objects, 3072 curve keys and 64 effect nodes.
void buildSceneAtLimits() {
  addLiveDrawingLimitLevels();
  for (int index = scene()->getLevelSet()->getLevelCount();
       index < Live::MaxLevels; ++index)
    addLevel(index);
  auto* levels   = scene()->getLevelSet();
  const int rows = LimitRows;
  const int hold = rows / (Live::MaxExposureRuns / Live::MaxRootColumns);
  for (int column = 0; column < Live::MaxRootColumns; ++column) {
    auto* level = levels->getLevel(column);
    for (int row = 0; row < rows; ++row)
      sheet()->setCell(row, column,
                       TXshCell(level, TFrameId(1 + (row / hold) % 2)));
    // Every column's stage object counts against the object limit, keyed or
    // not.
    sheet()->getStageObject(TStageObjectId::ColumnId(column));
  }
  require(sheet()->getColumnCount() == Live::MaxRootColumns,
          "The limit scene does not have exactly the column limit");
  cameraX()->clearKeyframes();
  setLinearKey(cameraX(), 0, 0);
  setLinearKey(cameraX(), 10, 1);
  int keys = sceneKeys();
  for (int column = 0; keys < Live::MaxCurveKeys; ++column) {
    auto* curve = sheet()
                      ->getStageObject(TStageObjectId::ColumnId(column))
                      ->getParam(TStageObject::T_X);
    for (int frame = 0; frame < rows && keys < Live::MaxCurveKeys; ++frame) {
      setLinearKey(curve, frame, frame);
      ++keys;
    }
  }
  for (int peg = 1; documentObjects() < Live::MaxStageObjects; ++peg)
    tree()->getStageObject(TStageObjectId::PegbarId(peg), true);
  while (sheet()->getFxDag()->getInternalFxs()->getFxCount() < Live::MaxFxNodes)
    addBlur();
  TUndoManager::manager()->reset();
}

// The scene was built behind the editor's back: its panels take it in once,
// as they would have while a person built it, so a timed write measures the
// editor's reaction to that write and not to the whole new scene.
void showSceneToEditor() {
  auto* app = TApp::instance();
  app->getCurrentScene()->notifySceneChanged(false);
  app->getCurrentXsheet()->notifyXsheetChanged();
  app->getCurrentFx()->notifyFxChanged();
  app->getCurrentObject()->notifyObjectIdChanged(false);
}

double elapsedMs(const QElapsedTimer& timer) {
  return timer.nsecsElapsed() / 1e6;
}

// The fastest of three runs: one slow run on a busy machine is not the cost.
template <typename Body>
double fastestMs(Body&& body) {
  double best = 1e9;
  for (int run = 0; run < 3; ++run) {
    QElapsedTimer timer;
    timer.start();
    body();
    best = std::min(best, elapsedMs(timer));
  }
  return best;
}

QJsonObject cameraTarget(const QJsonObject& inspected) {
  for (const QJsonValue& item : inspected.value("stage_objects").toArray())
    if (item.toObject().value("kind") == "camera")
      return {
          {"object_id", item.toObject().value("object_id")},
          {"expected_fingerprint", inspected.value("document_fingerprint")}};
  throw std::runtime_error("The limit scene has no camera");
}

void requireOneOverRefused(Session& session, const char* what,
                           const std::function<void()>& add,
                           const std::function<void()>& remove) {
  add();
  const QString code = session.refusedInspect();
  remove();
  require(code == "resource_limit",
          std::string("One ") + what +
              " over the limit was not refused: " + code.toStdString());
}

void requireRefusalsPastLimits(Session& session) {
  requireOneOverRefused(
      session, "column",
      [] {
        sheet()->setCell(
            0, Live::MaxRootColumns,
            TXshCell(scene()->getLevelSet()->getLevel(0), TFrameId(1)));
      },
      [] { sheet()->removeColumn(Live::MaxRootColumns); });
  requireOneOverRefused(
      session, "stage object",
      [] { tree()->getStageObject(TStageObjectId::PegbarId(900), true); },
      [] { tree()->removeStageObject(TStageObjectId::PegbarId(900)); });
  requireOneOverRefused(
      session, "curve key", [] { setLinearKey(cameraX(), 20, 2); },
      [] { cameraX()->deleteKeyframe(20); });
  TFx* extra = nullptr;
  requireOneOverRefused(
      session, "effect node", [&] { extra = addBlur(); },
      [&] { sheet()->getFxDag()->getInternalFxs()->removeFx(extra); });
  TXshLevel* level = nullptr;
  requireOneOverRefused(
      session, "level", [&] { level = addLevel(Live::MaxLevels); },
      [&] { scene()->getLevelSet()->removeLevel(level); });
}

QString memberId(const QJsonObject& inspected, const char* section,
                 const char* idField, const char* field, const QString& value) {
  for (const QJsonValue& item : inspected.value(section).toArray())
    if (item.toObject().value(field).toString() == value)
      return item.toObject().value(idField).toString();
  throw std::runtime_error(std::string("The limit scene has no ") + section +
                           " member with " + field + " " + value.toStdString());
}

QJsonObject firstOf(const QJsonObject& inspected, const char* section) {
  return inspected.value(section).toArray().at(0).toObject();
}

// A Blur whose value has no key: the scene's effects are listed in no fixed
// order, and an earlier test may have keyed one.
QString plainBlur(const QJsonObject& inspected) {
  for (const QJsonValue& item : inspected.value("fx").toArray()) {
    const QJsonObject effect = item.toObject();
    if (effect.value("type") != "STD_blurFx") continue;
    for (const QJsonValue& parameter : effect.value("parameters").toArray())
      if (parameter.toObject().value("name") == "value" &&
          !parameter.toObject().contains("keys"))
        return effect.value("fx_id").toString();
  }
  throw std::runtime_error("The limit scene has no Blur with a plain value");
}

// The record of an effect's `value` parameter in an inspection.
QJsonObject blurValue(const QJsonObject& inspected, const QString& fxId) {
  for (const QJsonValue& item : inspected.value("fx").toArray()) {
    const QJsonObject effect = item.toObject();
    if (effect.value("fx_id") != fxId) continue;
    for (const QJsonValue& parameter : effect.value("parameters").toArray())
      if (parameter.toObject().value("name") == "value")
        return parameter.toObject();
  }
  throw std::runtime_error("The inspection lacks the Blur's value parameter");
}

// M26: the scene lists its effects in address order, so a Blur picked by type
// alone was the fixture's keyed one in some runs, and a non-key set on an
// animated parameter is refused as ANIMATED_PARAMETER, correctly. The timed
// write's Blur is a plain one whatever the order, the keyed Blur shows its
// keys in the inspection, and a set on it is refused.
void plainBlurIsNeverTheKeyedOne() {
  Session session;
  const QJsonObject inspected = session.inspect();
  const QString keyed =
      memberId(inspected, "fx", "fx_id", "name", "Live keyed blur");
  const QString plain = plainBlur(inspected);
  require(plain != keyed, "The plain Blur picked is the keyed fixture Blur");
  require(blurValue(inspected, keyed).value("keys").toArray().size() == 2 &&
              !blurValue(inspected, plain).contains("keys"),
          "The inspection does not tell the keyed Blur from the plain one");
  QString code = "accepted";
  try {
    session.write("live.fx.parameter.set", inspected,
                  {{"fx_id", keyed}, {"parameter", "value"}, {"value", 7}});
  } catch (const Error& error) {
    code = error.code;
  }
  require(code == "ANIMATED_PARAMETER",
          "A value set on the keyed Blur was not refused as animated: " +
              code.toStdString());
}

// One representative write of a live domain: its tool and, from a fresh
// read and a round number that makes every call a change, its input.
struct LimitWrite final {
  const char* domain;
  const char* method;
  std::function<QJsonObject(const QJsonObject& inspected, int round)> fields;
  // True for a write that takes the scene under a limit (a removal): timed
  // after the refusals past the limits are proven.
  bool leavesLimits = false;
};

// One blank row before the first hold: every later cell of the column
// moves, and the scene keeps exactly its exposure runs.
QJsonObject cellsWrite(const QJsonObject& inspected, int) {
  const QJsonValue column = firstOf(inspected, "columns").value("column_id");
  return {
      {"column_ids", QJsonArray{column}}, {"start_frame", 0}, {"length", 1}};
}

// The live drawing limit fixture's level of one kind (vector or raster).
QString limitArt(const QJsonObject& inspected, const char* kind) {
  return memberId(inspected, "levels", "level_id", "name",
                  QString("Limit %1 art").arg(kind));
}

std::vector<LimitWrite> limitWrites() {
  const auto camera = [](const QJsonObject& inspected) {
    return memberId(inspected, "stage_objects", "object_id", "kind", "camera");
  };
  const auto pegbar = [](const QJsonObject& inspected) {
    return memberId(inspected, "stage_objects", "object_id", "kind", "pegbar");
  };
  return {
      {"curves", "live.animation.set_keys",
       [camera](const QJsonObject& inspected, int round) {
         const QJsonObject key{
             {"frame", 10}, {"value", 5 + round}, {"interpolation", "linear"}};
         return QJsonObject{{"object_id", camera(inspected)},
                            {"channel", "x"},
                            {"unit", "inch"},
                            {"keys", QJsonArray{key}}};
       }},
      {"cells", "live.cells.insert", cellsWrite},
      {"columns", "live.column.update",
       [](const QJsonObject& inspected, int round) {
         return QJsonObject{
             {"column_id", firstOf(inspected, "columns").value("column_id")},
             {"opacity", 0.25 + 0.125 * round}};
       }},
      {"settings", "live.scene.settings",
       [](const QJsonObject&, int round) {
         return QJsonObject{{"frame_rate", 25 + round}};
       }},
      {"settings (camera size)", "live.scene.settings",
       [](const QJsonObject&, int round) {
         return QJsonObject{{"width_px", 1280 + 2 * round},
                            {"height_px", 720},
                            {"width_in", 12.8},
                            {"height_in", 7.2}};
       }},
      {"objects", "live.object.rename",
       [pegbar](const QJsonObject& inspected, int round) {
         return QJsonObject{{"object_id", pegbar(inspected)},
                            {"name", QString("Limit peg %1").arg(round)}};
       }},
      {"cameras", "live.camera.update",
       [camera](const QJsonObject& inspected, int round) {
         return QJsonObject{{"camera_id", camera(inspected)},
                            {"width_px", 800 + 2 * round}};
       }},
      {"drawing (fill)", "live.vector.fill",
       [](const QJsonObject& inspected, int round) {
         return QJsonObject{
             {"level_id", limitArt(inspected, "vector")},
             {"drawing_id", QJsonObject{{"number", 1}, {"suffix", ""}}},
             {"sharing", "all_exposures"},
             {"coordinate_space", "drawing_native"},
             {"style_id", round % 2 == 0 ? 2 : 1},
             {"x", 0},
             {"y", 0}};
       }},
      {"drawing (order)", "live.vector.order.move",
       [](const QJsonObject& inspected, int round) {
         const bool group = round % 2 == 0;
         return QJsonObject{
             {"level_id", limitArt(inspected, "vector")},
             {"drawing_id", QJsonObject{{"number", 1}, {"suffix", ""}}},
             {"sharing", "all_exposures"},
             {"first_index", group ? 1 : 3},
             {"count", group ? 3 : 1},
             {"before_index", 0}};
       }},
      {"drawing (style)", "live.palette.update_style",
       [](const QJsonObject& inspected, int round) {
         return QJsonObject{
             {"level_id", limitArt(inspected, "vector")},
             {"style_id", 2},
             {"color",
              QJsonObject{{"r", 100 + round}, {"g", 0}, {"b", 0}, {"a", 255}}}};
       }},
      {"drawing (raster)", "live.raster.patch",
       [](const QJsonObject& inspected, int round) {
         QJsonArray pixels;
         const QJsonObject pixel{
             {"r", 10 + round}, {"g", 0}, {"b", 0}, {"a", 255}};
         for (int index = 0; index < Live::MaxLivePatchPixels; ++index)
           pixels.append(pixel);
         return QJsonObject{
             {"level_id", limitArt(inspected, "raster")},
             {"drawing_id", QJsonObject{{"number", 1}, {"suffix", ""}}},
             {"sharing", "all_exposures"},
             {"coordinate_space", "raster_pixels_lower_left"},
             {"x", 0},
             {"y", 0},
             {"width", 128},
             {"height", Live::MaxLivePatchPixels / 128},
             {"pixels", pixels}};
       }},
      {"drawing (brush)", "live.brush.stroke",
       [](const QJsonObject& inspected, int) {
         QJsonObject input =
             liveDrawingBrushInput("Limit vector art", Live::MaxLiveSamples);
         input.insert("level_id", limitArt(inspected, "vector"));
         input.insert("drawing_id", QJsonObject{{"number", 2}, {"suffix", ""}});
         return input;
       }},
      {"intake", "live.level.settings.set",
       [](const QJsonObject& inspected, int round) {
         return QJsonObject{
             {"level_id", firstOf(inspected, "levels").value("level_id")},
             {"settings", QJsonObject{{"premultiply", round % 2 == 0}}}};
       }},
      {"fx", "live.fx.parameter.set",
       [](const QJsonObject& inspected, int round) {
         return QJsonObject{{"fx_id", plainBlur(inspected)},
                            {"parameter", "value"},
                            {"value", 5 + round}};
       }},
      {"objects (removal)", "live.object.delete",
       [pegbar](const QJsonObject& inspected, int) {
         return QJsonObject{{"object_id", pegbar(inspected)},
                            {"children_policy", "reattach_to_parent"},
                            {"report_frames", QJsonArray{0}}};
       },
       true}};
}

// A write is sampled five times. Its median stays 15 percent under the 20 ms
// commit rule (R-C1) and its slowest sample within the rule itself. A rare
// stall of the editor thread, about one sample in 200 (BUGS M59), made
// "slowest of three within 17 ms" fail with no cost in the write: 66
// consecutive cell writes had a median of 11.9 ms and a slowest of 12.83 ms.
constexpr double WriteBudgetMs  = 17;
constexpr double WriteCeilingMs = 20;
constexpr int WriteSamples      = 5;

// The rule is held on the platforms the application is released for. Linux is
// built and tested but not released, and its shared runner does not keep the
// times: they are reported there.
#ifdef Q_OS_LINUX
constexpr bool WriteTimesHeld = false;
#else
constexpr bool WriteTimesHeld = true;
#endif

// The worst median and the worst single sample over the writes timed.
struct WriteTimes final {
  double median  = 0;
  double slowest = 0;
};

// A three-step write (AM-LD-1-6): the rule holds for each GUI-thread step,
// begin and finish; compute runs on a worker thread in the service and is
// reported only.
QJsonObject steppedWrite(Session& session, const LimitWrite& write,
                         const QJsonObject& inspected,
                         const QJsonObject& fields, double& elapsed) {
  const QJsonObject params = session.request(inspected, fields);
  QElapsedTimer timer;
  timer.start();
  const std::shared_ptr<Live::DomainJob> job =
      Live::beginDomainJob(session.state(), write.method, params);
  const double begin = elapsedMs(timer);
  timer.restart();
  job->compute();
  const double compute = elapsedMs(timer);
  timer.restart();
  const QJsonObject written = job->finish(session.state());
  const double finish       = elapsedMs(timer);
  qInfo("live limits steps: %s begin %.2f compute %.2f finish %.2f ms",
        write.method, begin, compute, finish);
  elapsed = std::max(begin, finish);
  return written;
}

QJsonObject timedWrite(Session& session, const LimitWrite& write, int round,
                       double& elapsed) {
  const QJsonObject inspected = session.inspect();
  const QJsonObject fields    = write.fields(inspected, round);
  QElapsedTimer timer;
  timer.start();
  try {
    if (Live::isDeferredDomainTool(write.method))
      return steppedWrite(session, write, inspected, fields, elapsed);
    const QJsonObject written = session.write(write.method, inspected, fields);
    elapsed                   = elapsedMs(timer);
    return written;
  } catch (const Error& error) {
    throw std::runtime_error(
        std::string(write.method) + " at the limits was refused: " +
        error.code.toStdString() + ": " + error.message.toStdString() + " " +
        QJsonDocument(error.details)
            .toJson(QJsonDocument::Compact)
            .toStdString());
  }
}

// Times one write of every domain five times, each from a fresh read, with
// every declared limit reached at once. The writes that leave the limits are
// a separate pass.
WriteTimes timeDomainWrites(Session& session, bool leavingLimits) {
  WriteTimes worst;
  for (const LimitWrite& write : limitWrites()) {
    if (write.leavesLimits != leavingLimits) continue;
    std::vector<double> samples;
    for (int round = 0; round < WriteSamples; ++round) {
      double elapsed            = 0;
      const QJsonObject written = timedWrite(session, write, round, elapsed);
      require(written.value("changed") == true,
              std::string(write.method) + " at the limits changed nothing");
      samples.push_back(elapsed);
    }
    std::sort(samples.begin(), samples.end());
    const double median = samples[samples.size() / 2];
    qInfo("live limits write: %s %s median %.2f, %.2f to %.2f ms over five",
          write.domain, write.method, median, samples.front(), samples.back());
    worst.median  = std::max(worst.median, median);
    worst.slowest = std::max(worst.slowest, samples.back());
  }
  return worst;
}

// The members of one section of an inspection whose entries differ from the
// same member's entry in another inspection, by handle.
QStringList changedMembers(const QJsonObject& before, const QJsonObject& after,
                           const char* section, const char* idField) {
  const auto entries = [&](const QJsonObject& inspected) {
    std::map<QString, QJsonValue> result;
    for (const QJsonValue& item : inspected.value(section).toArray())
      result[item.toObject().value(idField).toString()] = item;
    return result;
  };
  const auto left = entries(before), right = entries(after);
  QStringList changed;
  for (const auto& member : left) {
    const auto found = right.find(member.first);
    if (found == right.end() || found->second != member.second)
      changed.append(member.first);
  }
  for (const auto& member : right)
    if (!left.count(member.first)) changed.append(member.first);
  return changed;
}

// One edit made behind the live core's back, with the section it changes and
// the way back.
struct NativeEdit final {
  const char* section;
  const char* idField;
  std::function<void()> apply;
  std::function<void()> undo;
};

// A member's digest is cached while its bytes stay as they were. An edit to
// one member after an inspection that filled the cache moves that member's
// entry, no other entry, and both the fingerprint and the document digest;
// the edit undone, they return to what they were. One edit per section kind.
void editAfterCachedInspectionMovesItsEntryAndTheFingerprint() {
  TXshLevel* level = scene()->getLevelSet()->getLevel(0);
  sheet()->setCell(sheet()->getColumnCount(), 0, TXshCell(level, TFrameId(1)));
  const int column = sheet()->getColumnCount() - 1;
  TFx* effect      = addBlur();
  Session session;
  const QJsonObject first = session.inspect();
  const QString digest    = session.digest();
  const QJsonObject again = session.inspect();
  require(again.value("document_fingerprint") ==
                  first.value("document_fingerprint") &&
              session.digest() == digest,
          "An unchanged scene moved its fingerprint");

  require(level->getSimpleLevel() != nullptr,
          "The scene's first level is not a simple level");
  LevelProperties* properties   = level->getSimpleLevel()->getProperties();
  const bool premultiply        = properties->doPremultiply();
  const UCHAR opacity           = sheet()->getColumn(column)->getOpacity();
  const double cameraDefault    = cameraX()->getDefaultValue();
  const std::wstring effectName = effect->getName();
  const std::vector<NativeEdit> edits{
      {"levels", "level_id",
       [&] { properties->setDoPremultiply(!premultiply); },
       [&] { properties->setDoPremultiply(premultiply); }},
      {"columns", "column_id",
       [&] {
         sheet()->getColumn(column)->setOpacity(
             UCHAR(opacity ? opacity - 1 : 1));
       },
       [&] { sheet()->getColumn(column)->setOpacity(opacity); }},
      {"stage_objects", "object_id",
       [&] { cameraX()->setDefaultValue(cameraDefault + 1); },
       [&] { cameraX()->setDefaultValue(cameraDefault); }},
      {"fx", "fx_id", [&] { effect->setName(L"Edited by hand"); },
       [&] { effect->setName(effectName); }}};
  for (const NativeEdit& edit : edits) {
    edit.apply();
    const QJsonObject edited = session.inspect();
    require(edited.value("document_fingerprint") !=
                first.value("document_fingerprint"),
            std::string("An edit to a member of ") + edit.section +
                " left the fingerprint as it was");
    require(session.digest() != digest,
            std::string("An edit to a member of ") + edit.section +
                " left the document digest as it was");
    for (const NativeEdit& other : edits) {
      const QStringList changed =
          changedMembers(first, edited, other.section, other.idField);
      const bool sameSection = std::string(other.section) == edit.section;
      require(changed.size() == (sameSection ? 1 : 0),
              std::string("An edit to a member of ") + edit.section +
                  " moved " + std::to_string(changed.size()) + " entries of " +
                  other.section);
    }
    edit.undo();
    const QJsonObject restored = session.inspect();
    require(restored.value("document_fingerprint") ==
                    first.value("document_fingerprint") &&
                session.digest() == digest,
            std::string("Undoing an edit to a member of ") + edit.section +
                " did not return the fingerprint");
  }
  sheet()->getFxDag()->getInternalFxs()->removeFx(effect);
  sheet()->removeColumn(column);
}

// The fingerprint and every section digest are SHA-256, whichever
// implementation the platform gives it: the standard answers and the lengths
// around the 64-byte block.
void snapshotDigestIsSha256() {
  require(
      Live::snapshotDigest("abc") ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
      "The snapshot digest of abc is not its SHA-256");
  require(
      Live::sha256Hex(QByteArray()) ==
          "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
      "The SHA-256 of nothing is wrong");
  for (const int size :
       {1, 55, 56, 57, 63, 64, 65, 119, 120, 128, 1000, 1 << 20}) {
    QByteArray bytes(size, '\0');
    for (int index = 0; index < size; ++index)
      bytes[index] = char(index * 31 + size);
    const QString expected = QString::fromLatin1(
        QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    require(Live::snapshotDigest(bytes) == expected &&
                Live::sha256Hex(bytes) == expected,
            "The snapshot digest of " + std::to_string(size) +
                " bytes is not their SHA-256");
  }
}

// AM-LC-1-2: a root scene at every declared limit can be inspected within
// the inspection deadline, its document fingerprint is cheap, a key edit
// (live.animation.set_keys) at the limits fits the commit-time rule, and one
// past any limit is refused.
void inspectAtDeclaredLimits() {
  buildSceneAtLimits();
  showSceneToEditor();
  Session session;
  QJsonObject inspected;
  const double inspectMs = fastestMs([&] { inspected = session.inspect(); });
  require(inspected.value("unsupported").toArray().isEmpty(),
          "The limit scene is not qualified: " +
              QJsonDocument(inspected.value("unsupported").toArray())
                  .toJson(QJsonDocument::Compact)
                  .toStdString());
  require(inspected.value("columns").toArray().size() == Live::MaxRootColumns &&
              inspected.value("stage_objects").toArray().size() ==
                  Live::MaxStageObjects &&
              inspected.value("levels").toArray().size() == Live::MaxLevels,
          "The limit scene's inspection does not list every member");
  require(session.inspect().value("document_fingerprint") ==
              inspected.value("document_fingerprint"),
          "A second inspection of an unchanged scene moved its fingerprint");
  const double digestMs    = fastestMs([&] { session.digest(); });
  qInfo(
      "live limits: inspect %.2f ms, fingerprint %.2f ms, inspection %d bytes",
      inspectMs, digestMs,
      int(QJsonDocument(inspected).toJson(QJsonDocument::Compact).size()));
  const WriteTimes atLimits = timeDomainWrites(session, false);
  requireRefusalsPastLimits(session);
  const WriteTimes leaving = timeDomainWrites(session, true);
  // What each part of the scene costs the fingerprint, to say which limit
  // to lower if the edit is too slow.
  for (int column = 0; column < Live::MaxRootColumns; ++column)
    sheet()
        ->getStageObject(TStageObjectId::ColumnId(column))
        ->getParam(TStageObject::T_X)
        ->clearKeyframes();
  const double withoutKeys = fastestMs([&] { session.digest(); });
  for (int column = 0; column < Live::MaxRootColumns; ++column)
    sheet()->clearCells(0, column, LimitRows);
  const double withoutCells = fastestMs([&] { session.digest(); });
  qInfo(
      "live limits: fingerprint without column keys %.2f ms, also without "
      "exposures %.2f ms",
      withoutKeys, withoutCells);
  const double median  = std::max(atLimits.median, leaving.median);
  const double slowest = std::max(atLimits.slowest, leaving.slowest);
  qInfo("live limits: worst median %.2f ms, slowest write %.2f ms%s", median,
        slowest, WriteTimesHeld ? "" : " (reported, not held, on Linux)");
  if (!WriteTimesHeld) return;
  require(median <= WriteBudgetMs,
          "The median of a live write at the declared limits is over 17 ms: " +
              std::to_string(median));
  require(slowest <= WriteCeilingMs,
          "A live write at the declared limits took more than 20 ms: " +
              std::to_string(slowest));
}

// The path of the scope check's refusal of `change` made between its two
// reads, or "accepted". The change is undone before returning.
QString scopeRefusal(
    Session& session, const Live::EditScope& scope,
    const std::function<void()>& change, const std::function<void()>& restore,
    const std::function<QJsonObject(QJsonObject)>& outside = {}) {
  QString path = "accepted";
  {
    Live::ScopeCheck check(session.state(), scope);
    change();
    try {
      check.verify(outside);
    } catch (const Error& error) {
      require(
          error.code == "native_error",
          "A scope refusal is not native_error: " + error.code.toStdString());
      path = error.details.value("path").toString();
    }
  }
  restore();
  return path;
}

void requirePath(const QString& path, const QString& expected,
                 const char* what) {
  require(path == expected, std::string(what) + ": " + path.toStdString() +
                                " instead of " + expected.toStdString());
}

// R-C3, the scope half, in the core for every domain: a change to a section
// or member the edit did not declare is refused by name, a change inside
// the declared scope passes, and a part declared with a filter is compared
// outside what the filter removes.
void scopeCheckCatchesUndeclared() {
  Session session;
  const QJsonObject inspected = session.inspect();
  const QString camera =
      memberId(inspected, "stage_objects", "object_id", "kind", "camera");
  TStageObject* cameraObject =
      tree()->getStageObject(tree()->getCurrentCameraId(), false);
  TStageObject* table = tree()->getStageObject(TStageObjectId::TableId, true);
  const QString tableId =
      memberId(inspected, "stage_objects", "object_id", "name",
               QString::fromStdString(table->getName()));
  const std::string cameraName = cameraObject->getName();
  const std::string tableName  = table->getName();
  const auto renameCamera      = [&] { cameraObject->setName("Scope camera"); };
  const auto restoreCamera     = [&] { cameraObject->setName(cameraName); };
  const auto renameTable       = [&] { table->setName("Scope table"); };
  const auto restoreTable      = [&] { table->setName(tableName); };

  Live::EditScope levelsOnly;
  levelsOnly.sections = {"levels"};
  requirePath(scopeRefusal(session, levelsOnly, renameCamera, restoreCamera),
              "stage_objects",
              "A change to an undeclared section was not refused");

  Live::EditScope cameraOnly;
  cameraOnly.members["stage_objects"] = {camera};
  requirePath(scopeRefusal(session, cameraOnly, renameCamera, restoreCamera),
              "accepted", "A change to the declared member was refused");
  requirePath(scopeRefusal(session, cameraOnly, renameTable, restoreTable),
              "stage_objects[" + tableId + "]",
              "A change to an undeclared member was not refused");

  Live::EditScope cameraPart;
  cameraPart.partMembers["stage_objects"] = {camera};
  const auto withoutName                  = [](QJsonObject view) {
    QJsonArray objects;
    for (const QJsonValue& value : view.value("stage_objects").toArray()) {
      QJsonObject object = value.toObject();
      object.remove("name");
      objects.append(object);
    }
    view["stage_objects"] = objects;
    return view;
  };
  requirePath(scopeRefusal(session, cameraPart, renameCamera, restoreCamera,
                           withoutName),
              "accepted", "A change the filter removes was refused");
  requirePath(scopeRefusal(session, cameraPart, renameCamera, restoreCamera),
              ".stage_objects[0].name",
              "A change outside the declared part was not refused");

  bool refused = false;
  try {
    Live::ScopeCheck::verifyAfter(session.state(), levelsOnly);
  } catch (const Error& error) {
    refused = error.code == "native_error";
  }
  require(refused,
          "A scope check after the edit ran without a read from "
          "before it");
}

// P-LC-7, COV-05 F4: the editor creates stage objects lazily, for an existing
// column the first time anything asks and for a column past the last one when
// an empty Xsheet column is painted. Neither changes the document, its
// fingerprint, its handles, its history or its dirty flag.
void lazyStageObjectsKeepDocument() {
  auto* level      = scene()->getLevelSet()->getLevel(0);
  const int column = sheet()->getColumnCount();
  sheet()->setCell(0, column, TXshCell(level, TFrameId(1)));
  TUndoManager::manager()->reset();
  TApp::instance()->getCurrentScene()->setDirtyFlag(false);
  Session session;
  const QJsonObject before = session.inspect();
  const int count          = TUndoManager::manager()->getHistoryCount();
  sheet()->getStageObject(TStageObjectId::ColumnId(column));
  sheet()->getStageObject(TStageObjectId::ColumnId(column + 5));
  const QJsonObject after = session.inspect();
  require(after.value("document_fingerprint") ==
              before.value("document_fingerprint"),
          "A lazily created stage object moved the document fingerprint");
  require(after.value("stage_objects") == before.value("stage_objects") &&
              after.value("columns") == before.value("columns"),
          "A lazily created stage object re-issued the handles");
  require(TUndoManager::manager()->getHistoryCount() == count &&
              !TApp::instance()->getCurrentScene()->getDirtyFlag(),
          "Observing the scene added history or dirtied it");
  sheet()->removeColumn(column);
}

// P-LC-7: an existing column can have no stage object yet (the editor makes it
// the first time anything asks). The inspection makes it up front, so the
// editor's later request for it leaves the document and its handles as they
// were.
void columnWithoutObjectKeepsDocument() {
  auto* level             = scene()->getLevelSet()->getLevel(0);
  const int column        = sheet()->getColumnCount();
  const TStageObjectId id = TStageObjectId::ColumnId(column);
  sheet()->setCell(0, column, TXshCell(level, TFrameId(1)));
  if (tree()->getStageObject(id, false)) tree()->removeStageObject(id);
  require(!tree()->getStageObject(id, false),
          "The test column still has a stage object");
  TUndoManager::manager()->reset();
  TApp::instance()->getCurrentScene()->setDirtyFlag(false);
  Session session;
  const QJsonObject before = session.inspect();
  sheet()->getStageObject(id);
  const QJsonObject after = session.inspect();
  require(after.value("document_fingerprint") ==
              before.value("document_fingerprint"),
          "The editor's late stage object moved the document fingerprint");
  require(after.value("stage_objects") == before.value("stage_objects") &&
              after.value("columns") == before.value("columns"),
          "The editor's late stage object retired the handles");
  sheet()->removeColumn(column);
}

QJsonObject cameraRecord(const QJsonObject& inspected) {
  for (const QJsonValue& item : inspected.value("stage_objects").toArray())
    if (item.toObject().value("kind") == "camera") return item.toObject();
  throw std::runtime_error("The inspection lists no camera");
}

// AM-LC-1-2: a channel with no key, lock or cycle is its default in
// channel_defaults; other channels keep their full record; keys list only
// fields that differ from the native default. The fingerprint covers both.
void compactCurvesStayCovered() {
  TUndoManager::manager()->reset();
  Session session;
  cameraX()->clearKeyframes();
  setLinearKey(cameraX(), 0, 0);
  TDoubleKeyframe eased(10, 1);
  eased.m_type       = TDoubleKeyframe::SpeedInOut;
  eased.m_isKeyframe = true;
  eased.m_speedIn    = TPointD(-2, 0);
  cameraX()->setKeyframe(eased);
  const QJsonObject first  = session.inspect();
  const QJsonObject record = cameraRecord(first);
  // The compact 2D form keeps the original channel names and fingerprint.
  // MaxStageChannels also counts the four opt-in spatial channels.
  const auto defaults = record.value("channel_defaults").toObject();
  require(defaults.size() == 15, "Unexpected 2D camera channel count");
  for (const char* name : {"rotation", "x", "y", "z", "stacking_order",
                           "scale_x", "scale_y", "scale", "path", "shear_x",
                           "shear_y", "rotation_x", "rotation_y", "focus_z",
                           "aperture"})
    require(defaults.value(name).isDouble(),
            std::string("Missing 2D camera default: ") + name);

  auto* camera = tree()->getStageObject(tree()->getCurrentCameraId(), false);
  auto* scaleZ = camera->getParam(TStageObject::T_ScaleZ);
  const double original = scaleZ->getDefaultValue();
  scaleZ->setDefaultValue(1.5);
  const auto spatial = session.inspect();
  scaleZ->setDefaultValue(original);
  const auto spatialRecord = cameraRecord(spatial);
  QJsonObject expected = defaults;
  expected["am_rotation_x"] = 0.0;
  expected["am_rotation_y"] = 0.0;
  expected["am_scale_z"]    = 1.5;
  expected["am_center_z"]   = 0.0;
  require(expected.size() == Live::MaxStageChannels &&
              spatialRecord.value("channel_defaults").toObject() == expected,
          "A spatial camera does not list every channel's default");
  require(spatialRecord.value("curves") == record.value("curves"),
          "A plain spatial channel acquired a full curve record");
  require(spatial.value("document_fingerprint") !=
              first.value("document_fingerprint") &&
              session.inspect().value("document_fingerprint") ==
                  first.value("document_fingerprint"),
          "The fingerprint did not track the spatial edit and its reversal");

  const QJsonArray curves = record.value("curves").toArray();
  require(curves.size() == 1 && curves.at(0).toObject().value("channel") == "x",
          "A plain channel has a full record, or a keyed one has none");
  const QJsonArray keys   = curves.at(0).toObject().value("keys").toArray();
  const QJsonObject plain = keys.at(0).toObject();
  bool defaultsLeftOut    = plain.contains("frame") && plain.contains("type") &&
                            plain.contains("value");
  for (const char* field : {"previous_type", "is_keyframe", "step", "speed_in",
                            "speed_out", "linked_handles", "expression", "file",
                            "file_field", "similar_shape_offset"})
    defaultsLeftOut &= !plain.contains(field);
  require(defaultsLeftOut && keys.at(1).toObject().contains("speed_in"),
          "Key records do not list exactly their non-default fields: " +
              QJsonDocument(keys).toJson(QJsonDocument::Compact).toStdString());
  auto* y = tree()
                ->getStageObject(tree()->getCurrentCameraId(), false)
                ->getParam(TStageObject::T_Y);
  const double previous = y->getDefaultValue();
  y->setDefaultValue(previous + 1);
  const QJsonObject moved = session.inspect();
  y->setDefaultValue(previous);
  require(moved.value("document_fingerprint") !=
              first.value("document_fingerprint"),
          "A plain channel's default is outside the document fingerprint");
  y->setEditorLocked(true);
  const QJsonObject locked = session.inspect();
  y->setEditorLocked(false);
  require(cameraRecord(locked).value("curves").toArray().size() == 2 &&
              locked.value("document_fingerprint") !=
                  first.value("document_fingerprint"),
          "A locked channel lost its full record or its fingerprint");
}

// The curves contract (D-LS-21, AM-LS-2): a cycle on a stage base channel is
// what the detached tools admit (stageChannelCyclePolicy), so the scene stays
// qualified and other live writes go on; a cycle on the path position leaves
// the profile.
void cyclesFollowTheDetachedPolicy() {
  TUndoManager::manager()->reset();
  Session session;
  cameraX()->clearKeyframes();
  setLinearKey(cameraX(), 0, 0);
  setLinearKey(cameraX(), 10, 1);
  auto* camera = tree()->getStageObject(tree()->getCurrentCameraId(), false);
  auto* y      = camera->getParam(TStageObject::T_Y);
  y->enableCycle(true);
  const QJsonObject cycling = session.inspect();
  require(cycling.value("unsupported").toArray().isEmpty(),
          "A cycle on a stage base channel left the qualified profile");
  const QJsonObject edited = session.editCameraX(cameraTarget(cycling), 4);
  require(edited.value("changed") == true,
          "A live write was refused in a scene with a stage cycle");
  y->enableCycle(false);
  camera->getParam(TStageObject::T_Path)->enableCycle(true);
  const QJsonObject path = session.inspect();
  camera->getParam(TStageObject::T_Path)->enableCycle(false);
  require(!path.value("unsupported").toArray().isEmpty(),
          "A cycle on the path position stayed inside the profile");
}

// W6 decision 3: live.animation.set_keys lists no expression keys and
// refuses them by name; the curve is left as it was.
void expressionKeysAreNotLiveEdits() {
  TUndoManager::manager()->reset();
  Session session;
  cameraX()->clearKeyframes();
  setLinearKey(cameraX(), 0, 0);
  setLinearKey(cameraX(), 10, 1);
  const QJsonObject inspected = session.inspect();
  const QJsonObject expression{
      {"frame", 0},
      {"interpolation", "expression"},
      {"expression", QJsonObject{{"text", "1"}, {"unit", "inch"}}}};
  const QJsonObject fields{
      {"object_id", cameraTarget(inspected).value("object_id")},
      {"channel", "x"},
      {"unit", "inch"},
      {"keys", QJsonArray{expression}}};
  QString refused;
  try {
    session.write("live.animation.set_keys", inspected, fields);
  } catch (const Error& error) {
    refused = error.code + "/" + error.details.value("reason").toString();
  }
  require(refused == "unsupported_interpolation/expression_keys_not_live",
          "A live expression key was not refused by name: " +
              refused.toStdString());
  require(cameraX()->getKeyframe(0).m_type == TDoubleKeyframe::Linear,
          "A refused live expression key changed the curve");
  QJsonObject fileFields = fields;
  fileFields.insert("keys",
                    QJsonArray{QJsonObject{
                        {"frame", 0},
                        {"interpolation", "file"},
                        {"file", QJsonObject{{"curve_data_id", "curve_data_x"},
                                             {"field", 0},
                                             {"unit", "inch"}}}}});
  refused.clear();
  try {
    session.write("live.animation.set_keys", inspected, fileFields);
  } catch (const Error& error) {
    refused = error.code + "/" + error.details.value("reason").toString();
  }
  require(refused == "unsupported_interpolation/expression_keys_not_live",
          "A live file key was not refused by name: " + refused.toStdString());
  for (const QJsonValue& entry : Live::domainCatalog()) {
    const QJsonObject tool = entry.toObject();
    if (tool.value("name") != "live.animation.set_keys") continue;
    const QJsonObject input = tool.value("inputSchema").toObject();
    const QJsonObject key   = input["properties"]["keys"]["items"].toObject();
    require(!input["properties"].toObject().contains("bindings") &&
                !key["properties"].toObject().contains("expression") &&
                !key["properties"].toObject().contains("file") &&
                !key["properties"]["interpolation"]["enum"].toArray().contains(
                    "expression") &&
                !key["properties"]["interpolation"]["enum"].toArray().contains(
                    "file"),
            "live.animation.set_keys lists expression keys");
    return;
  }
  throw std::runtime_error("The live catalog lacks live.animation.set_keys");
}

// Contract w6-deformers PA-8: the live key twins list no Plastic channel
// (column_id, plastic_vertex) and refuse one by name; the curve is left as it
// was.
void plasticChannelsAreNotLiveEdits() {
  TUndoManager::manager()->reset();
  Session session;
  cameraX()->clearKeyframes();
  setLinearKey(cameraX(), 0, 0);
  const QJsonObject inspected = session.inspect();
  for (const char* field : {"column_id", "plastic_vertex"}) {
    QJsonObject fields{
        {"object_id", cameraTarget(inspected).value("object_id")},
        {"channel", "x"},
        {"unit", "inch"},
        {"keys", QJsonArray{QJsonObject{
                     {"frame", 0}, {"value", 2}, {"interpolation", "linear"}}}}};
    fields.insert(field, "Tip");
    QString refused;
    try {
      session.write("live.animation.set_keys", inspected, fields);
    } catch (const Error& error) {
      refused = error.code + "/" + error.details.value("reason").toString();
    }
    require(refused == "unsupported_target/plastic_channel_not_live",
            "A live Plastic channel was not refused by name: " +
                refused.toStdString());
    require(cameraX()->getValue(0) == 0,
            "A refused live Plastic channel changed the curve");
  }
  const QStringList twins{"live.animation.set_keys", "live.animation.delete_keys",
                          "live.animation.move_keys",
                          "live.animation.duplicate_keys",
                          "live.animation.insert_breakdown"};
  int seen = 0;
  for (const QJsonValue& entry : Live::domainCatalog()) {
    const QJsonObject tool = entry.toObject();
    if (!twins.contains(tool.value("name").toString())) continue;
    const QJsonObject properties =
        tool["inputSchema"]["properties"].toObject();
    require(!properties.contains("column_id") &&
                !properties.contains("plastic_vertex"),
            "A live key twin lists a Plastic channel field");
    ++seen;
  }
  require(seen == twins.size(), "The live catalog lacks a live key twin");
}

// Skeleton-vertex parent handles (contract w6-deformers) are not live edits:
// live.object.handles.set lists no such alternative and refuses one by name.
void skeletonVertexHandlesAreNotLiveEdits() {
  TUndoManager::manager()->reset();
  Session session;
  const QJsonObject inspected = session.inspect();
  const QJsonObject fields{
      {"object_id", cameraTarget(inspected).value("object_id")},
      {"placement_policy", "native_no_compensation"},
      {"report_frames", QJsonArray{0}},
      {"parent_handle",
       QJsonObject{{"kind", "skeleton_vertex"}, {"vertex_name", "Tip"}}}};
  QString refused;
  try {
    session.write("live.object.handles.set", inspected, fields);
  } catch (const Error& error) {
    refused = error.code + "/" + error.details.value("reason").toString();
  }
  require(refused == "unsupported_target/skeleton_vertex_not_live",
          "A live skeleton-vertex handle was not refused by name: " +
              refused.toStdString());
  require(TUndoManager::manager()->getHistoryCount() == 0,
          "A refused live skeleton-vertex handle left an undo entry");
  for (const QJsonValue& entry : Live::domainCatalog()) {
    const QJsonObject tool = entry.toObject();
    if (tool.value("name") != "live.object.handles.set") continue;
    for (const QJsonValue& choice :
         tool["inputSchema"]["properties"]["parent_handle"]["oneOf"].toArray())
      require(choice["properties"]["kind"]["const"] != "skeleton_vertex",
              "live.object.handles.set lists skeleton_vertex");
    return;
  }
  throw std::runtime_error("The live catalog lacks live.object.handles.set");
}

void named(const char* name, void (*test)()) {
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

void runNativeLiveSceneTests() {
  named("compactCurvesStayCovered", compactCurvesStayCovered);
  named("lazyStageObjectsKeepDocument", lazyStageObjectsKeepDocument);
  named("columnWithoutObjectKeepsDocument", columnWithoutObjectKeepsDocument);
  named("cyclesFollowTheDetachedPolicy", cyclesFollowTheDetachedPolicy);
  named("scopeCheckCatchesUndeclared", scopeCheckCatchesUndeclared);
  named("plainBlurIsNeverTheKeyedOne", plainBlurIsNeverTheKeyedOne);
  named("editAfterCachedInspectionMovesItsEntryAndTheFingerprint",
        editAfterCachedInspectionMovesItsEntryAndTheFingerprint);
  named("snapshotDigestIsSha256", snapshotDigestIsSha256);
  named("inspectAtDeclaredLimits", inspectAtDeclaredLimits);
  named("expressionKeysAreNotLiveEdits", expressionKeysAreNotLiveEdits);
  TUndoManager::manager()->reset();
  named("plasticChannelsAreNotLiveEdits", plasticChannelsAreNotLiveEdits);
  TUndoManager::manager()->reset();
  named("skeletonVertexHandlesAreNotLiveEdits",
        skeletonVertexHandlesAreNotLiveEdits);
  TUndoManager::manager()->reset();
}
