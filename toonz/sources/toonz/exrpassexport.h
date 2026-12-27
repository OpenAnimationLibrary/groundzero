// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include "deepexrexport.h"
#include "../exr/exrpack.h"
#include "../exr/numberedpass.h"
#include <QProgressDialog>
#include <QTimer>
#include <algorithm>
#include <future>
#include <atomic>
#include <chrono>
#include <QApplication>
#include <QFileDialog>
#include <QFile>
#include <QLineEdit>
#include <stdexcept>
#include <QFileInfo>
#include <QInputDialog>
#include <QMenu>
#include <QMessageBox>
#include <QTemporaryDir>

namespace {
void addExrPassExport(QMenu *menu) {
  DeepExrExport::addAction(menu);
  auto run = [](bool sequence) {
    auto *parent = QApplication::activeWindow();
    auto beauty  = QFileDialog::getOpenFileName(
         parent,
        sequence ? QObject::tr("Choose first numbered beauty EXR")
                  : QObject::tr("Choose beauty EXR"),
         {}, "EXR (*.exr *.EXR)");
    if (beauty.isEmpty()) return;
    auto others = QFileDialog::getOpenFileNames(
        parent, QObject::tr("Choose additional EXR passes"),
        QFileInfo(beauty).absolutePath(), "EXR (*.exr *.EXR)");
    if (others.isEmpty()) return;
    std::vector<otexr::PassFile> passes{{"", beauty.toStdString()}};
    for (const auto &path : others) {
      bool ok = false;
      auto label =
          QInputDialog::getText(parent, QObject::tr("EXR layer"),
                                QFileInfo(path).fileName(), QLineEdit::Normal,
                                QFileInfo(path).completeBaseName(), &ok)
              .trimmed();
      if (!ok || label.isEmpty()) return;
      passes.push_back({label.toStdString(), path.toStdString()});
    }
    auto dest = QFileDialog::getSaveFileName(
        parent,
        sequence ? QObject::tr("Save first numbered EXR (match input frame)")
                 : QObject::tr("Save to a new EXR file"),
        {}, "EXR (*.exr)", nullptr, QFileDialog::DontConfirmOverwrite);
    if (dest.isEmpty()) return;
    if (!dest.endsWith(".exr", Qt::CaseInsensitive)) dest += ".exr";
    try {
      auto pack = [](const std::vector<otexr::PassFile> &passes,
                     const QString &dest) {
        QTemporaryDir dir(QFileInfo(dest).absolutePath() + "/.ot3d-XXXXXX");
        if (!dir.isValid() || QFileInfo::exists(dest))
          throw std::runtime_error("Choose a new file in a writable folder");
        const auto tmp = dir.filePath("packed.exr");
        otexr::packPasses(passes, tmp.toStdString());
        if (!QFile::rename(tmp, dest))
          throw std::runtime_error("Could not finalize EXR");
      };
      if (!sequence) {
        pack(passes, dest);
        return;
      }
      std::vector<otexr::NumberedPass> sources;
      for (const auto &pass : passes) sources.emplace_back(pass.filename);
      otexr::NumberedPass output(dest.toStdString());
      int first = sources.front().first;
      for (const auto &source : sources)
        if (source.first != first)
          throw std::invalid_argument("Choose matching first frames");
      if (output.first != first)
        throw std::invalid_argument(
            "Number the destination with the same first frame");
      bool ok  = false;
      int last = QInputDialog::getInt(
          parent, QObject::tr("EXR sequence"),
          QObject::tr("Last frame (starting at %1)").arg(first), first, first,
          std::min(first + 9999, 999999999), 1, &ok);
      if (!ok) return;
      const int count = last - first + 1;
      QProgressDialog progress(
          QObject::tr("Checking input and output files..."),
          QObject::tr("Cancel"), 0, count, parent);
      progress.setWindowModality(Qt::ApplicationModal);
      progress.setAutoClose(false);
      progress.setAutoReset(false);
      std::atomic<int> done{0};
      std::atomic<bool> cancel{false}, writing{false};
      auto job = std::async(std::launch::async, [&] {
        for (int stage = 0; stage < 2; ++stage) {
          writing = stage == 1;
          for (int frame = first; frame <= last; ++frame) {
            if (cancel.load()) return;
            auto target = QString::fromStdString(output.at(frame));
            if (QFileInfo::exists(target))
              throw std::runtime_error("Output exists: " + output.at(frame));
            for (size_t n = 0; n < sources.size(); ++n) {
              passes[n].filename = sources[n].at(frame);
              if (!QFileInfo(QString::fromStdString(passes[n].filename))
                       .isFile())
                throw std::runtime_error("Missing pass: " + passes[n].filename);
            }
            if (stage) {
              try {
                pack(passes, target);
              } catch (const std::exception &e) {
                throw std::runtime_error("Frame " + std::to_string(frame) +
                                         ": " + e.what());
              }
              ++done;
            }
          }
        }
      });
      QTimer timer;
      QObject::connect(&timer, &QTimer::timeout, &progress, [&] {
        if (writing.load())
          progress.setLabelText(QObject::tr("Packing EXR sequence..."));
        progress.setValue(done.load());
        if (job.wait_for(std::chrono::milliseconds(0)) ==
            std::future_status::ready)
          progress.accept();
      });
      timer.start(100);
      progress.exec();
      timer.stop();
      cancel = true;
      job.get();
      QMessageBox::information(
          parent, QObject::tr("EXR sequence"),
          QObject::tr("Wrote %1 of %2 frames.").arg(done.load()).arg(count));
    } catch (const std::exception &e) {
      QMessageBox::warning(parent, QObject::tr("EXR export"),
                           QString::fromUtf8(e.what()));
    }
  };
  QObject::connect(menu->addAction(QObject::tr("Export Multi-Pass EXR...")),
                   &QAction::triggered, menu, [run] { run(false); });
  QObject::connect(
      menu->addAction(QObject::tr("Export Multi-Pass EXR Sequence...")),
      &QAction::triggered, menu, [run] { run(true); });
}
}  // namespace
