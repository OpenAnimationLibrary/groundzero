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

}  // namespace

void runEditorCommandNativeChecks() {
  QTemporaryDir directory(QDir::current().filePath("editor-commands-XXXXXX"));
  require(directory.isValid(), "Cannot prepare the disposable fixture folder");
  const QString drawing = writeDrawing(directory);
  insertColumnOnEmptySheetUndoesExactly();
  reset();
  std::cout << "editor-commands: PASS" << std::endl;
}
