#include "editorcommandsintegrationtest.h"

#include "columncommand.h"
#include "iocommand.h"
#include "nativeuiintegrationtest.h"
#include "storyboardtiming.h"
#include "storyboardtimingcore.h"
#include "tapp.h"
#include "tdoubleparam.h"
#include "tundo.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/tstageobject.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshcell.h"
#include "toonz/txshsimplelevel.h"

#include <QDir>
#include <QImage>
#include <QString>
#include <QTemporaryDir>

#include <iostream>
#include <stdexcept>
#include <vector>

namespace {

void require(bool condition, const char *message) {
  if (!condition) throw std::runtime_error(message);
}

void reset() {
  QString error;
  if (!resetNativeUiIntegrationScene(&error))
    throw std::runtime_error(error.toStdString());
}

TXsheet *sheet() { return TApp::instance()->getCurrentXsheet()->getXsheet(); }
ToonzScene *scene() { return TApp::instance()->getCurrentScene()->getScene(); }
int columns() { return sheet()->getColumnCount(); }
void undo() { TUndoManager::manager()->undo(); }
void redo() { TUndoManager::manager()->redo(); }

QString writeDrawing(const QTemporaryDir &directory) {
  const QString path = directory.filePath("drawing.png");
  QImage picture(16, 16, QImage::Format_ARGB32);
  picture.fill(QColor(20, 100, 190, 255));
  require(picture.save(path), "Cannot write the drawing fixture");
  return path;
}

// E30: an empty sheet shows one placeholder column. Insert Column added the
// requested column and one more, and its undo removed only the requested one.
void insertColumnOnEmptySheetUndoesExactly() {
  for (const int index : {0, 3}) {
    reset();
    require(columns() == 0, "The reset scene is not empty");
    ColumnCmd::insertEmptyColumn(index);
    const int inserted = columns();
    require(inserted == index + 1,
            "Insert Column on an empty sheet added more than the requested "
            "column (and the empty ones before it)");
    undo();
    require(columns() == 0, "Undo of Insert Column left a column behind");
    redo();
    require(columns() == inserted, "Redo of Insert Column changed the sheet");
    undo();
    require(columns() == 0, "Undo after redo left a column behind");
  }
}

// E29: Load Level into the empty column past the last one creates that
// column; undo removed the cells only and left the column.
void loadLevelUndoRemovesTheColumnItCreated(const QString &drawing) {
  for (const int column : {0, 2}) {
    reset();
    IoCmd::LoadResourceArguments args{TFilePath(drawing)};
    args.importPolicy    = IoCmd::LoadResourceArguments::LOAD;
    args.renamePolicy    = IoCmd::LoadResourceArguments::RenamePolicy::NEVER;
    args.convertPolicy   = IoCmd::LoadResourceArguments::ConvertPolicy::NEVER;
    args.cachingBehavior = IoCmd::LoadResourceArguments::ON_DEMAND;
    args.row0            = 0;
    args.col0            = column;
    args.expose          = true;
    require(IoCmd::loadResources(args, false) == 1, "The drawing did not load");
    require(columns() == column + 1 && !sheet()->getCell(0, column).isEmpty(),
            "Load Level did not expose into the chosen column");
    undo();
    require(columns() == 0,
            "Undo of Load Level left the empty column it created");
    redo();
    require(columns() == column + 1 && !sheet()->getCell(0, column).isEmpty(),
            "Redo of Load Level did not restore the column and its cells");
    undo();
    require(columns() == 0, "Undo after redo left the column behind");
  }
}

// E29, same cause in Expose Level: the cells go into a column past the last.
void exposeLevelUndoRemovesTheColumnItCreated(const QString &drawing) {
  reset();
  TXshLevel *level = scene()->loadLevel(TFilePath(drawing));
  require(level && level->getSimpleLevel(), "The drawing did not load");
  TXshSimpleLevel *simple = level->getSimpleLevel();
  const std::vector<TFrameId> fids{simple->getFirstFid()};
  require(IoCmd::exposeLevel(simple, 0, 2, fids, false, false),
          "Expose Level failed");
  require(columns() == 3 && !sheet()->getCell(0, 2).isEmpty(),
          "Expose Level did not fill the chosen column");
  undo();
  require(columns() == 0,
          "Undo of Expose Level left the empty columns it created");
}

}  // namespace

void runEditorCommandNativeChecks() {
  QTemporaryDir directory(QDir::current().filePath("editor-commands-XXXXXX"));
  require(directory.isValid(), "Cannot prepare the disposable fixture folder");
  const QString drawing = writeDrawing(directory);
  insertColumnOnEmptySheetUndoesExactly();
  loadLevelUndoRemovesTheColumnItCreated(drawing);
  exposeLevelUndoRemovesTheColumnItCreated(drawing);
  reset();
  std::cout << "editor-commands: PASS" << std::endl;
}
