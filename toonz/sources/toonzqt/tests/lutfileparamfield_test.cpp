#include "../../toonz/visuallutgrid.h"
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

void testComparison() {
  QTemporaryDir dir;
  require(dir.isValid(), "Cannot create a temporary comparison directory");
  QStringList paths;
  auto add = [&](const QString &name, const QByteArray &bytes) {
    QFile file(dir.filePath(name));
    require(
        file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(),
        "Cannot create a comparison LUT");
    paths.append(file.fileName());
  };
  // Invert each channel in turn. If results are chained, the second image
  // will incorrectly retain inverted red and the identity will no longer match.
  for (int channel = 0; channel < 3; ++channel) {
    QByteArray cube("LUT_3D_SIZE 2\n");
    for (int i = 0; i < 8; ++i) {
      const int value = i ^ (1 << channel);
      cube += QByteArray::number(value & 1) + " " +
              QByteArray::number((value >> 1) & 1) + " " +
              QByteArray::number((value >> 2) & 1) + "\n";
    }
    add(QString::number(channel) + ".cube", cube);
  }
  QByteArray identity("3DMESH\nMesh 1 16\n0 512 1023\n");
  for (int r : {0, 32768, 65535})
    for (int g : {0, 32768, 65535})
      for (int b : {0, 32768, 65535})
        identity += QByteArray::number(r) + " " + QByteArray::number(g) + " " +
                    QByteArray::number(b) + "\n";
  add("identity.3dl", identity);
  add("broken.cube", "LUT_3D_SIZE 2\n");

  VisualLutGrid grid;
  grid.setFiles(paths);
  auto *layout = grid.findChild<QGridLayout *>();
  auto *count  = grid.findChild<QSpinBox *>();
  require(layout && count && count->value() == 4 && layout->count() == 4 &&
              grid.paths() == paths.mid(0, 4),
          "Expected four distinct default results");
  QImage input(2, 1, QImage::Format_ARGB32_Premultiplied);
  input.setPixel(0, 0, qRgba(12, 48, 100, 128));
  input.setPixel(1, 0, 0);
  const auto original = input.copy();
  const auto results  = LutComparison::compare(input, grid.paths());
  require(results.size() == 4 && input == original,
          "Input mutated or lost results");
  const auto half   = LutComparison::compare(input, paths.mid(0, 1), 0.5);
  const auto bypass = LutComparison::compare(input, paths.mid(0, 1), 0.0);
  require(half.size() == 1 && bypass.size() == 1 &&
              bypass[0].image == original &&
              half[0].image.pixel(0, 0) == qRgba(64, 48, 100, 128) &&
              half[0].image.pixel(1, 0) == 0,
          "Intensity must blend without changing alpha");
  grid.display(results, input);
  const QRgb expected[] = {qRgba(116, 48, 100, 128), qRgba(12, 80, 100, 128),
                           qRgba(12, 48, 28, 128), input.pixel(0, 0)};
  int applied           = -1;
  grid.applyLook        = [&](const LutComparison::Result &r) {
    applied = paths.indexOf(r.path);
  };
  for (int i = 0; i < 4; ++i) {
    const auto &image = results[i].image;
    require(image.size() == input.size() && image.pixel(0, 0) == expected[i] &&
                image.pixel(1, 0) == 0,
            "Results must sample the same premultiplied source independently");
    auto *item = layout->itemAtPosition(i / 2, i % 2);
    require(item && item->widget() && !item->widget()->isHidden(),
            "Missing visible 2 x 2 comparison cell");
    auto *box    = item->widget();
    auto *label  = box->findChild<QComboBox *>();
    auto *button = box->findChild<QPushButton *>();
    require(label && label->currentData().toString() == paths[i] &&
                label->currentText().contains(QFileInfo(paths[i]).fileName()) &&
                button && button->isEnabled(),
            "Missing label or valid Apply control");
    require(applied == -1, "Browsing must not apply a look");
  }
  auto *first = layout->itemAtPosition(0, 0)->widget();
  first->findChild<QPushButton *>()->click();
  require(applied == 0, "Apply targeted the wrong LUT");
  applied     = -1;
  auto *thumb = first->findChild<QLabel *>();
  require(thumb != nullptr, "Missing LUT thumbnail");
  auto doubleClick = [thumb] {
    QMouseEvent event(QEvent::MouseButtonDblClick, QPointF(2, 2), QPointF(2, 2),
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(thumb, &event);
  };
  grid.setActive(paths[0]);
  doubleClick();
  require(applied == -1 && !first->findChild<QPushButton *>()->isEnabled(),
          "Current LUT must not be applied twice");
  grid.setActive(QString());
  doubleClick();
  require(applied == 0, "Double click should use Apply");
  auto *selector = first->findChild<QComboBox *>();
  selector->setCurrentIndex(4);
  selector->activated(4);
  grid.display(LutComparison::compare(input, grid.paths()));
  require(!first->findChild<QPushButton *>()->isEnabled() &&
              !first->findChild<QLabel *>()->text().isEmpty() &&
              layout->itemAtPosition(0, 1)
                  ->widget()
                  ->findChild<QPushButton *>()
                  ->isEnabled(),
          "Invalid LUT should only disable its own cell and report inline");
  count->setValue(2);
  require(layout->count() == 2, "Preview count change ignored");
  count->setValue(4);
  grid.setFiles({paths[0], paths[0], paths[1]});
  require(layout->count() == 2 && grid.paths() == paths.mid(0, 2),
          "Do not duplicate looks to fill empty slots");
  grid.addFiles({paths[1], paths[2]});
  require(grid.paths() == paths.mid(0, 3),
          "Append must preserve existing looks and order");
  auto *show = grid.findChild<QAction *>("showOriginal");
  require(show && !show->isChecked() && !grid.matchIntensity->isChecked(),
          "Default view must show only full-strength LUTs");
  show->setChecked(true);
  grid.display(LutComparison::compare(input, grid.paths()), input);
  require(
      layout->count() == 4 && grid.paths().size() == 3 &&
          !layout->itemAtPosition(1, 1)->widget()->findChild<QPushButton *>(),
      "Original must be a separate read-only comparison");
  show->setChecked(false);
  require(layout->count() == 3, "Original should release grid space");
}

void testBrowserCommit() {
  auto *history = TUndoManager::manager();
  history->reset();
  history->setUndoMemorySize(1);
  TFilePathParamP param(L"+extras/old.cube");
  param->setName("lutFile");
  TFxHandle handle;
  int notifications = 0;
  QObject::connect(&handle, &TFxHandle::fxChanged, [&] { ++notifications; });
  const QString path = "$scenefolder/looks/new.3dl";
  FilePathParamField::commitPath(param, "LUT File", &handle, path);
  FilePathParamField::commitPath(param, "LUT File", &handle, path);
  require(param->getValue() == path.toStdWString() && notifications == 1 &&
              history->getHistoryCount() == 1,
          "Applying a coded LUT must make one undoable change");
  require(history->undo() && param->getValue() == L"+extras/old.cube" &&
              history->redo() && param->getValue() == path.toStdWString() &&
              notifications == 3,
          "Undo and redo must preserve aliases and refresh FX settings");
  history->reset();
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
    testComparison();
    testBrowserCommit();
    return 0;
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
