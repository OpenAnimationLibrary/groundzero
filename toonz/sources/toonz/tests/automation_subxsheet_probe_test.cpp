// Probes P-1 to P-4 and P-7 of the nested-sheet slices (contracts w6-structure
// Part A, scene-structure section 10). They run only with
// GROUNDZERO_SUBXSHEET_PROBES=1 (P-7 alone with =P-7) and print one JSON line
// per measurement; the results are recorded outside the repository.
#include "automation.h"

#include "tdoubleparam.h"
#include "tdoublekeyframe.h"
#include "toonz/childstack.h"
#include "toonz/scenefx.h"
#include "toonz/sceneproperties.h"
#include "toonz/tcamera.h"
#include "toonz/levelset.h"
#include "toonz/toonzscene.h"
#include "toonz/tproject.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txsheet.h"
#include "toonz/txshleveltypes.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QJsonArray>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>

#include <cstdint>
#include <cstring>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

#ifdef _MSC_VER
#include <intrin.h>
#endif

namespace GroundzeroAutomation {
namespace {

void require(bool value, const std::string& message) {
  if (!value) throw std::runtime_error("subxsheet probes: " + message);
}

void report(const QJsonObject& line) {
  std::cerr << "subxsheet-probe "
            << QJsonDocument(line).toJson(QJsonDocument::Compact).toStdString()
            << '\n';
}

std::unique_ptr<ToonzScene> newScene(Context& context, const QString& name) {
  auto scene = std::make_unique<ToonzScene>();
  scene->setProject(context.project());
  scene->setScenePath(context.project()->getScenesPath() +
                      (name + ".tnz").toStdWString());
  return scene;
}

TXshChildLevel* newChild(ToonzScene& scene, const QString& name) {
  TXshLevel* level = scene.createNewLevel(CHILD_XSHLEVEL, name.toStdWString());
  require(level && level->getChildLevel(), "cannot create a child level");
  return level->getChildLevel();
}

// A chain: the top sheet shows child 1, child k shows child k+1, the last
// child shows a vector level for three rows.
void buildChain(ToonzScene& scene, int depth) {
  TXsheet* sheet   = scene.getTopXsheet();
  TXshLevel* drawn = scene.createNewLevel(PLI_XSHLEVEL, L"Leaf");
  for (int level = 1; level <= depth; ++level) {
    TXshChildLevel* child = newChild(scene, QString("Nest%1").arg(level));
    for (int row = 0; row < 3; ++row)
      sheet->setCell(row, 0, TXshCell(child, TFrameId(row + 1)));
    sheet = child->getXsheet();
  }
  for (int row = 0; row < 3; ++row)
    sheet->setCell(row, 0, TXshCell(drawn, TFrameId(row + 1)));
  scene.getTopXsheet()->updateFrameCount();
}

// A binary DAG: each definition shows the next one in two columns, so a
// depth of d expands to 2^(d+1) - 2 instances.
void buildFanout(ToonzScene& scene, int depth) {
  TXsheet* sheet   = scene.getTopXsheet();
  TXshLevel* drawn = scene.createNewLevel(PLI_XSHLEVEL, L"Leaf");
  for (int level = 1; level <= depth; ++level) {
    TXshChildLevel* child = newChild(scene, QString("Fan%1").arg(level));
    for (int column = 0; column < 2; ++column)
      sheet->setCell(0, column, TXshCell(child, TFrameId(1)));
    sheet = child->getXsheet();
  }
  sheet->setCell(0, 0, TXshCell(drawn, TFrameId(1)));
}

QByteArray savedBytes(ToonzScene& scene, const QString& name) {
  const TFilePath path =
      scene.getProject()->getScenesPath() + (name + ".tnz").toStdWString();
  scene.saveCopy(path);
  QFile file(path.getQString());
  require(file.open(QIODevice::ReadOnly), "cannot read a saved probe scene");
  return file.readAll();
}

QString sheetState(TXsheet* sheet) {
  QString state;
  for (int depth = 0; sheet && depth < 64; ++depth) {
    state += QString("[%1:%2:")
                 .arg(sheet->getFrameCount())
                 .arg(sheet->getColumnCount());
    TXsheet* next = nullptr;
    for (int column = 0; column < sheet->getColumnCount(); ++column) {
      int first = 0, last = -1;
      sheet->getCellRange(column, first, last);
      state += QString("%1-%2;").arg(first).arg(last);
      for (int row = first; row <= last; ++row) {
        const TXshCell cell = sheet->getCell(row, column);
        if (cell.m_level && cell.m_level->getChildLevel() && !next)
          next = cell.m_level->getChildLevel()->getXsheet();
      }
    }
    state += "]";
    sheet = next;
  }
  return state;
}

// P-1: opening and closing a navigation scope at every depth leaves the saved
// bytes, cells and frame counts unchanged.
void probeScopeHasNoSideEffect(Context& context) {
  auto scene = newScene(context, "p1");
  buildChain(*scene, 16);
  const QByteArray before = savedBytes(*scene, "p1-before");
  const QString state     = sheetState(scene->getTopXsheet());
  ChildStack* stack       = scene->getChildStack();
  for (int depth = 1; depth <= 16; ++depth) {
    for (int step = 0; step < depth; ++step)
      require(stack->openChild(1, 0), "openChild refused a shown cell");
    require(stack->getAncestorCount() == depth, "wrong ancestor count");
    int row = 0, column = 0;
    for (int step = 0; step < depth; ++step)
      require(stack->closeChild(row, column), "closeChild refused");
    const bool same = savedBytes(*scene, "p1-after") == before &&
                      sheetState(scene->getTopXsheet()) == state;
    report({{"probe", "P-1"}, {"depth", depth}, {"unchanged", same}});
    require(same,
            "a scope changed the scene at depth " + std::to_string(depth));
  }
  require(!stack->openChild(5, 0), "openChild opened an empty cell");
  require(savedBytes(*scene, "p1-empty") == before,
          "openChild on an empty cell changed the scene");
  report({{"probe", "P-1"}, {"empty_cell_creates_nothing", true}});
}

constexpr std::size_t PaintedBytes = 3 * 1024 * 1024;
constexpr unsigned char Paint      = 0xa5;

#ifdef _MSC_VER
#define PROBE_NOINLINE __declspec(noinline)
#define PROBE_FRAME_ADDRESS() _AddressOfReturnAddress()
#else
#define PROBE_NOINLINE __attribute__((noinline))
#define PROBE_FRAME_ADDRESS() __builtin_frame_address(0)
#endif

PROBE_NOINLINE std::uintptr_t stackTop() {
  return reinterpret_cast<std::uintptr_t>(PROBE_FRAME_ADDRESS());
}

PROBE_NOINLINE void paintStack() {
  volatile unsigned char area[PaintedBytes];
  for (std::size_t index = 0; index < PaintedBytes; ++index)
    area[index] = Paint;
}

// The stack the operation used below the caller's frame, measured by
// painting the free stack first and finding the deepest overwritten byte.
// The main thread has 8 MiB; render threads have the platform default of
// 512 KiB.
qint64 stackUse(const std::function<void()>& operation) {
  const std::uintptr_t top = stackTop();
  paintStack();
  operation();
  const auto* bottom =
      reinterpret_cast<const unsigned char*>(top - PaintedBytes + 4096);
  std::size_t untouched = 0;
  while (untouched < PaintedBytes - 8192 && bottom[untouched] == Paint)
    ++untouched;
  return qint64(PaintedBytes - 4096 - untouched);
}

void measureScene(ToonzScene& scene, const QString& shape, int depth) {
  const QString name = QString("p2-%1-%2").arg(shape).arg(depth);
  TFilePath path =
      scene.getProject()->getScenesPath() + (name + ".tnz").toStdWString();
  const qint64 save = stackUse([&] { scene.saveCopy(path); });
  ToonzScene reopened;
  reopened.setProject(scene.getProject());
  const qint64 load = stackUse([&] { reopened.loadNoResources(path); });
  TFxP built;
  const qint64 build = stackUse([&] {
    built = buildSceneFx(&reopened, reopened.getTopXsheet(), 0, 1, false);
  });
  require(built.getPointer() != nullptr, "buildSceneFx returned nothing");
  report({{"probe", "P-2"},
          {"shape", shape},
          {"depth", depth},
          {"save_bytes", save},
          {"load_bytes", load},
          {"build_fx_bytes", build}});
}

// P-2: stack use of save, reopen and the FX build of render and preflight at
// depth 1, 16 and 17 and at 4,094 / 8,190 expanded instances.
void probeStack(Context& context) {
  for (int depth : {1, 16, 17}) {
    auto scene = newScene(context, "p2");
    buildChain(*scene, depth);
    measureScene(*scene, "chain", depth);
  }
  for (int depth : {11, 12}) {
    auto scene = newScene(context, "p2");
    buildFanout(*scene, depth);
    measureScene(*scene, "fanout", depth);
  }
}

// P-3: a definition used twice and nested three deep survives the native
// package round trip with its sharing (one cast entry, two instances).
void probeRoundTrip(Context& context) {
  auto scene = newScene(context, "p3");
  buildChain(*scene, 3);
  TXshChildLevel* first =
      scene->getTopXsheet()->getCell(0, 0).m_level->getChildLevel();
  for (int row = 0; row < 3; ++row)
    scene->getTopXsheet()->setCell(row + 5, 1,
                                   TXshCell(first, TFrameId(row + 1)));
  const TFilePath path = scene->getProject()->getScenesPath() + "p3.tnz";
  scene->saveCopy(path);
  ToonzScene reopened;
  reopened.setProject(scene->getProject());
  reopened.loadNoResources(path);
  TXsheet* top      = reopened.getTopXsheet();
  const bool shared = top->getCell(0, 0).m_level &&
                      top->getCell(5, 1).m_level &&
                      top->getCell(0, 0).m_level.getPointer() ==
                          top->getCell(5, 1).m_level.getPointer();
  const bool same =
      savedBytes(reopened, "p3-again") == savedBytes(*scene, "p3-first");
  report(
      {{"probe", "P-3"},
       {"shared_definition_kept", shared},
       {"resave_bytes_equal", same},
       {"state_equal", sheetState(top) == sheetState(scene->getTopXsheet())}});
  require(shared, "the shared definition was split by the round trip");
}

void setExpression(TDoubleParam* param, const std::string& text) {
  TDoubleKeyframe first(0, 0), last(10, 0);
  first.m_type = last.m_type = TDoubleKeyframe::Expression;
  first.m_expressionText = last.m_expressionText = text;
  param->setKeyframe(first);
  param->setKeyframe(last);
}

// P-4: copying a child's stage objects with assignParams (as the native
// clone does) keeps the source sheet's grammar on every copied curve; after
// a rebind the copy evaluates its own sheet, also once the source is gone.
void probeCloneGrammar(Context& context) {
  auto scene = newScene(context, "p4");
  buildChain(*scene, 1);
  TXsheet* source = scene->getTopXsheet()
                        ->getCell(0, 0)
                        .m_level->getChildLevel()
                        ->getXsheet();
  source->setCell(0, 1, source->getCell(0, 0));
  TStageObject* driver = source->getStageObject(TStageObjectId::ColumnId(1));
  driver->getParam(TStageObject::T_Angle)->setDefaultValue(30);
  TStageObject* follower = source->getStageObject(TStageObjectId::ColumnId(0));
  setExpression(follower->getParam(TStageObject::T_Angle), "col2.rot*2");
  auto copy = std::make_unique<ToonzScene>();
  copy->setProject(context.project());
  TXsheet* clone = newChild(*copy, "Clone")->getXsheet();
  clone->setCell(0, 0, source->getCell(0, 0));
  clone->setCell(0, 1, source->getCell(0, 0));
  for (int column : {0, 1}) {
    const TStageObjectId id    = TStageObjectId::ColumnId(column);
    TStageObjectParams* params = source->getStageObject(id)->getParams();
    clone->getStageObject(id)->assignParams(params);
    delete params;
  }
  TDoubleParam* copied = clone->getStageObject(TStageObjectId::ColumnId(0))
                             ->getParam(TStageObject::T_Angle);
  const bool keepsSource =
      copied->getGrammar() == source->getStageObjectTree()->getGrammar();
  clone->getStageObject(TStageObjectId::ColumnId(1))
      ->getParam(TStageObject::T_Angle)
      ->setDefaultValue(10);
  copied->setGrammar(clone->getStageObjectTree()->getGrammar());
  const double before = copied->getValue(5);
  scene.reset();
  const double after = copied->getValue(5);
  report({{"probe", "P-4"},
          {"assign_params_keeps_source_grammar", keepsSource},
          {"rebound_value", before},
          {"rebound_value_after_source_deleted", after}});
  require(std::abs(before - 20) < 1e-9 && std::abs(after - 20) < 1e-9,
          "the rebound clone does not evaluate its own sheet");
}

// The document state a sub-xsheet save could touch: its path, untitled flag,
// saved version, the cameras its properties hold and the cast's save set.
QJsonObject documentState(ToonzScene& scene) {
  QJsonArray cameras;
  for (TCamera* camera : scene.getProperties()->getCameras())
    cameras.append(QJsonArray{camera->getRes().lx, camera->getRes().ly,
                              camera->getSize().lx, camera->getSize().ly});
  return {{"path", scene.getScenePath().getQString()},
          {"untitled", scene.isUntitled()},
          {"version", QString("%1.%2")
                          .arg(scene.getVersionNumber().first)
                          .arg(scene.getVersionNumber().second)},
          {"cameras", cameras},
          {"levels", scene.getLevelSet()->getLevelCount()},
          {"sheet", sheetState(scene.getTopXsheet())}};
}

// Every file below a directory with its size.
QStringList filesBelow(const QString& directory) {
  QStringList files;
  QDirIterator it(directory, QDir::Files | QDir::Hidden,
                  QDirIterator::Subdirectories);
  while (it.hasNext()) {
    const QString path = it.next();
    files << QDir(directory).relativeFilePath(path) + ":" +
                 QString::number(it.fileInfo().size());
  }
  files.sort();
  return files;
}

// P-7: ToonzScene::save of a sub-xsheet writes only its target, leaves the
// document's path, state and files untouched, and the written scene holds
// that sheet as its top sheet with only the levels it uses; a failed save
// restores the same state.
void probeSubxsheetSave(Context& context) {
  auto scene = newScene(context, "p7");
  buildChain(*scene, 2);
  TXsheet* child = scene->getTopXsheet()
                       ->getCell(0, 0)
                       .m_level->getChildLevel()
                       ->getXsheet();
  child->getStageObjectTree()->getCurrentCamera()->setRes(TDimension(64, 48));
  scene->getTopXsheet()->setCell(
      0, 3,
      TXshCell(scene->createNewLevel(PLI_XSHLEVEL, L"TopOnly"), TFrameId(1)));
  const QByteArray bytes  = savedBytes(*scene, "p7-before");
  const QString folder    = scene->getScenePath().getParentDir().getQString();
  const QJsonObject state = documentState(*scene);
  const QStringList files = filesBelow(folder);
  const QString target    = folder + "/p7-export";
  require(QDir().mkpath(target), "cannot create the export folder");
  TFilePath path((target + "/sub.tnz").toStdWString());
  scene->save(path, child, false);
  const QJsonObject after = documentState(*scene);
  const bool stateSame    = after == state;
  QJsonArray changed;
  for (const QString& key : state.keys())
    if (state.value(key) != after.value(key))
      changed.append(QJsonObject{{"field", key},
                                 {"before", state.value(key)},
                                 {"after", after.value(key)}});
  QStringList written = filesBelow(folder);
  written.removeAll("p7-export/sub.tnz:" +
                    QString::number(QFileInfo(target + "/sub.tnz").size()));
  const bool filesSame = written == files;
  const bool bytesSame = savedBytes(*scene, "p7-after") == bytes;
  ToonzScene exported;
  exported.setProject(scene->getProject());
  exported.loadNoResources(path);
  const bool topIsChild =
      sheetState(exported.getTopXsheet()) == sheetState(child);
  const TDimension res = exported.getTopXsheet()
                             ->getStageObjectTree()
                             ->getCurrentCamera()
                             ->getRes();
  bool failedRestores  = false;
  TFilePath missing((target + "/absent/sub.tnz").toStdWString());
  try {
    scene->save(missing, child, false);
  } catch (...) {
    failedRestores = documentState(*scene) == after;
  }
  report({{"probe", "P-7"},
          {"document_state_unchanged", stateSame},
          {"changed_state", changed},
          {"document_files_unchanged", filesSame},
          {"document_bytes_unchanged", bytesSame},
          {"export_top_is_child", topIsChild},
          {"export_levels", exported.getLevelSet()->getLevelCount()},
          {"export_camera_res", QJsonArray{res.lx, res.ly}},
          {"failed_save_restores_state", failedRestores}});
  // The saved version is the one field a sub-xsheet save changes (BUGS
  // W6X-1): the export saves from a private copy, never from the document.
  require(changed.size() == 1 &&
              changed.at(0).toObject().value("field") == "version" &&
              filesSame && bytesSame && topIsChild && failedRestores,
          "a sub-xsheet save changed the document or wrote another sheet");
}

}  // namespace

void runAutomationSubxsheetProbes(Context& context) {
  const QString selected = qEnvironmentVariable("GROUNDZERO_SUBXSHEET_PROBES");
  if (selected == "P-7") probeSubxsheetSave(context);
  if (selected != "1") return;
  probeScopeHasNoSideEffect(context);
  probeStack(context);
  probeRoundTrip(context);
  probeCloneGrammar(context);
  probeSubxsheetSave(context);
}

}  // namespace GroundzeroAutomation
