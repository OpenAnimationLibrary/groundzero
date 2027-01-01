#include "../lutfileparamfield.h"
#include "tundo.h"

#include <QApplication>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTemporaryDir>

#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
void require(bool ok, const char *message) {
  if (!ok) throw std::runtime_error(message);
}

void testFieldFactory() {
  TStringParamP text(L"");
  std::unique_ptr<ParamField> plain(ParamField::create(nullptr, "Text", text));
  require(dynamic_cast<StringParamField *>(plain.get()) &&
              !plain->findChild<QPushButton *>(),
          "An ordinary string gained a file browser");

  TFilePathParamP path(L"example.txt");
  path->setFileFilter("Text (*.txt)");
  TFilePathParamP copy(L"");
  copy->copy(path.getPointer());
  require(copy->getFileFilter() == path->getFileFilter() &&
              copy->getValue() == path->getValue(),
          "Copy lost the file filter or value");
  std::unique_ptr<ParamField> field(ParamField::create(nullptr, "File", path));
  require(dynamic_cast<FilePathParamField *>(field.get()) &&
              field->findChild<QLineEdit *>() &&
              field->findChildren<QPushButton *>().size() == 1,
          "A file parameter needs one generic Browse control");
}

void testLutEdits() {
  QTemporaryDir dir;
  require(dir.isValid(), "Cannot create a temporary LUT directory");
  const QString path = dir.filePath(QStringLiteral("look ") + QChar(0x8272) +
                                    QStringLiteral(".cube"));
  QFile file(path);
  const QByteArray data =
      "LUT_3D_SIZE 2\n0 0 0\n1 0 0\n0 1 0\n1 1 0\n"
      "0 0 1\n1 0 1\n0 1 1\n1 1 1\n";
  require(file.open(QIODevice::WriteOnly) && file.write(data) == data.size(),
          "Cannot create the identity LUT");
  file.close();

  TFilePathParamP actual(L"");
  actual->setName("lutFile");
  actual->setFileFilter("3D LUT files (*.cube *.3dl)");
  TFilePathParamP current = TParamP(actual->clone());
  require(current && current->getFileFilter() == actual->getFileFilter(),
          "The preview clone lost the file parameter or its filter");

  LutFileParamField field(nullptr, "LUT File", actual);
  field.setParam(current, actual, 0);
  auto *edit  = field.findChild<QLineEdit *>();
  auto *error = field.findChild<QLabel *>();
  require(edit && error && error->isHidden(), "Invalid initial LUT field");
  auto *history = TUndoManager::manager();
  history->reset();
  // Without application startup the undo budget is zero, so the second edit
  // would evict the first before we could check both entries.
  history->setUndoMemorySize(1);
  int previews = 0, commits = 0;
  QObject::connect(&field, &ParamField::currentParamChanged, &field,
                   [&] { ++previews; });
  QObject::connect(&field, &ParamField::actualParamChanged, &field,
                   [&] { ++commits; });

  field.setPath(path);
  const auto saved = path.toStdWString();
  require(actual->getValue() == saved && current->getValue() == saved &&
              previews == 1 && commits == 1 && history->getHistoryCount() == 1,
          "A valid selection must commit once and refresh the preview");

  // Exercise the native editingFinished connection as well as the path setter
  // used by the Browse and Preferences buttons.
  edit->setText(dir.filePath("missing.cube"));
  edit->editingFinished();
  require(
      !error->isHidden() && !error->text().isEmpty() && edit->text() == path,
      "Invalid typing must restore the previous path and show an error");
  field.setPath(dir.filePath("missing.3dl"));
  require(actual->getValue() == saved && current->getValue() == saved &&
              edit->text() == path && !error->isHidden() && previews == 1 &&
              commits == 1 && history->getHistoryCount() == 1,
          "Rejected paths changed the scene, preview or undo stack");

  edit->clear();
  edit->editingFinished();
  require(error->isHidden() && actual->getValue().empty() &&
              current->getValue().empty(),
          "Clearing the field must restore bypass and dismiss the error");
  require(previews == 2 && commits == 2 && history->getHistoryCount() == 2,
          "Clearing the field must preview, commit and add one undo entry");
  require(history->undo(), "Missing undo for clearing the path");
  field.update(0);
  require(actual->getValue() == saved && edit->text() == path,
          "Undo did not restore the LUT path");
  require(history->redo(), "Missing redo for clearing the path");
  field.update(0);
  require(actual->getValue().empty() && edit->text().isEmpty(),
          "Redo did not restore bypass");
  history->reset();
}
}  // namespace

int main(int argc, char **argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  QApplication app(argc, argv);
  try {
    testFieldFactory();
    testLutEdits();
    return 0;
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
