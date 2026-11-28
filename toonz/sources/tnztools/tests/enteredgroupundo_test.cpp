// Undo and redo of the Type tool and the Geometric tool on a vector drawing.
// Both recorded the drawing's last strokes as the ones they added. Inside an
// entered group new strokes go after the group's last stroke, so Undo removed
// strokes above the group, part of the artist's drawing, and left the new
// ones. Redo of the Type tool also added the text's strokes back one by one,
// without the groups of characters drawn with several strokes. Undo now
// removes the strokes the tool added and Redo puts them back as they were.
// The Geometric tool's Auto Group also grouped the drawing's last stroke, not
// the new one, and made the group outside the entered group.
//
// The Control Point Editor and Tape tool undos take strokes out of the drawing
// with removeStroke, which hands each stroke to its caller, and dropped them:
// every Undo and Redo leaked the strokes it took out. They free them now.

#include "tools/tool.h"
#include "tools/toolutils.h"
#include "tproperty.h"
#include "tools/toolhandle.h"
#include "toonz/levelset.h"
#include "toonz/palettecontroller.h"
#include "toonz/studiopalette.h"
#include "toonz/tapplication.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/tframehandle.h"
#include "toonz/tobjecthandle.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshlevelhandle.h"
#include "toonz/txshsimplelevel.h"
#include "toonzqt/icongenerator.h"
#include "toonzqt/tselectionhandle.h"
#include "tenv.h"
#include "timagecache.h"
#include "tpalette.h"
#include "tregion.h"
#include "tsimplecolorstyles.h"
#include "tstroke.h"
#include "tthread.h"
#include "tundo.h"
#include "tvectorimage.h"

#include <QApplication>
#include <QDir>
#include <QSettings>
#include <QTemporaryDir>

#include <algorithm>
#include <iostream>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

class TestTool final : public TTool {
public:
  TestTool() : TTool("T_UndoRegression") { bind(VectorImage); }
  ToolType getToolType() const override { return GenericTool; }
};

class TestApplication final : public TApplication {
public:
  TestApplication() {
    scene.setScene(new ToonzScene);
    sheet.setXsheet(scene.getScene()->getXsheet());
    frame.setFrame(0);
    column.setColumnIndex(0);
    object.setObjectId(TStageObjectId::ColumnId(0));
    TTool::setApplication(this);
    tool.onImageChanged(TImage::VECTOR);
    tool.setTool("T_UndoRegression");
    require(tool.getTool() == &nativeTool,
            "the test tool must use the native tool machinery");
  }
  ~TestApplication() override {
    TUndoManager::manager()->reset();
    level.setLevel(nullptr);
    sheet.setXsheet(nullptr);
    scene.setScene(nullptr);
    TTool::setApplication(nullptr);
  }
  TFrameHandle* getCurrentFrame() const override { return &frame; }
  TXshLevelHandle* getCurrentLevel() const override { return &level; }
  TXsheetHandle* getCurrentXsheet() const override { return &sheet; }
  TObjectHandle* getCurrentObject() const override { return &object; }
  TColumnHandle* getCurrentColumn() const override { return &column; }
  TSceneHandle* getCurrentScene() const override { return &scene; }
  ToolHandle* getCurrentTool() const override { return &tool; }
  TSelectionHandle* getCurrentSelection() const override { return &selection; }
  TOnionSkinMaskHandle* getCurrentOnionSkin() const override { return nullptr; }
  TPaletteHandle* getCurrentPalette() const override {
    return palette.getCurrentPalette();
  }
  TFxHandle* getCurrentFx() const override { return nullptr; }
  PaletteController* getPaletteController() const override { return &palette; }
  // The Geometric tool draws only with a stroke style
  TColorStyle* getCurrentLevelStyle() const override { return &style; }
  int getCurrentLevelStyleIndex() const override { return 1; }
  void setCurrentLevelStyleIndex(int, bool) override {}

  mutable TFrameHandle frame;
  mutable TXshLevelHandle level;
  mutable TXsheetHandle sheet;
  mutable TObjectHandle object;
  mutable TColumnHandle column;
  mutable TSceneHandle scene;
  mutable ToolHandle tool;
  mutable TSelectionHandle selection;
  mutable PaletteController palette;
  mutable TSolidColorStyle style{TPixel32::Black};
  TestTool nativeTool;
};

void initialize(const QString& root, const char* executable) {
  QSettings::setDefaultFormat(QSettings::IniFormat);
  QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                     root + "/settings");
  QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope,
                     root + "/settings");
  TEnv::setApplicationFileName(executable);
  TEnv::setRootVarName("TOONZROOT");
  TEnv::setSystemVarPrefix("TOONZ");
  TEnv::setArgPathValue("TOONZROOT", root.toStdString());
  for (const auto& entry : TEnv::getSystemPathMap()) {
    const QString path =
        QDir(root).filePath(QString::fromStdString(entry.second));
    require(QDir().mkpath(path), "create the private native profile");
    TEnv::setArgPathValue("TOONZ" + entry.first, path.toStdString());
  }
  require(QDir().mkpath(root + "/cache"), "create the private cache");
  TImageCache::instance()->setRootDir(
      TFilePath((root + "/cache").toStdWString()));
  StudioPalette::enable(false);
  TThread::init();
}

// A stroke frees its prop with itself, so a prop that counts its own deletion
// shows the stroke was freed, in builds with and without instance counting.
class FreedWith final : public TStrokeProp {
  int& m_freed;

public:
  FreedWith(const TStroke* stroke, int& freed)
      : TStrokeProp(stroke), m_freed(freed) {}
  ~FreedWith() override { ++m_freed; }
  TStrokeProp* clone(const TStroke*) const override { return nullptr; }
  void draw(const TVectorRenderData&) override {}
  const TColorStyle* getColorStyle() const override { return nullptr; }
};

// Counts the deletion of the stroke now at `index`
void watch(const TVectorImageP& image, int index, int& freed) {
  TStroke* stroke = image->getStroke(index);
  stroke->setProp(new FreedWith(stroke, freed));
}

// A drawing as the PLI loader builds one: the children of a group first, then
// the group. A stroke is named by the x of its first point.
struct Node {
  int name = -1;
  std::vector<Node> children;
};

Node s(int name) {
  Node node;
  node.name = name;
  return node;
}

Node g(std::vector<Node> children) {
  Node node;
  node.children = std::move(children);
  return node;
}

void add(TVectorImage& image, const Node& node) {
  if (node.children.empty()) {
    const double x = node.name;
    auto* stroke   = new TStroke(std::vector<TThickPoint>{
        {x, 0, 1}, {x + 0.25, 0.5, 1}, {x + 0.5, 0, 1}});
    stroke->setStyle(1);
    image.addStroke(stroke);
    return;
  }
  const int first = image.getStrokeCount();
  for (const Node& child : node.children) add(image, child);
  image.group(first, image.getStrokeCount() - first);
}

TVectorImageP build(const TPaletteP& palette, const std::vector<Node>& root) {
  TVectorImageP image = new TVectorImage;
  image->setPalette(palette.getPointer());
  for (const Node& node : root) add(*image, node);
  return image;
}

int indexOf(const TVectorImageP& image, int name) {
  for (int i = 0; i < (int)image->getStrokeCount(); i++)
    if (image->getStroke(i)->getControlPoint(0).x == name) return i;
  throw std::runtime_error("no stroke " + std::to_string(name));
}

// The stroke ids in order with the group tree, which compares a drawing with
// itself before and after
std::string structure(const TVectorImageP& image) {
  std::ostringstream out;
  const int count = image->getStrokeCount();
  for (int i = 0; i < count; i++) {
    out << image->getStroke(i)->getId() << ':' << image->getGroupDepth(i)
        << '[';
    for (int j = 0; j < count; j++)
      out << std::min({image->getCommonGroupDepth(i, j),
                       image->getGroupDepth(i), image->getGroupDepth(j)});
    out << "] ";
  }
  return out.str();
}

void requireEqual(const std::string& got, const std::string& wanted,
                  const std::string& what) {
  require(got == wanted, what + ":\n  got    " + got + "\n  wanted " + wanted);
}

struct Fixture {
  TestApplication& app;
  TPaletteP palette = new TPalette;
};

// Shows the drawing in the current cell and enters, `depth` times, the group
// holding stroke `toward`. Returns the image the tools edit.
TVectorImageP show(Fixture& f, const std::vector<Node>& root, int depth,
                   int toward) {
  static int number            = 0;
  const TXshSimpleLevelP level = new TXshSimpleLevel;
  level->setType(PLI_XSHLEVEL);
  level->setName(L"Text" + std::to_wstring(++number));
  level->setScene(f.app.scene.getScene());
  level->setPalette(f.palette.getPointer());
  f.app.scene.getScene()->getLevelSet()->insertLevel(level.getPointer());
  level->setFrame(TFrameId(1), build(f.palette, root));
  f.app.sheet.getXsheet()->setCell(0, 0,
                                   TXshCell(level.getPointer(), TFrameId(1)));
  f.app.level.setLevel(level.getPointer());
  TVectorImageP image = f.app.tool.getTool()->getImage(true);
  require(image, "the tool edits the image of the current cell");
  for (int i = 0; i < depth; i++)
    require(image->enterGroup(indexOf(image, toward)), "enter the group");
  require(image->isInsideGroup() == depth, "the group is entered");
  return image;
}

// Types "lio" as an artist does, which draws characters of one and of
// several strokes, and commits it with a right click
void type(TTool* tool) {
  tool->leftButtonDown(TPointD(200, 200), TMouseEvent());
  tool->onInputText(L"", L"lio", 0, 0);
  tool->rightButtonDown(TPointD(200, 200), TMouseEvent());
}

// Drags a rectangle with the Geometric tool
void drawRectangle(TTool* tool) {
  auto* shape = dynamic_cast<TEnumProperty*>(
      tool->getProperties(0)->getProperty("Shape:"));
  require(shape, "the Geometric tool has a Shape option");
  shape->setValue(L"Rectangle");
  tool->onPropertyChanged("Shape:");
  tool->preLeftButtonDown();
  tool->leftButtonDown(TPointD(200, 200), TMouseEvent());
  tool->leftButtonDrag(TPointD(260, 240), TMouseEvent());
  tool->leftButtonUp(TPointD(260, 240), TMouseEvent());
}

void setBool(TTool* tool, const char* name, bool value) {
  auto* option =
      dynamic_cast<TBoolProperty*>(tool->getProperties(0)->getProperty(name));
  require(option, std::string("the Geometric tool has no option ") + name);
  option->setValue(value);
}

std::set<int> strokeIds(const TVectorImageP& image) {
  std::set<int> ids;
  for (int i = 0; i < (int)image->getStrokeCount(); i++)
    ids.insert(image->getStroke(i)->getId());
  return ids;
}

// The one stroke the gesture added: its id was not in the drawing before
int addedStroke(const TVectorImageP& image, const std::set<int>& known,
                const std::string& what) {
  int added = -1;
  for (int i = 0; i < (int)image->getStrokeCount(); i++) {
    if (known.count(image->getStroke(i)->getId())) continue;
    require(added < 0, what + ": the gesture added more than one stroke");
    added = i;
  }
  require(added >= 0, what + ": the gesture added no stroke");
  return added;
}

// Auto Group puts the new stroke alone in a group inside the entered group,
// leaves the strokes outside the entered group ungrouped and the group
// entered, and Auto Fill fills the new stroke's region
void requireAutoGrouped(const TVectorImageP& image, const std::set<int>& known,
                        int depth, bool filled, const std::string& what) {
  const int added = addedStroke(image, known, what);
  require(image->isInsideGroup() == depth, what + ": the entered group changed");
  require(image->getGroupDepth(added) == depth + 1,
          what + ": the new stroke is not in a group of its own inside the "
                 "entered group");
  const int inside = indexOf(image, 10);
  require(std::min(image->getCommonGroupDepth(added, inside),
                   image->getGroupDepth(inside)) == depth,
          what + ": the new group is not in the group of stroke 10");
  for (int name : {0, 20, 21})
    require(image->getGroupDepth(indexOf(image, name)) == 0,
            what + ": stroke " + std::to_string(name) + " was grouped");
  for (int i = 0; i < (int)image->getStrokeCount(); i++)
    require(i == added || image->getGroupDepth(i) <= depth ||
                image->getCommonGroupDepth(added, i) <= depth,
            what + ": the new group holds another stroke");
  const int style   = image->getStroke(added)->getStyle();
  bool regionFilled = false;
  for (UINT i = 0; i < image->getRegionCount(); i++)
    regionFilled = regionFilled || image->getRegion(i)->getStyle() == style;
  require(regionFilled == filled,
          what + (filled ? ": Auto Fill left the region empty"
                         : ": the region was filled"));
}

// Runs the gesture with the tool on the drawing entered `depth` times
// toward stroke 10, and checks that Undo removes exactly what it added and
// Redo puts it back as it was
void undoCase(Fixture& f, const std::string& what, const std::string& toolName,
              void (*gesture)(TTool*), const std::vector<Node>& drawing,
              int depth) {
  const TVectorImageP image = show(f, drawing, depth, 10);
  f.app.tool.setTool(QString::fromStdString(toolName));
  TTool* tool = f.app.tool.getTool();
  require(tool && tool->getName() == toolName, what + ": no " + toolName);
  tool->onActivate();
  const std::string before = structure(image);
  const UINT count         = image->getStrokeCount();
  TUndoManager::manager()->reset();
  gesture(tool);
  require(TUndoManager::manager()->getHistoryCount() == 1,
          what + ": the gesture made one undo step");
  require(image->getStrokeCount() > count, what + ": the gesture drew");
  const std::string after = structure(image);
  for (int pass = 0; pass < 2; pass++) {
    TUndoManager::manager()->undo();
    requireEqual(structure(image), before, what + ", undone");
    TUndoManager::manager()->redo();
    requireEqual(structure(image), after, what + ", redone");
  }
  tool->onDeactivate();
  f.app.tool.setTool("T_UndoRegression");
  std::cout << "enteredgroupundo-test: " << what << " PASS" << std::endl;
}

// Stroke 10 and 11 in a group entered at `depth`, below strokes 20 and 21
std::vector<Node> drawing(int depth) {
  Node node = g({s(10), s(11)});
  for (int k = depth - 1; k >= 1; k--) node = g({s(k), node});
  return {s(0), node, s(20), s(21)};
}

// Drags a rectangle with the Geometric tool's Auto Group, and Auto Fill when
// `fill`, on the drawing entered `depth` times toward stroke 10, and checks
// the group Auto Group makes, and that Undo and Redo, which makes it again,
// give the same
void autoGroupCase(Fixture& f, int depth, bool fill) {
  const std::string what =
      std::string("Geometric rectangle with Auto Group") +
      (fill ? " and Auto Fill" : "") +
      (depth ? " inside a group entered at depth " + std::to_string(depth)
             : std::string(" without an entered group"));
  const TVectorImageP image = show(f, drawing(depth), depth, 10);
  f.app.tool.setTool("T_Geometric");
  TTool* tool = f.app.tool.getTool();
  require(tool && tool->getName() == "T_Geometric", what + ": no T_Geometric");
  tool->onActivate();
  setBool(tool, "Auto Group", true);
  setBool(tool, "Auto Fill", fill);
  const std::set<int> known = strokeIds(image);
  const std::string before  = structure(image);
  TUndoManager::manager()->reset();
  drawRectangle(tool);
  require(TUndoManager::manager()->getHistoryCount() == 1,
          what + ": the gesture made one undo step");
  requireAutoGrouped(image, known, depth, fill, what);
  const std::string after = structure(image);
  for (int pass = 0; pass < 2; pass++) {
    TUndoManager::manager()->undo();
    requireEqual(structure(image), before, what + ", undone");
    require(image->isInsideGroup() == depth, what + ": undo left the group");
    TUndoManager::manager()->redo();
    requireEqual(structure(image), after, what + ", redone");
    requireAutoGrouped(image, known, depth, fill, what + ", redone");
  }
  setBool(tool, "Auto Group", false);
  setBool(tool, "Auto Fill", false);
  tool->onDeactivate();
  f.app.tool.setTool("T_UndoRegression");
  std::cout << "enteredgroupundo-test: " << what << " PASS" << std::endl;
}

// An edit of a stroke's control points, as the Control Point Editor records it:
// the stroke as it was, the stroke as it is, and the undo that swaps them.
struct ControlPointEdit {
  TXshSimpleLevel* level;
  TVectorImageP image;
  std::unique_ptr<ToolUtils::UndoControlPointEditor> undo;
  double before;
  double after;
};

ControlPointEdit startEdit(Fixture& f, bool isDelete) {
  const TVectorImageP shown = show(f, {s(0), s(1), s(2)}, 0, 0);
  ControlPointEdit edit;
  edit.level = f.app.level.getSimpleLevel();
  edit.image = edit.level->getFrame(TFrameId(1), true);
  require(edit.image && edit.image->getStrokeCount() == 3,
          "the drawing to edit is not there");
  edit.undo = std::make_unique<ToolUtils::UndoControlPointEditor>(
      edit.level, TFrameId(1));
  edit.undo->addOldStroke(1, edit.image->getVIStroke(1));
  edit.undo->isStrokeDelete(isDelete);
  edit.before = edit.image->getStroke(1)->getControlPoint(1).y;
  edit.after  = edit.before + 40;
  return edit;
}

double middleY(const TVectorImageP& image) {
  return image->getStroke(1)->getControlPoint(1).y;
}

// Undo and Redo of an edit take the edited stroke out and put the other in,
// and free the one they take out, every time
void controlPointEditorFreesWhatItTakesOut(Fixture& f) {
  ControlPointEdit edit = startEdit(f, false);
  TStroke* edited       = edit.image->getStroke(1);
  edited->setControlPoint(1, TThickPoint(edited->getControlPoint(1).x,
                                         edit.after, 1));
  TUndoManager::manager()->reset();
  TUndoManager::manager()->add(edit.undo.release());

  int freed = 0;
  for (int pass = 1; pass <= 2; pass++) {
    watch(edit.image, 1, freed);
    TUndoManager::manager()->undo();
    require(freed == 2 * pass - 1,
            "Undo of a Control Point Editor edit did not free the stroke it "
            "took out");
    require(middleY(edit.image) == edit.before,
            "Undo of a Control Point Editor edit did not restore the stroke");
    watch(edit.image, 1, freed);
    TUndoManager::manager()->redo();
    require(freed == 2 * pass,
            "Redo of a Control Point Editor edit did not free the stroke it "
            "took out");
    require(middleY(edit.image) == edit.after,
            "Redo of a Control Point Editor edit did not put the edit back");
  }
  require(edit.image->getStrokeCount() == 3,
          "an edit left the drawing with another number of strokes");
  TUndoManager::manager()->reset();
  std::cout << "enteredgroupundo-test: Control Point Editor edit frees what "
               "Undo and Redo take out PASS"
            << std::endl;
}

// The Control Point Editor deletes a stroke: Undo puts it back, Redo takes it
// out again and frees it
void controlPointEditorFreesADeletedStroke(Fixture& f) {
  ControlPointEdit edit = startEdit(f, true);
  delete edit.image->removeStroke(1);
  TUndoManager::manager()->reset();
  TUndoManager::manager()->add(edit.undo.release());

  int freed = 0;
  for (int pass = 1; pass <= 2; pass++) {
    TUndoManager::manager()->undo();
    require(edit.image->getStrokeCount() == 3 && middleY(edit.image) ==
                                                     edit.before,
            "Undo of a stroke delete did not put the stroke back");
    watch(edit.image, 1, freed);
    TUndoManager::manager()->redo();
    require(edit.image->getStrokeCount() == 2 && freed == pass,
            "Redo of a stroke delete did not free the stroke it took out");
  }
  TUndoManager::manager()->reset();
  std::cout << "enteredgroupundo-test: Control Point Editor delete frees what "
               "Redo takes out PASS"
            << std::endl;
}

// An uncommitted drag is dropped: the stroke as it is goes, freed, and the
// stroke as it was comes back
void controlPointEditorFreesADroppedDrag(Fixture& f) {
  ControlPointEdit edit = startEdit(f, false);
  TStroke* dragged      = edit.image->getStroke(1);
  dragged->setControlPoint(1, TThickPoint(dragged->getControlPoint(1).x,
                                          edit.after, 1));
  int freed = 0;
  watch(edit.image, 1, freed);

  edit.undo->restoreBefore();

  require(freed == 1, "restoreBefore did not free the stroke it took out");
  require(edit.image->getStrokeCount() == 3 && middleY(edit.image) ==
                                                   edit.before,
          "restoreBefore did not put the stroke back");
  std::cout << "enteredgroupundo-test: Control Point Editor dropped drag "
               "frees what restoreBefore takes out PASS"
            << std::endl;
}

// The Tape tool joins the end of one stroke to the start of the next: Undo
// takes the joined stroke out and puts the two strokes back, Redo takes the
// two out and puts the joined one back, and each frees the strokes it takes
// out
void tapeToolFreesWhatItTakesOut(Fixture& f) {
  const TVectorImageP shown = show(f, {s(0), s(10), s(20)}, 0, 0);
  TXshSimpleLevel* level    = f.app.level.getSimpleLevel();
  const TVectorImageP image = level->getFrame(TFrameId(1), true);
  f.app.tool.setTool("T_Tape");
  TTool* tool = f.app.tool.getTool();
  require(tool && tool->getName() == "T_Tape", "no T_Tape");
  tool->onActivate();
  setBool(tool, "JoinStrokes", true);
  tool->onPropertyChanged("JoinStrokes");

  TUndoManager::manager()->reset();
  tool->mouseMove(TPointD(0.5, 0), TMouseEvent());
  tool->leftButtonDown(TPointD(0.5, 0), TMouseEvent());
  tool->leftButtonDrag(TPointD(10, 0), TMouseEvent());
  tool->leftButtonUp(TPointD(10, 0), TMouseEvent());
  require(TUndoManager::manager()->getHistoryCount() == 1 &&
              image->getStrokeCount() == 2,
          "the Tape tool did not join the two strokes in one undo step");
  const std::string joined = structure(image);

  int freed = 0;
  for (int pass = 1; pass <= 2; pass++) {
    watch(image, 0, freed);
    TUndoManager::manager()->undo();
    require(image->getStrokeCount() == 3 && freed == 3 * pass - 2,
            "Undo of the Tape tool did not free the joined stroke");
    watch(image, 0, freed);
    watch(image, 1, freed);
    TUndoManager::manager()->redo();
    require(image->getStrokeCount() == 2 && freed == 3 * pass,
            "Redo of the Tape tool did not free the two strokes it took out");
    requireEqual(structure(image), joined, "the Tape tool, redone");
  }
  tool->onDeactivate();
  f.app.tool.setTool("T_UndoRegression");
  TUndoManager::manager()->reset();
  std::cout << "enteredgroupundo-test: Tape tool frees what Undo and Redo take "
               "out PASS"
            << std::endl;
}

// Runs the cases on the strokes the undos take out one after another, and
// names each one that fails
void freeingCases(Fixture& f) {
  struct Case {
    const char* name;
    void (*run)(Fixture&);
  };
  const Case list[] = {
      {"Control Point Editor edit", controlPointEditorFreesWhatItTakesOut},
      {"Control Point Editor delete", controlPointEditorFreesADeletedStroke},
      {"Control Point Editor dropped drag",
       controlPointEditorFreesADroppedDrag},
      {"Tape tool", tapeToolFreesWhatItTakesOut},
  };
  std::string failures;
  for (const Case& entry : list) {
    try {
      entry.run(f);
    } catch (const std::exception& error) {
      failures += std::string("\n  ") + entry.name + ": " + error.what();
    }
  }
  require(failures.empty(),
          "strokes the undos take out are not freed:" + failures);
}

void cases(Fixture& f) {
  for (int depth = 0; depth <= 2; depth++) {
    const std::string at =
        depth ? " inside a group entered at depth " + std::to_string(depth)
              : std::string(" without an entered group");
    undoCase(f, "Type" + at, "T_Type", type, drawing(depth), depth);
    undoCase(f, "Geometric rectangle" + at, "T_Geometric", drawRectangle,
             drawing(depth), depth);
    autoGroupCase(f, depth, false);
    autoGroupCase(f, depth, true);
  }
  freeingCases(f);
}

}  // namespace

int main(int argc, char* argv[]) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  QTemporaryDir root;
  if (!root.isValid()) {
    std::cerr << "enteredgroupundo-test: cannot create the private test profile\n";
    return 1;
  }
  qputenv("TOONZROOT", root.path().toUtf8());
  qputenv("TOONZPROFILES", (root.path() + "/profiles").toUtf8());
  QApplication application(argc, argv);
  int result = 0;
  try {
    require(QDir().mkpath(root.path() + "/profiles"),
            "create the private profile path");
    initialize(root.path(), argv[0]);
    TestApplication native;
    Fixture fixture{native};
    try {
      cases(fixture);
    } catch (const std::exception& error) {
      std::cerr << "enteredgroupundo-test: " << error.what() << '\n';
      result = 1;
    }
    // The commands queue drawing icons: finish them while the application
    // and the scene are alive
    IconGenerator::instance()->shutdown();
    native.level.setLevel(nullptr);
  } catch (const std::exception& error) {
    std::cerr << "enteredgroupundo-test: " << error.what() << '\n';
    result = 1;
  }
  TImageCache::instance()->clear(true);
  return result;
}
