#include "tests/mcp_live_drawing_test.h"

#include <QAbstractEventDispatcher>
#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPair>
#include <QSaveFile>
#include <QWidget>

#include <algorithm>
#include <functional>
#include <stdexcept>
#include <vector>

#include "automation_drawing_common.h"
#include "automation_drawing_digest.h"
#include "automation_live.h"
#include "automation_live_core.h"
#include "automation_live_domains.h"
#include "automation_live_drawing.h"
#include "automation_live_history.h"
#include "automation_live_protocol.h"
#include "tapp.h"
#include "tcolorstyles.h"
#include "tsimplecolorstyles.h"
#include "tpalette.h"
#include "trasterimage.h"
#include "tstroke.h"
#include "tundo.h"
#include "tvectorimage.h"
#include "tools/imagegrouping.h"
#include "tools/strokeselection.h"
#include "tools/tool.h"
#include "tools/toolhandle.h"
#include "toonz/levelproperties.h"
#include "toonz/levelset.h"
#include "toonz/toonzscene.h"
#include "toonz/tframehandle.h"
#include "toonz/tproject.h"
#include "toonz/tscenehandle.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshlevelhandle.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"
#include "toonzqt/selection.h"
#include "toonzqt/tselectionhandle.h"

namespace {

using GroundzeroAutomation::Error;
namespace Live    = GroundzeroAutomation::Live;
namespace Drawing = GroundzeroAutomation::DrawingCommon;

const QString instance  = "00000000-0000-4000-8000-0000000000d1";
const QString artName   = "LiveArt";
const QString paintName = "paint";
const TFrameId first(1);

void require(bool condition, const QString& message) {
  if (!condition) throw std::runtime_error(message.toStdString());
}

QString operation(int value) {
  return "00000000-0000-4000-8000-" +
         QString::number(value, 16).rightJustified(12, '0');
}

ToonzScene* scene() { return TApp::instance()->getCurrentScene()->getScene(); }
TXsheet* sheet() { return scene()->getXsheet(); }
TUndoManager* history() { return TUndoManager::manager(); }

void writeJson(const QString& path, const QJsonObject& value) {
  QSaveFile file(path);
  require(file.open(QIODevice::WriteOnly) &&
              file.write(QJsonDocument(value).toJson()) >= 0 && file.commit(),
          "Cannot write " + path);
}

TXshSimpleLevel* level(const QString& name) {
  TXshLevel* found = scene()->getLevelSet()->getLevel(name.toStdWString());
  require(found && found->getSimpleLevel(), "Missing fixture level " + name);
  return found->getSimpleLevel();
}

QString digestOf(TXshSimpleLevel* target) {
  return GroundzeroAutomation::drawingContentDigest(
      target->getFrame(first, false));
}

TVectorImageP art() { return level(artName)->getFrame(first, false); }

// palette.inspect's record of one style, without what the palette's current
// frame changes: the keys, and the colour of a style with none.
QJsonObject styleRecord(int id) {
  TPalette* palette = level(artName)->getPalette();
  QJsonArray frames, animation;
  for (const auto& key : palette->getStyleAnimation(id)) {
    frames.append(key.first);
    animation.append(QJsonObject{
        {"frame", key.first},
        {"timing", static_cast<int>(key.second.interpolation.timing)},
        {"color_space", static_cast<int>(key.second.interpolation.space)},
        {"color", Drawing::colorJson(key.second.style->getMainColor())}});
  }
  QJsonObject record{{"keyframes", frames}, {"animation", animation}};
  if (frames.isEmpty())
    record.insert("color",
                  Drawing::colorJson(palette->getStyle(id)->getMainColor()));
  return record;
}

// ------------------------------------------------------------- fixture

TStroke* polyline(const std::vector<TPointD>& corners, bool closed, int style) {
  std::vector<TThickPoint> points;
  for (size_t index = 0; index + 1 < corners.size(); ++index) {
    points.emplace_back(corners[index], 2.0);
    points.emplace_back((corners[index] + corners[index + 1]) * 0.5, 2.0);
  }
  points.emplace_back(corners.back(), 2.0);
  auto* stroke = new TStroke(points);
  stroke->setStyle(style);
  if (closed) stroke->setSelfLoop(true);
  return stroke;
}

// A: a closed square (a region to fill); B, C, D: short lines; B and C
// grouped inside the group of B, C, D (two levels deep).
TVectorImageP artDrawing(TPalette* palette) {
  TVectorImageP image = new TVectorImage();
  image->setPalette(palette);
  image->addStroke(polyline(
      {{-40, -40}, {40, -40}, {40, 40}, {-40, 40}, {-40, -40}}, true, 1));
  for (int line = 0; line < 3; ++line)
    image->addStroke(
        polyline({{60.0 + 10 * line, -20}, {60.0 + 10 * line, 20}}, false, 1));
  image->group(1, 2);
  image->group(1, 3);
  image->findRegions();
  return image;
}

// Styles 2 (plain), 3 (keyed at frames 0 and 10), 4 (linked to a studio
// palette).
void artPalette(TPalette* palette) {
  TPalette::Page* page = palette->getPage(0);
  std::vector<int> ids;
  for (const TPixel32& colour :
       {TPixel32(200, 30, 30, 255), TPixel32(30, 30, 200, 255),
        TPixel32(30, 160, 30, 255)})
    ids.push_back(page->getStyleId(page->addStyle(colour)));
  require(ids == std::vector<int>{2, 3, 4},
          "The fixture palette did not number its styles 2, 3 and 4");
  TPalette::StyleAnimation keys;
  for (int frame : {0, 10})
    keys.emplace(frame,
                 TPalette::StyleKey{TColorStyleP(new TSolidColorStyle(
                                        frame ? TPixel32(0, 200, 200, 255)
                                              : TPixel32(30, 30, 200, 255))),
                                    {}});
  palette->replaceStyleAnimation(3, keys, *palette->getStyle(3));
  palette->getStyle(4)->setGlobalName(L"+studio-linked");
}

void expose(TXshLevel* exposed) {
  const int column = sheet()->getColumnCount();
  sheet()->exposeLevel(0, column, exposed);
  sheet()->getStageObject(TStageObjectId::ColumnId(column));
}

// The editor saves the level to its file and loads it again, so the drawing
// in memory is the one the oracle's worker reopens.
void saveAndReload(TXshSimpleLevel* made) {
  const TFilePath path = scene()->decodeFilePath(made->getPath());
  made->setDirtyFlag(true);
  made->save();
  scene()->getLevelSet()->removeLevel(made);
  TXshLevel* loaded = scene()->loadLevel(path);
  require(loaded && loaded->getSimpleLevel(),
          "The drawing fixture did not load again");
  expose(loaded);
}

void writePaint(const QString& folder) {
  require(QDir().mkpath(folder), "Cannot create " + folder);
  QImage image(16, 16, QImage::Format_ARGB32);
  image.fill(QColor(40, 120, 200, 255));
  image.setDotsPerMeterX(2835);
  image.setDotsPerMeterY(2835);
  require(image.save(folder + "/paint.0001.png", "PNG"),
          "Cannot write the paint fixture");
}

// LiveArt (vector) and paint (RGBA8, 16 x 16) saved under +drawings, loaded,
// exposed in two columns; history reset, scene clean. Their files are copied
// to `drawings` for the oracle cases.
void buildDrawingScene(const QString& drawings) {
  auto* made = scene()
                   ->createNewLevel(PLI_XSHLEVEL, artName.toStdWString())
                   ->getSimpleLevel();
  require(made, "The vector fixture level was not created");
  artPalette(made->getPalette());
  made->setFrame(first, artDrawing(made->getPalette()).getPointer());
  saveAndReload(made);
  const QString folder =
      scene()->decodeFilePath(TFilePath(L"+drawings")).getQString();
  writePaint(folder);
  TXshLevel* paint =
      scene()->loadLevel(TFilePath((folder + "/paint..png").toStdWString()));
  require(paint && paint->getSimpleLevel(), "The paint fixture did not load");
  // Custom DPI, as the worker's editable import makes it (see the intake
  // test's fixture).
  paint->getSimpleLevel()->getProperties()->setDpiPolicy(
      LevelProperties::DP_CustomDpi);
  paint->getSimpleLevel()->getProperties()->setDpi(72);
  expose(paint);
  require(QDir().mkpath(drawings), "Cannot create " + drawings);
  for (const QString& name :
       QDir(folder).entryList({"LiveArt.pli", "paint.*.png"}, QDir::Files)) {
    QFile::remove(drawings + "/" + name);
    require(QFile::copy(folder + "/" + name, drawings + "/" + name),
            "Cannot copy the fixture file " + name);
  }
  TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
  QCoreApplication::processEvents();
  history()->reset();
  TApp::instance()->getCurrentScene()->setDirtyFlag(false);
}

// ------------------------------------------------------------- session

class Session final {
public:
  Session() : m_state(Live::createSceneState(instance)) {}

  QJsonObject inspect() {
    const QString epoch =
        Live::refreshScene(*m_state).value("scene_epoch").toString();
    return Live::inspectScene(*m_state, {{"scene_epoch", epoch}});
  }

  QString levelId(const QJsonObject& read, const QString& name) {
    for (const QJsonValue& entry : read.value("levels").toArray())
      if (entry.toObject().value("name") == name)
        return entry.toObject().value("level_id").toString();
    throw std::runtime_error("The live inspection lacks a fixture level");
  }

  // The write envelope (R-T2) around `fields`, with {"$level": name}
  // replaced by the live handle of that level.
  QJsonObject request(const QJsonObject& read, QJsonObject fields) {
    if (fields.value("level_id").isObject())
      fields.insert(
          "level_id",
          levelId(
              read,
              fields.value("level_id").toObject().value("$level").toString()));
    fields.insert("instance_id", instance);
    fields.insert("scene_epoch", read.value("scene_epoch"));
    fields.insert("operation_id", operation(++m_operations));
    if (!fields.contains("expected_fingerprint"))
      fields.insert("expected_fingerprint", read.value("document_fingerprint"));
    return fields;
  }

  QJsonObject write(const QString& method, const QJsonObject& fields) {
    QJsonObject result;
    try {
      // The service validates every call against the live schema first.
      const QJsonObject params = request(inspect(), fields);
      Live::validateParams(method, params);
      result = Live::runDomainTool(*m_state, method, params);
    } catch (const Error& error) {
      throw std::runtime_error(
          (method + " was refused: " + error.code + ": " + error.message + " " +
           QString::fromUtf8(
               QJsonDocument(error.details).toJson(QJsonDocument::Compact)))
              .toStdString());
    }
    require(QJsonDocument(result).toJson(QJsonDocument::Compact).size() <= 4096,
            method + "'s result exceeds the 4096-byte receipt");
    return result;
  }

  // The refusal's code and reason; the history and the drawing must not move.
  QPair<QString, QString> refused(const QString& method,
                                  const QJsonObject& params) {
    const int count       = history()->getHistoryCount();
    const int index       = history()->getCurrentHistoryIndex();
    const QString drawing = digestOf(level(artName));
    try {
      Live::runDomainTool(*m_state, method, params);
    } catch (const Error& error) {
      require(history()->getHistoryCount() == count &&
                  history()->getCurrentHistoryIndex() == index &&
                  digestOf(level(artName)) == drawing,
              "A refused live drawing write changed something: " + error.code);
      return {error.code, error.details.value("reason").toString() +
                              error.details.value("limit").toString()};
    }
    throw std::runtime_error(
        ("A live drawing write was not refused: " + method).toStdString());
  }

  // Step 1 of a three-step write (AM-LD-1-6), validated as the service does.
  std::shared_ptr<Live::DomainJob> begin(const QString& method,
                                         const QJsonObject& fields) {
    const QJsonObject params = request(inspect(), fields);
    Live::validateParams(method, params);
    return Live::beginDomainJob(*m_state, method, params);
  }

  Live::SceneState& state() { return *m_state; }

  QJsonObject undo(const QJsonObject& written) {
    const QJsonObject read = inspect();
    return Live::historyStep(
        *m_state,
        {{"instance_id", instance},
         {"scene_epoch", read.value("scene_epoch")},
         {"operation_id", operation(++m_operations)},
         {"entry_id", written.value("history").toObject().value("entry_id")},
         {"history_token", read.value("history").toObject().value("token")}},
        false);
  }

private:
  std::shared_ptr<Live::SceneState> m_state;
  int m_operations = 0;
};

// ------------------------------------------------------- tool inputs

QJsonObject target(const QString& name, bool drawing = true) {
  QJsonObject fields{{"level_id", QJsonObject{{"$level", name}}}};
  if (drawing) {
    fields.insert("drawing_id", QJsonObject{{"number", 1}, {"suffix", ""}});
    fields.insert("sharing", "all_exposures");
  }
  return fields;
}

QJsonObject with(QJsonObject base, const QJsonObject& more) {
  for (auto it = more.begin(); it != more.end(); ++it)
    base.insert(it.key(), it.value());
  return base;
}

}  // namespace

QJsonObject liveDrawingBrushInput(const QString& levelName, int samples) {
  QJsonArray points;
  for (int index = 0; index < samples; ++index)
    points.append(QJsonObject{{"x", -30.0 + 60.0 * index / (samples - 1)},
                              {"y", -60.0 + 3.0 * index},
                              {"t_ms", 8.0 * index}});
  const QJsonObject brush{{"engine", "vector"},
                          {"style_id", 1},
                          {"size", QJsonObject{{"min", 3}, {"max", 3}}},
                          {"accuracy", 20},
                          {"smooth", 0},
                          {"pressure_sensitivity", false},
                          {"break_sharp_angles", false},
                          {"fluid_width", 0},
                          {"cap", "round"},
                          {"join", "round"},
                          {"miter_limit", 4},
                          {"paint_mode", "normal"},
                          {"draw_order", "over_all"},
                          {"auto_close", false},
                          {"auto_fill", false},
                          {"auto_group", false},
                          {"art_layer", "off"},
                          {"fitting", QJsonObject{{"pixel_size", 1}}}};
  return with(target(levelName),
              {{"brush", brush},
               {"samples", points},
               {"pressure_input", "none"},
               {"assistance", QJsonObject{{"mode", "off"}}}});
}

namespace {

QJsonObject brushInput() { return liveDrawingBrushInput(artName, 12); }

QJsonObject fillInput(int style) {
  return with(target(artName), {{"coordinate_space", "drawing_native"},
                                {"style_id", style},
                                {"x", 0},
                                {"y", 0}});
}

QJsonObject patchInput(int red) {
  QJsonArray pixels;
  for (int index = 0; index < 4; ++index)
    pixels.append(QJsonObject{{"r", red}, {"g", 10}, {"b", 10}, {"a", 255}});
  return with(target(paintName),
              {{"coordinate_space", "raster_pixels_lower_left"},
               {"x", 3},
               {"y", 5},
               {"width", 2},
               {"height", 2},
               {"pixels", pixels}});
}

QJsonObject styleInput(int style, int red, int keyframe = -1) {
  QJsonObject fields = with(
      target(artName, false),
      {{"style_id", style},
       {"color", QJsonObject{{"r", red}, {"g", 20}, {"b", 20}, {"a", 255}}}});
  if (keyframe >= 0) fields.insert("keyframe", keyframe);
  return fields;
}

QJsonObject groupInput(const QString& tool, int firstIndex, int count,
                       int before = -1, int depth = 0) {
  QJsonObject fields = with(target(artName), {{"first_index", firstIndex}});
  if (tool != "vector.group.remove") fields.insert("count", count);
  if (before >= 0) fields.insert("before_index", before);
  if (depth > 0) fields.insert("parent_depth", depth);
  return fields;
}

// ------------------------------------------------------------- oracle

// One case for ci-scripts/mcp_live_drawing_oracle.py: the scene before, the
// level files, the detached input (level by name) and, per GUI route, the
// record the oracle compares with the detached tool's: the drawing's
// content digest, or the palette.inspect record of the style.
class OracleCase final {
public:
  OracleCase(const QString& folder, const QString& name,
             const QString& drawings)
      : m_folder(folder + "/drawing-oracle/" + name) {
    require(QDir().mkpath(m_folder + "/scenes") &&
                QDir().mkpath(m_folder + "/drawings"),
            "Cannot create the drawing oracle case folder");
    for (const QString& file : QDir(drawings).entryList(QDir::Files))
      require(
          QFile::copy(drawings + "/" + file, m_folder + "/drawings/" + file),
          "Cannot copy " + file);
    scene()->saveCopy(
        TFilePath((m_folder + "/scenes/before.tnz").toStdWString()));
  }
  void record(const QString& route, const QJsonValue& value) {
    m_records.insert(route, value);
  }
  void finish(const QString& tool, const QJsonObject& input,
              const QString& kind) {
    writeJson(m_folder + "/case.json",
              {{"tool", tool},
               {"input", input},
               {"kind", kind},
               {"level", input.value("level_id").toObject().value("$level")},
               {"style_id", input.value("style_id")},
               {"records", m_records}});
  }

private:
  QString m_folder;
  QJsonObject m_records;
};

// ------------------------------------------------------- editor routes

// The person's own Group, Ungroup and Back on a selection of `indices`,
// through the editor's TGroupCommand on the current tool's drawing.
void editorGroupCommand(const std::vector<int>& indices,
                        const QString& command) {
  TApp* app = TApp::instance();
  app->getCurrentLevel()->setLevel(level(artName));
  app->getCurrentFrame()->setFid(first);
  app->getCurrentTool()->setTool("T_Selection");
  TTool* tool = app->getCurrentTool()->getTool();
  require(tool && TVectorImageP(tool->getImage(true)),
          "The selection tool does not show the fixture drawing");
  StrokeSelection selection;
  selection.setImage(TVectorImageP(tool->getImage(true)));
  for (int index : indices) selection.select(index, true);
  TGroupCommand* group = selection.getGroupCommand();
  group->setSelection(&selection);
  // The index, not the count: a new entry discards the redo branch.
  const int before = history()->getCurrentHistoryIndex();
  if (command == "group") group->group();
  if (command == "ungroup") group->ungroup();
  if (command == "back") group->back();
  require(history()->getCurrentHistoryIndex() == before + 1,
          "The editor's " + command + " was not one history entry");
  app->getCurrentTool()->setTool("T_Hand");
}

// --------------------------------------------------------------- cases

// One live write, three ways where the editor has the command: one owned
// entry that dirties the level, undo and redo restore the drawing exactly,
// and an oracle case. Leaves the fixture as it was.
void oneEntryThreeWays(Session& session, const QString& folder,
                       const QString& drawings, const QString& name,
                       const QString& tool, const QJsonObject& input,
                       const std::function<void()>& editor) {
  const bool style      = tool == "palette.update_style";
  const QString subject = tool == "raster.patch" ? paintName : artName;
  const int styleId     = input.value("style_id").toInt();
  const auto current    = [&]() -> QJsonValue {
    return style ? QJsonValue(styleRecord(styleId))
                 : QJsonValue(digestOf(level(subject)));
  };
  OracleCase oracle(folder, name, drawings);
  const QJsonValue before = current();
  const int index         = history()->getCurrentHistoryIndex();
  level(subject)->setDirtyFlag(false);
  const QJsonObject result = session.write("live." + tool, input);
  require(result.value("changed") == true &&
              result.value("history").toObject().value("entries_added") == 1 &&
              history()->getCurrentHistoryIndex() == index + 1,
          "live." + tool + " was not one history entry");
  require(level(subject)->getDirtyFlag(),
          "live." + tool + " did not mark its level dirty");
  const QJsonValue after = current();
  require(after != before, "live." + tool + " changed nothing");
  oracle.record("live", after);
  require(history()->undo() && current() == before,
          "Undo of live." + tool + " did not restore the drawing exactly");
  require(history()->redo() && current() == after,
          "Redo of live." + tool + " did not give its result again");
  require(history()->undo() && current() == before,
          "A second undo of live." + tool + " did not restore the drawing");
  if (editor) {
    editor();
    oracle.record("editor", current());
    require(history()->undo() && current() == before,
            "Undo of the editor's route did not restore the fixture");
  }
  oracle.finish(tool, input, style ? "style" : "drawing");
}

void threeWayCases(Session& session, const QString& folder,
                   const QString& drawings) {
  oneEntryThreeWays(session, folder, drawings, "brush-stroke", "brush.stroke",
                    brushInput(), nullptr);
  oneEntryThreeWays(session, folder, drawings, "vector-fill", "vector.fill",
                    fillInput(2), nullptr);
  oneEntryThreeWays(session, folder, drawings, "raster-patch", "raster.patch",
                    patchInput(250), nullptr);
  oneEntryThreeWays(session, folder, drawings, "style-update",
                    "palette.update_style", styleInput(2, 120), nullptr);
  oneEntryThreeWays(session, folder, drawings, "group-create",
                    "vector.group.create",
                    groupInput("vector.group.create", 0, 4),
                    [] { editorGroupCommand({0, 1, 2, 3}, "group"); });
  oneEntryThreeWays(session, folder, drawings, "group-remove",
                    "vector.group.remove",
                    groupInput("vector.group.remove", 1, 0),
                    [] { editorGroupCommand({1, 2, 3}, "ungroup"); });
  oneEntryThreeWays(session, folder, drawings, "order-move",
                    "vector.order.move",
                    groupInput("vector.order.move", 1, 3, 0),
                    [] { editorGroupCommand({1, 2, 3}, "back"); });
}

// DRW-22 F2: a person's edit makes the agent's read stale, and the agent's
// undo never reverses the person's step.
void concurrentEdits(Session& session) {
  const QJsonObject read = session.inspect();
  editorGroupCommand({1, 2, 3}, "ungroup");
  const auto stale =
      session.refused("live.vector.fill", session.request(read, fillInput(2)));
  require(
      stale.first == "stale_target",
      "A write read before the person's edit was not stale: " + stale.first);
  require(history()->undo(), "Undo of the person's ungroup failed");
  const QJsonObject agent = session.write("live.vector.fill", fillInput(3));
  editorGroupCommand({1, 2, 3}, "ungroup");
  const QString person = digestOf(level(artName));
  bool refused         = false;
  try {
    session.undo(agent);
  } catch (const Error& error) {
    refused = error.code == "history_not_owned";
  }
  require(refused && digestOf(level(artName)) == person,
          "An agent undo reached past the person's step");
  require(history()->undo() && history()->undo(),
          "The fixture could not be restored after the concurrent case");
  // AM-LD-1-6: the person edits while the write computes off the GUI thread;
  // its finish is stale and changes nothing, never a merge.
  for (const QString& method :
       {QString("live.vector.fill"), QString("live.raster.patch")}) {
    const std::shared_ptr<Live::DomainJob> job = session.begin(
        method, method == "live.vector.fill" ? fillInput(2) : patchInput(66));
    editorGroupCommand({1, 2, 3}, "ungroup");
    job->compute();
    const int index     = history()->getCurrentHistoryIndex();
    const QString art   = digestOf(level(artName));
    const QString paint = digestOf(level(paintName));
    QString code        = "accepted";
    try {
      job->finish(session.state());
    } catch (const Error& error) {
      code = error.code;
    }
    require(code == "stale_target" &&
                history()->getCurrentHistoryIndex() == index &&
                digestOf(level(artName)) == art &&
                digestOf(level(paintName)) == paint,
            method + " merged a person's edit made while it computed: " + code);
    require(history()->undo(), "Undo of the person's ungroup failed");
  }
}

// QLT-05 #4: a step after the native change of a live raster patch fails: the
// result is native_error with one owned entry and the mutation marked
// started, nothing is rolled back, one Undo restores the drawing exactly, and
// the fingerprint read before the edit is stale.
void faultedPatchIsOneUndoableEntry(Session& session) {
  const QString before = digestOf(level(paintName));
  const int index      = history()->getCurrentHistoryIndex();
  const QJsonObject params =
      session.request(session.inspect(), patchInput(250));
  Live::validateParams("live.raster.patch", params);
  Live::resetMutationStarted(session.state());
  Live::setLiveCommitFault("drawing");
  QString code;
  QJsonObject details;
  try {
    Live::runDomainTool(session.state(), "live.raster.patch", params);
  } catch (const Error& error) {
    code    = error.code;
    details = error.details;
  }
  Live::setLiveCommitFault({});
  const QJsonObject added = details.value("history").toObject();
  require(code == "native_error" && added.value("entries_added") == 1 &&
              !added.value("entry_id").toString().isEmpty() &&
              Live::mutationStarted(session.state()),
          "A failure after the patch's native change was not reported as one "
          "started, owned entry");
  require(history()->getCurrentHistoryIndex() == index + 1 &&
              history()->getHistoryCount() == index + 1 &&
              digestOf(level(paintName)) != before,
          "A failure after the patch's native change hid the change it left, "
          "or left more than one history entry");
  require(history()->undo() && digestOf(level(paintName)) == before &&
              history()->getCurrentHistoryIndex() == index,
          "One Undo did not restore the drawing the failed patch changed");
  require(history()->redo() && digestOf(level(paintName)) != before,
          "Redo of the failed patch did not give its change again");
  require(history()->undo(), "Final undo of the failed patch failed");
  require(session.refused("live.raster.patch", params).first == "stale_target",
          "The fingerprint read before the failed patch was still current");
  Live::resetMutationStarted(session.state());
}

// W8-13: a step after the native change of a live raster patch fails before
// its entry exists: the drawing is restored, no entry is added, the mutation
// is not marked started, and the same patch then adds one entry.
void faultedPatchIsRestored(Session& session) {
  const QString before = digestOf(level(paintName));
  const int index      = history()->getCurrentHistoryIndex();
  const int count      = history()->getHistoryCount();
  const QJsonObject params =
      session.request(session.inspect(), patchInput(250));
  Live::validateParams("live.raster.patch", params);
  Live::resetMutationStarted(session.state());
  Live::setLiveCommitFault("drawing", Live::LiveFaultStage::BeforeEntry);
  QString code;
  QJsonObject details;
  try {
    Live::runDomainTool(session.state(), "live.raster.patch", params);
  } catch (const Error& error) {
    code    = error.code;
    details = error.details;
  }
  Live::setLiveCommitFault({});
  const QJsonObject added = details.value("history").toObject();
  require(code == "native_error" && details.value("restored").toBool() &&
              added.value("entries_added") == 0 &&
              !Live::mutationStarted(session.state()),
          "A failure before the patch's entry was not reported as a restored "
          "edit");
  require(digestOf(level(paintName)) == before &&
              history()->getCurrentHistoryIndex() == index &&
              history()->getHistoryCount() == count,
          "A failure before the patch's entry left the change or moved the "
          "history");
  session.write("live.raster.patch", patchInput(250));
  require(history()->getCurrentHistoryIndex() == index + 1 &&
              digestOf(level(paintName)) != before,
          "The patch did not add one entry once the fault was gone");
  require(history()->undo() && digestOf(level(paintName)) == before,
          "One Undo did not restore the drawing after the restored patch");
}

// DRW-09 #4: a locked palette and a linked style are refused; an animated
// style needs its keyframe and keeps its other keys; undo and redo exact.
void paletteHandling(Session& session) {
  TPalette* palette = level(artName)->getPalette();
  palette->setIsLocked(true);
  const auto locked =
      session.refused("live.palette.update_style",
                      session.request(session.inspect(), styleInput(2, 90)));
  palette->setIsLocked(false);
  require(locked.first == "locked",
          "A locked palette was edited: " + locked.first);
  const auto linked =
      session.refused("live.palette.update_style",
                      session.request(session.inspect(), styleInput(4, 90)));
  require(linked.first == "unsupported_style",
          "A linked style was edited: " + linked.first);
  const auto unkeyed =
      session.refused("live.palette.update_style",
                      session.request(session.inspect(), styleInput(3, 90)));
  require(
      unkeyed.first == "invalid_params",
      "An animated style was edited without its keyframe: " + unkeyed.first);
  const QJsonObject before = styleRecord(3);
  session.write("live.palette.update_style", styleInput(3, 90, 10));
  const QJsonObject after = styleRecord(3);
  const QJsonArray keys   = after.value("animation").toArray();
  require(keys.size() == 2 &&
              keys.at(0) == before.value("animation").toArray().at(0) &&
              keys.at(1).toObject().value("color").toObject().value("r") == 90,
          "The animated style edit did not keep its other key");
  require(history()->undo() && styleRecord(3) == before,
          "Undo of the animated style edit was not exact");
  require(history()->redo() && styleRecord(3) == after,
          "Redo of the animated style edit was not exact");
  require(history()->undo(), "The keyed style could not be restored");
}

// DRW-12 #4: the raster undo keeps the changed tile, not the drawing, and
// gives the exact pixels back on the held drawing id.
QJsonObject rasterTiles(Session& session) {
  TXshSimpleLevel* paint = level(paintName);
  const QString before   = digestOf(paint);
  session.write("live.raster.patch", patchInput(77));
  TUndo* entry   = history()->getUndoItem(history()->getCurrentHistoryIndex());
  const int size = entry ? entry->getSize() : -1;
  const QString after = digestOf(paint);
  require(size > 0 && size < 16 * 16 * 4,
          "The raster patch undo does not keep only the changed tile");
  require(history()->undo() && digestOf(paint) == before && paint->isFid(first),
          "Undo of the raster patch was not exact on the held drawing");
  require(history()->redo() && digestOf(paint) == after,
          "Redo of the raster patch was not exact");
  require(history()->undo(), "The paint fixture could not be restored");
  return {{"undo_bytes", size}};
}

// DRW-06 F3 (P-NG-9, P-LD-8): the person entered the outer group and
// selected stroke D; an agent nested write keeps both by stroke identity.
void nestedContextAndSelection(Session& session) {
  TApp::instance()->getCurrentTool()->setTool("T_Hand");
  for (const QString tool : {"vector.order.move", "vector.group.remove"}) {
    TVectorImageP image = art();
    require(image->enterGroup(3) && image->isInsideGroup() == 1,
            "The fixture's outer group could not be entered");
    const int memberD = image->getStroke(3)->getId();
    StrokeSelection selection;
    selection.setImage(image);
    selection.select(3, true);
    selection.makeCurrent();
    const QJsonObject input  = tool == "vector.order.move"
                                   ? groupInput(tool, 3, 1, 1, 1)
                                   : groupInput(tool, 1, 0, -1, 1);
    const QJsonObject result = session.write("live." + tool, input);
    TVectorImageP now        = art();
    int indexD               = -1;
    for (UINT index = 0; index < now->getStrokeCount(); ++index)
      if (now->getStroke(index)->getId() == memberD) indexD = int(index);
    require(result.value("selection_followed") == "same" &&
                selection.getImage().getPointer() == now.getPointer() &&
                selection.getSelection().size() == 1 &&
                selection.isSelected(indexD),
            tool + " lost the person's stroke selection");
    require(now->isInsideGroup() == 1 && now->isEnteredGroupStroke(indexD),
            tool + " lost the person's entered group");
    require(history()->undo(), "The nested write could not be undone");
    selection.selectNone();
    TApp::instance()->getCurrentSelection()->setSelection(nullptr);
    art()->exitGroup();
  }
}

// D-LD-6 and D-LD-11: a held mouse refuses, and so does a drawing past the
// live stroke limit.
void refusals(Session& session) {
  QWidget grabber;
  grabber.show();
  grabber.grabMouse();
  const auto busy = session.refused(
      "live.vector.fill", session.request(session.inspect(), fillInput(2)));
  grabber.releaseMouse();
  require(busy.first == "gui_busy",
          "A held mouse did not refuse: " + busy.first);
  TVectorImageP image = art();
  while (int(image->getStrokeCount()) <= Live::MaxLiveVectorStrokes)
    image->addStroke(polyline({{0, 90}, {5, 95}}, false, 1));
  const auto limit = session.refused(
      "live.vector.order.move",
      session.request(session.inspect(),
                      groupInput("vector.order.move", 1, 3, 0)));
  require(limit.first == "resource_limit" && limit.second == "vector_strokes",
          "A drawing past the live stroke limit was written: " + limit.first);
  std::vector<int> added;
  for (int index = 4; index < int(image->getStrokeCount()); ++index)
    added.push_back(index);
  image->removeStrokes(added, true, true);
}

// P-LD-7: the private context never switches the person's project.
void privateContextKeepsProject(Session& session) {
  const TFilePath project =
      TProjectManager::instance()->getCurrentProjectPath();
  session.write("live.vector.fill", fillInput(2));
  require(TProjectManager::instance()->getCurrentProjectPath() == project,
          "A live drawing write switched the person's project");
  require(history()->undo(), "The fill could not be undone");
}

// P-LD-4 for the routes the editor exposes here: one entry, the history
// generation moves, no event is dispatched, undo is exact.
QJsonObject editorProbes() {
  QJsonObject facts;
  for (const QString command : {"group", "ungroup", "back"}) {
    const auto generation = history()->changeGeneration();
    int events            = 0;
    const auto connection = QObject::connect(
        QAbstractEventDispatcher::instance(), &QAbstractEventDispatcher::awake,
        [&events] { ++events; });
    const std::vector<int> indices = command == "group"
                                         ? std::vector<int>{0, 1, 2, 3}
                                         : std::vector<int>{1, 2, 3};
    const QString before           = digestOf(level(artName));
    editorGroupCommand(indices, command);
    QObject::disconnect(connection);
    const bool moved = history()->changeGeneration() != generation;
    require(history()->undo() && digestOf(level(artName)) == before,
            "Undo of the editor's " + command + " was not exact");
    facts.insert(command, QJsonObject{{"generation_moved", moved},
                                      {"events", events},
                                      {"entries", 1}});
    require(moved && events == 0, "The editor's " + command +
                                      " did not move the history generation "
                                      "or dispatched events");
  }
  return facts;
}

}  // namespace

void addLiveDrawingJourneyLevels(ToonzScene* target) {
  auto* art = new TXshSimpleLevel(L"Live drawing art");
  art->setScene(target);
  art->setType(PLI_XSHLEVEL);
  art->setPalette(new TPalette());
  art->getPalette()->getPage(0)->addStyle(TPixel32(200, 30, 30, 255));
  art->setFrame(first, artDrawing(art->getPalette()).getPointer());
  target->getLevelSet()->insertLevel(art);
  auto* paint = new TXshSimpleLevel(L"Live drawing paint");
  paint->setScene(target);
  paint->setType(OVL_XSHLEVEL);
  paint->setPalette(new TPalette());
  TRaster32P pixels(4, 4);
  pixels->fill(TPixel32(40, 120, 200, 255));
  TRasterImageP picture(pixels);
  picture->setDpi(72, 72);
  paint->setFrame(first, picture.getPointer());
  target->getLevelSet()->insertLevel(paint);
}

void addLiveDrawingLimitLevels() {
  auto* vector = scene()
                     ->createNewLevel(PLI_XSHLEVEL, L"Limit vector art")
                     ->getSimpleLevel();
  vector->getPalette()->getPage(0)->addStyle(TPixel32(200, 30, 30, 255));
  // Drawing 1: the fixture's four strokes and zigzags up to the live stroke
  // and control point limits; drawing 2 the same with room for the five
  // strokes a timed brush adds (the limits test's five samples).
  for (const int strokes :
       {Live::MaxLiveVectorStrokes, Live::MaxLiveVectorStrokes - 5}) {
    TVectorImageP image = artDrawing(vector->getPalette());
    int points          = 0;
    for (UINT index = 0; index < image->getStrokeCount(); ++index)
      points += image->getStroke(index)->getControlPointCount();
    const int added   = strokes - int(image->getStrokeCount());
    const int budget  = strokes == Live::MaxLiveVectorStrokes
                            ? Live::MaxLiveVectorPoints - points
                            : Live::MaxLiveVectorPoints / 2 - points;
    const int corners = std::max(2, (budget / added + 1) / 2);
    // A grid of zigzags 40 units apart, far beyond the gap closure, so they
    // bound no region.
    while (int(image->getStrokeCount()) < strokes) {
      const int cell = int(image->getStrokeCount());
      const double x = -1280 + 40.0 * (cell % 64);
      const double y = 100 + 40.0 * (cell / 64);
      std::vector<TPointD> line;
      for (int corner = 0; corner < corners; ++corner)
        line.emplace_back(x + corner % 2, y + 4 * corner);
      image->addStroke(polyline(line, false, 1));
    }
    image->findRegions();
    vector->setFrame(TFrameId(strokes == Live::MaxLiveVectorStrokes ? 1 : 2),
                     image.getPointer());
  }
  auto* raster = scene()
                     ->createNewLevel(OVL_XSHLEVEL, L"Limit raster art")
                     ->getSimpleLevel();
  TRaster32P pixels(2048, Live::MaxLiveRasterPixels / 2048);
  pixels->fill(TPixel32(40, 120, 200, 255));
  TRasterImageP picture(pixels);
  picture->setDpi(72, 72);
  raster->setFrame(first, picture.getPointer());
}

namespace {

// Runs one case; a failure names it (the break guards cite these names).
void named(const char* name, const std::function<void()>& test) {
  try {
    test();
  } catch (const std::exception& error) {
    throw std::runtime_error(std::string("live drawing ") + name + ": " +
                             error.what());
  }
  qInfo("live drawing case passed: %s", name);
}

}  // namespace

void runNativeLiveDrawingTests(const QString& folder) {
  const QString drawings = folder + "/drawing-fixture";
  buildDrawingScene(drawings);
  Session session;
  QJsonObject probes;
  named("editorProbes",
        [&] { probes.insert("editor_group_commands", editorProbes()); });
  named("oneEntryThreeWays", [&] { threeWayCases(session, folder, drawings); });
  named("concurrentEdits", [&] { concurrentEdits(session); });
  named("paletteHandling", [&] { paletteHandling(session); });
  named("rasterTiles", [&] { probes.insert("raster", rasterTiles(session)); });
  named("nestedContextAndSelection",
        [&] { nestedContextAndSelection(session); });
  named("refusals", [&] { refusals(session); });
  named("faultedPatch", [&] { faultedPatchIsOneUndoableEntry(session); });
  named("faultedPatchRestored", [&] { faultedPatchIsRestored(session); });
  named("privateContextKeepsProject",
        [&] { privateContextKeepsProject(session); });
  writeJson(folder + "/drawing-probes.json", probes);
}
