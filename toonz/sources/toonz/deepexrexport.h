// SPDX-License-Identifier: BSD-3-Clause
#pragma once

#include "deepexrrender.h"
#include "../exr/exrdocument.h"
#include "tapp.h"
#include "toonz/tframehandle.h"
#include "toonz/tscenehandle.h"
#include "toonz/txsheethandle.h"

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QProgressDialog>
#include <QPushButton>
#include <QFileDialog>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <QTemporaryDir>

namespace DeepExrExport {

inline void saveFrame(ToonzScene *scene, int frame,
                      const QString &destination) {
  const QFileInfo target(destination);
  if (target.exists() || target.isSymLink())
    throw std::runtime_error(
        "Choose a new file. Deep EXR export never overwrites files.");
  QTemporaryDir dir(target.absolutePath() + "/.deep-exr-XXXXXX");
  if (!dir.isValid()) throw std::runtime_error("Choose a writable folder.");
  const auto staging = dir.filePath("frame.exr");
#ifdef Q_OS_WIN
  const auto path = std::filesystem::path(staging.toStdWString());
#else
  const auto path = std::filesystem::u8path(staging.toUtf8().constData());
#endif
  const auto limits = otexr::frameLimits();
  otexr::writeDeepScanlines(path, renderFrame(scene, frame, limits), limits);
  // Publish only a closed, complete file. QFile::rename refuses an existing
  // destination, including one created while the render was running.
  if (!QFile::rename(staging, destination))
    throw std::runtime_error(
        "Cannot publish the Deep EXR. Choose a new filename.");
}

inline void addAction(QMenu *menu) {
  auto *action = menu->addAction(QObject::tr("Export Deep EXR..."));
  QObject::connect(action, &QAction::triggered, menu, [] {
    auto *parent     = QApplication::activeWindow();
    auto *app        = TApp::instance();
    auto *scene      = app->getCurrentScene()->getScene();
    const auto title = QObject::tr("Export Deep EXR");
    if (!scene || !app->getCurrentFrame()->isEditingScene() ||
        scene->getTopXsheet() != app->getCurrentXsheet()->getXsheet()) {
      QMessageBox::information(
          parent, title,
          QObject::tr("Choose a frame in the main Xsheet to export."));
      return;
    }
    const int frame = app->getCurrentFrame()->getFrame();
    int first, last, step;
    if (!scene->getProperties()->getOutputProperties()->getRange(first, last,
                                                                 step)) {
      first = 0;
      last  = scene->getTopXsheet()->getFrameCount() - 1;
    }
    step = std::max(1, step);
    QMessageBox options(
        QMessageBox::Question, title,
        QObject::tr(
            "Render visible drawing columns at camera resolution. "
            "Each covered pixel keeps its samples, depth and stacking order. "
            "Existing Deep EXR inputs must be camera-aligned. "
            "Backgrounds, downstream FX and non-drawing columns are omitted."),
        QMessageBox::Cancel, parent);
    auto *single = options.addButton(QObject::tr("Frame %1").arg(frame + 1),
                                     QMessageBox::AcceptRole);
    QPushButton *range = nullptr;
    if (last > first && first >= 0)
      range = options.addButton(QObject::tr("Xsheet %1-%2, step %3")
                                    .arg(first + 1)
                                    .arg(last + 1)
                                    .arg(step),
                                QMessageBox::ActionRole);
    options.setDefaultButton(single);
    options.exec();
    const bool sequence = range && options.clickedButton() == range;
    if (!sequence && options.clickedButton() != single) return;
    if (!sequence) {
      first = last = frame;
      step         = 1;
    }
    auto destination = QFileDialog::getSaveFileName(
        parent,
        sequence ? QObject::tr("Choose a base name for numbered Deep EXRs")
                 : QObject::tr("Save a new Deep EXR file"),
        {}, "OpenEXR (*.exr)", nullptr, QFileDialog::DontConfirmOverwrite);
    if (destination.isEmpty()) return;
    if (!destination.endsWith(".exr", Qt::CaseInsensitive))
      destination += ".exr";
    try {
      const int count = (last - first) / step + 1;
      const QFileInfo info(destination);
      const auto filename = [&](int row) {
        if (!sequence) return destination;
        return info.dir().filePath(
            info.completeBaseName() + "." +
            QString::number(row + 1).rightJustified(4, '0') + ".exr");
      };
      // Catch existing files before publishing any of a sequence. saveFrame
      // rechecks the destination at publication in case of a racing writer.
      for (int i = 0; i < count; ++i) {
        const QFileInfo target(filename(first + i * step));
        if (target.exists() || target.isSymLink())
          throw std::runtime_error(
              "An output already exists. Choose a new base name.");
      }
      QProgressDialog progress(QObject::tr("Rendering Deep EXR..."),
                               QObject::tr("Stop after frame"), 0, count,
                               parent);
      progress.setWindowTitle(title);
      progress.setWindowModality(Qt::ApplicationModal);
      progress.setMinimumDuration(0);
      for (int i = 0; i < count; ++i) {
        progress.setValue(i);
        if (progress.wasCanceled()) return;
        if (app->getCurrentScene()->getScene() != scene ||
            app->getCurrentXsheet()->getXsheet() != scene->getTopXsheet())
          throw std::runtime_error("The active scene changed during export.");
        const int row = first + i * step;
        saveFrame(scene, row, filename(row));
      }
      progress.setValue(count);
    } catch (const TException &error) {
      QMessageBox::warning(parent, title,
                           QString::fromStdWString(error.getMessage()));
    } catch (const std::exception &error) {
      QMessageBox::warning(parent, title, QString::fromUtf8(error.what()));
    } catch (...) {
      QMessageBox::warning(parent, title,
                           QObject::tr("Could not export the frame."));
    }
  });
}
}  // namespace DeepExrExport
