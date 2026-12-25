#include "vectoractionmenu.h"

#include "functioneditorvectoraction.h"
#include "tapp.h"
#include "texception.h"
#include "toonz/tframehandle.h"
#include "toonz/toonzscene.h"
#include "toonz/txshcell.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/vectoraction.h"
#include "toonz/tshapetween.h"
#include "toonzqt/dvdialog.h"

#include <QAction>
#include <QCryptographicHash>
#include <QTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QMenu>
#include <QMessageBox>
#include <QSaveFile>

namespace {

struct Target {
  TXsheet *xsheet;
  TXshLevelColumnP column;
  TXshCell cell;
  int row;

  bool isCurrent() const {
    auto *app       = TApp::instance();
    const int index = column->getIndex();
    return app->getCurrentXsheet()->getXsheet() == xsheet && index >= 0 &&
           xsheet->getColumn(index) == column.getPointer() &&
           !app->getCurrentFrame()->isPlaying() && !column->isLocked() &&
           xsheet->getCell(row, index) == cell;
  }

  QString path(const TFilePath &file) const {
    return xsheet->getScene()->decodeFilePath(file).getQString();
  }

  void change(const VectorActionBinding &binding, const QString &label) const {
    auto *app = TApp::instance();
    changeVectorActionBinding(column.getPointer(), binding,
                              app->getCurrentScene(), app->getCurrentXsheet(),
                              label);
  }
};

bool isActionPath(const QString &path) {
  return QFileInfo(path).suffix().compare("vact", Qt::CaseInsensitive) == 0;
}

QString chooseSavePath(QWidget *parent, const QString &title,
                       const QString &suggested) {
  QString path = QFileDialog::getSaveFileName(
      parent, title, suggested, QObject::tr("Vector Actions (*.vact)"), nullptr,
      QFileDialog::DontConfirmOverwrite);
  if (path.isEmpty()) return {};
  if (QFileInfo(path).suffix().isEmpty()) path += ".vact";
  const QFileInfo info(path);
  if (!isActionPath(path) ||
      (info.isSymLink() && !isActionPath(info.canonicalFilePath())))
    throw TException(
        QObject::tr("Choose a file with the .vact extension.").toStdWString());
  if (info.exists() &&
      QMessageBox::question(parent, title,
                            QObject::tr("Overwrite %1?").arg(path)) !=
          QMessageBox::Yes)
    return {};
  return info.absoluteFilePath();
}

void writeFile(const QString &path, const QByteArray &bytes) {
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() ||
      !file.commit())
    throw TException(QObject::tr("Could not save the vector Action.\n%1")
                         .arg(file.errorString())
                         .toStdWString());
}

QByteArray readActionBytes(const QString &path) {
  QFile file(path);
  if (!isActionPath(path) || !QFileInfo(path).isFile() ||
      !file.open(QIODevice::ReadOnly))
    throw TException(
        QObject::tr("Choose an existing .vact file.").toStdWString());
  const auto bytes = file.read(VectorAction::MaxBytes + 1);
  if (file.error() != QFileDevice::NoError)
    throw TException(file.errorString().toStdWString());
  return bytes;
}

VectorAction readFile(const QString &path) {
  return VectorAction::read(readActionBytes(path));
}

std::shared_ptr<const VectorAction> readFile(const QString &path,
                                             const TVectorImageP &image) {
  auto action = std::make_shared<VectorAction>(readFile(path));
  if (!action->matches(image))
    throw TException(
        action->strokeIds.empty()
            ? QObject::tr("The vector Action requires the same stroke "
                          "order and control point layout as its source "
                          "drawing.")
                  .toStdWString()
            : QObject::tr("No compatible stroke IDs were found. "
                          "Load the original drawing saved with this Action.")
                  .toStdWString());
  // Establish a local reference for legacy files and exact-layout retargets.
  if (action->strokeIds.empty() &&
      image->getStrokeCount() == action->topology.size())
    action->sourceDigest = VectorAction::forDrawing(image, false).sourceDigest;
  return action;
}

bool confirmReplace(const Target &target, QWidget *parent,
                    const QString &title) {
  const auto binding = target.column->getVectorAction();
  return !binding.action || binding.matches(target.cell) ||
         QMessageBox::question(
             parent, title,
             QObject::tr(
                 "Replace all Actions on the other drawing in this column?")) ==
             QMessageBox::Yes;
}

void checkActionPath(const Target &target, const QString &path,
                     bool saving = false) {
  const auto binding = target.column->getVectorAction();
  if (!binding.matches(target.cell)) return;
  auto check = [&](const TFilePath &other) {
    if (!other.isEmpty() && QFileInfo(target.path(other)) == QFileInfo(path))
      throw TException(
          QObject::tr("This Action is already attached. Select it in "
                      "Active Action or choose a different file.")
              .toStdWString());
  };
  if (!saving) check(binding.path);
  for (const auto &layer : binding.others) check(layer.path);
}

QByteArray fingerprint(const QByteArray &bytes) {
  return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
}

void enableAutoSave(TXshLevelColumn *column, const QString &path,
                    const QByteArray &baseline) {
  const auto file = QFileInfo(path).absoluteFilePath();
  column->setVectorActionWriter([file, expected = fingerprint(baseline)](
                                    const VectorAction &action) mutable {
    try {
      const auto bytes = action.write();
      if (QFileInfo(file).isSymLink() ||
          fingerprint(readActionBytes(file)) != expected)
        throw TException(
            QObject::tr("The Action file changed outside this column.")
                .toStdWString());
      writeFile(file, bytes);
      expected = fingerprint(bytes);
      return true;
    } catch (const TException &error) {
      const auto message =
          QObject::tr(
              "Auto Save Action paused for %1.\n%2\n"
              "Your edits remain in the scene. Use Save Action to save a copy.")
              .arg(file, QString::fromStdWString(error.getMessage()));
      // Show warnings after the current undo transaction has completed.
      QTimer::singleShot(0, [message] { DVGui::warning(message); });
      return false;
    }
  });
}

template <typename Command>
void runCommand(const Target &target, Command command) {
  if (!target.isCurrent()) return;
  try {
    command();
  } catch (const TException &error) {
    DVGui::warning(QString::fromStdWString(error.getMessage()));
  }
}

}  // namespace

bool vectorActionFileDiffers(const ToonzScene &scene,
                             const VectorActionBinding &binding) {
  if (!binding.action) return false;
  if (binding.path.isEmpty()) return true;
  try {
    const auto saved =
        readFile(scene.decodeFilePath(binding.path).getQString());
    return saved.strokeIds != binding.action->strokeIds ||
           saved.topology != binding.action->topology ||
           saved.channels != binding.action->channels;
  } catch (const TException &) {
    return true;
  }
}

void reloadVectorActionFromFile(TXshLevelColumn *column, QWidget *parent) {
  auto *app          = TApp::instance();
  auto *xsheet       = app->getCurrentXsheet()->getXsheet();
  const int index    = column->getIndex();
  const auto current = column->getVectorAction();
  if (!xsheet || column->getXsheet() != xsheet || index < 0 ||
      xsheet->getColumn(index) != column || column->isLocked() ||
      app->getCurrentFrame()->isPlaying() || !current.action ||
      current.path.isEmpty())
    return;

  const TXshLevelColumnP owner(column);
  const auto title = QObject::tr("Reload Vector Action");
  try {
    const TXshCell cell(current.level, current.fid);
    const auto path = xsheet->getScene()->decodeFilePath(current.path);
    auto binding    = current;
    binding.action =
        readFile(path.getQString(), TVectorImageP(cell.getImage(false)));
    if (QMessageBox::question(parent, title,
                              QObject::tr("Replace the attached keys with the "
                                          "saved keys from %1?")
                                  .arg(path.getQString())) !=
            QMessageBox::Yes ||
        app->getCurrentXsheet()->getXsheet() != xsheet ||
        owner->getXsheet() != xsheet || owner->getIndex() < 0 ||
        xsheet->getColumn(owner->getIndex()) != owner.getPointer() ||
        app->getCurrentFrame()->isPlaying() || owner->isLocked() ||
        owner->getVectorAction().revision != current.revision)
      return;
    owner->setVectorActionWriter({});
    changeVectorActionBinding(owner.getPointer(), binding,
                              app->getCurrentScene(), app->getCurrentXsheet(),
                              title);
  } catch (const TException &error) {
    DVGui::warning(QString::fromStdWString(error.getMessage()));
  }
}

void addVectorActionMenu(QMenu &menu, TXsheet *xsheet, int row, int index) {
  auto *app = TApp::instance();
  if (!xsheet || !xsheet->getScene() || row < 0 || index < 0 ||
      app->getCurrentFrame()->isPlaying())
    return;

  const auto cell = xsheet->getCell(row, index);
  auto *xcolumn   = xsheet->getColumn(index);
  auto *column    = xcolumn ? xcolumn->getLevelColumn() : nullptr;
  if (!column || !cell.m_level || cell.m_level->getType() != PLI_XSHLEVEL)
    return;

  const Target target{xsheet, TXshLevelColumnP(column), cell, row};
  auto *actions = menu.addMenu(QObject::tr("Action"));
  actions->setEnabled(!column->isLocked());
  if (ShapeTweens::isActive(column, row)) {
    actions
        ->addAction(QObject::tr(
            "Convert the tween frame to a drawing to use an Action"))
        ->setEnabled(false);
    return;
  }
  auto *parent = menu.parentWidget();

  const auto attach = [target](const QString &path,
                               std::shared_ptr<const VectorAction> action,
                               const QString &label) {
    auto previous = target.column->getVectorAction();
    VectorActionBinding next{target.cell.m_level, target.cell.m_frameId,
                             TFilePath(path), target.row, std::move(action)};
    if (previous.matches(target.cell)) {
      next.others = std::move(previous.others);
      next.others.push_back(
          {previous.path, previous.startRow, previous.action});
    }
    target.change(next, label);
    TApp::instance()->getCurrentFrame()->setFrame(target.row);
  };

  actions->addAction(
      QObject::tr("Create Action…"), actions, [target, parent, attach] {
        runCommand(target, [&] {
          const auto title = QObject::tr("Create Vector Action");
          const auto suggested =
              target.path(target.cell.m_level->getPath().withType("vact"));
          if (!confirmReplace(target, parent, title) || !target.isCurrent())
            return;
          const auto path = chooseSavePath(parent, title, suggested);
          if (path.isEmpty() || !target.isCurrent()) return;
          checkActionPath(target, path);
          const TVectorImageP image(target.cell.getImage(true));
          if (!image || !image->getStrokeCount())
            throw TException(
                QObject::tr("Choose a vector drawing with strokes.")
                    .toStdWString());
          auto action = std::make_shared<const VectorAction>(
              VectorAction::forDrawing(image));
          target.cell.getSimpleLevel()->touchFrame(target.cell.m_frameId);
          const auto bytes = action->write();
          writeFile(path, bytes);
          attach(path, action, title);
          enableAutoSave(target.column.getPointer(), path, bytes);
        });
      });

  actions->addAction(
      QObject::tr("Load Action…"), actions, [target, parent, attach] {
        runCommand(target, [&] {
          const auto title = QObject::tr("Load Vector Action");
          if (!confirmReplace(target, parent, title) || !target.isCurrent())
            return;
          const auto path = QFileDialog::getOpenFileName(
              parent, title,
              QFileInfo(target.path(target.cell.m_level->getPath()))
                  .absolutePath(),
              QObject::tr("Vector Actions (*.vact)"));
          if (path.isEmpty() || !target.isCurrent()) return;
          checkActionPath(target, path);
          auto action =
              readFile(path, TVectorImageP(target.cell.getImage(false)));
          attach(path, std::move(action), title);
        });
      });

  const auto current = column->getVectorAction();
  if (!current.matches(cell)) return;
  actions->addSeparator();
  auto *active = actions->addMenu(QObject::tr("Active Action"));
  auto entry   = [&](const TFilePath &path, int start) {
    return active->addAction(QObject::tr("%1 (frame %2)")
                                   .arg(QFileInfo(target.path(path)).fileName())
                                   .arg(start + 1));
  };
  auto *selected = entry(current.path, current.startRow);
  selected->setCheckable(true);
  selected->setChecked(true);
  selected->setEnabled(false);
  for (size_t i = 0; i < current.others.size(); ++i) {
    const auto &layer = current.others[i];
    auto *item        = entry(layer.path, layer.startRow);
    QObject::connect(
        item, &QAction::triggered, active,
        [target, i, revision = current.revision] {
          if (!target.isCurrent()) return;
          auto binding = target.column->getVectorAction();
          if (binding.revision != revision || i >= binding.others.size())
            return;
          auto &other = binding.others[i];
          std::swap(binding.path, other.path);
          std::swap(binding.startRow, other.startRow);
          std::swap(binding.action, other.action);
          target.change(binding, QObject::tr("Select Active Vector Action"));
        });
  }
  auto *automatic =
      actions->addAction(QObject::tr("Auto Save Action (This Session)"));
  automatic->setCheckable(true);
  automatic->setEnabled(!current.path.isEmpty());
  automatic->setChecked(column->autoSavesVectorAction());
  QObject::connect(
      automatic, &QAction::triggered, actions,
      [target, revision = current.revision](bool enabled) {
        runCommand(target, [&] {
          const auto binding = target.column->getVectorAction();
          if (binding.revision != revision) return;
          if (!enabled) {
            target.column->setVectorActionWriter({});
            return;
          }
          const auto path  = target.path(binding.path);
          const auto bytes = readActionBytes(path);
          const auto saved = VectorAction::read(bytes);
          if (saved.strokeIds != binding.action->strokeIds ||
              saved.topology != binding.action->topology ||
              saved.channels != binding.action->channels)
            throw TException(
                QObject::tr("The file differs. Save or reload the Action "
                            "before enabling automatic saves.")
                    .toStdWString());
          enableAutoSave(target.column.getPointer(), path, bytes);
        });
      });
  const auto saveLabel = vectorActionFileDiffers(*xsheet->getScene(), current)
                             ? QObject::tr("Save Action… (File Differs)")
                             : QObject::tr("Save Action…");
  actions->addAction(saveLabel, actions, [target, parent] {
    runCommand(target, [&] {
      auto binding = target.column->getVectorAction();
      if (!binding.matches(target.cell)) return;
      const auto path = chooseSavePath(
          parent, QObject::tr("Save Vector Action"), target.path(binding.path));
      if (path.isEmpty() || !target.isCurrent() ||
          binding.revision != target.column->getVectorAction().revision)
        return;
      checkActionPath(target, path, true);
      const auto bytes = binding.action->write();
      writeFile(path, bytes);
      const TFilePath saved(path);
      if (saved != binding.path) {
        binding.path = saved;
        target.change(binding, QObject::tr("Set Vector Action File"));
      }
      enableAutoSave(target.column.getPointer(), path, bytes);
    });
  });
  actions
      ->addAction(QObject::tr("Reload Action from File…"), actions,
                  [target, parent] {
                    if (target.isCurrent())
                      reloadVectorActionFromFile(target.column.getPointer(),
                                                 parent);
                  })
      ->setEnabled(!current.path.isEmpty());
  actions
      ->addAction(
          QObject::tr("Set Start to This Frame"), actions,
          [target] {
            if (!target.isCurrent()) return;
            auto binding = target.column->getVectorAction();
            if (!binding.matches(target.cell) || binding.startRow == target.row)
              return;
            binding.startRow = target.row;
            target.change(binding, QObject::tr("Move Vector Action Start"));
          })
      ->setEnabled(current.startRow != row);
  actions->addAction(QObject::tr("Remove Active Action"), actions,
                     [target, revision = current.revision] {
                       if (!target.isCurrent()) return;
                       auto binding = target.column->getVectorAction();
                       if (binding.revision != revision) return;
                       if (binding.others.empty()) {
                         binding = VectorActionBinding();
                       } else {
                         auto &other      = binding.others.back();
                         binding.path     = other.path;
                         binding.startRow = other.startRow;
                         binding.action   = other.action;
                         binding.others.pop_back();
                       }
                       target.change(
                           binding, QObject::tr("Remove Active Vector Action"));
                     });
  actions
      ->addAction(
          QObject::tr("Show Control Point in Function Editor…"), actions,
          [target, parent] {
            if (!target.isCurrent()) return;
            const auto binding = target.column->getVectorAction();
            if (!binding.matches(target.cell) ||
                binding.action->channels.empty())
              return;
            QStringList labels;
            std::vector<VectorAction::Point> points;
            for (const auto &[point, keys] : binding.action->channels) {
              labels << QObject::tr("Stroke %1, Point %2")
                            .arg(point.first + 1)
                            .arg(point.second + 1);
              points.push_back(point);
            }
            bool ok           = false;
            const auto choice = QInputDialog::getItem(
                parent, QObject::tr("Vector Action Curves"),
                QObject::tr("Control Point"), labels, 0, false, &ok);
            const int selected = labels.indexOf(choice);
            if (ok && selected >= 0 && target.isCurrent() &&
                target.column->getVectorAction().revision == binding.revision)
              showVectorActionInFunctionEditor(target.column.getPointer(),
                                               points[selected]);
          })
      ->setEnabled(!current.action->channels.empty());
}
