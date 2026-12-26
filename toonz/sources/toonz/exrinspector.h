// SPDX-License-Identifier: BSD-3-Clause
#pragma once

#include "../exr/exrdocument.h"
#include "tapp.h"
#include "toonz/txsheet.h"
#include "toonz/txshcell.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/tframehandle.h"
#include "toonz/txsheethandle.h"
#include <QLineEdit>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QFileDialog>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <memory>

namespace {
QString exrBounds(otexr::Window w) {
  return QStringLiteral("(%1, %2) – (%3, %4)")
      .arg(w.minX)
      .arg(w.minY)
      .arg(w.maxX)
      .arg(w.maxY);
}

void addExrInspector(QMenu *menu) {
  auto inspect = [](const QString &file) {
    auto *parent = QApplication::activeWindow();
    if (file.isEmpty()) return;
    using Parts = std::vector<otexr::PartDescription>;
    std::shared_ptr<Parts> parts;
    try {
#ifdef Q_OS_WIN
      auto path = std::filesystem::path(file.toStdWString());
#else
      auto path = std::filesystem::u8path(file.toUtf8().constData());
#endif
      parts = std::make_shared<Parts>(otexr::inspectDocument(path));
    } catch (const std::exception &e) {
      QMessageBox::warning(parent, QObject::tr("EXR Inspector"),
                           QString::fromUtf8(e.what()));
      return;
    }
    auto *panel = new QDialog(parent);
    panel->setAttribute(Qt::WA_DeleteOnClose);
    panel->setWindowTitle(QObject::tr("EXR Inspector — %1").arg(file));
    auto *layout   = new QVBoxLayout(panel);
    auto *selector = new QComboBox(panel);
    auto *windows  = new QLabel(panel);
    auto *tree     = new QTreeWidget(panel);
    auto *copy     = new QPushButton(QObject::tr("Copy channel name"), panel);
    layout->addWidget(selector);
    layout->addWidget(windows);
    auto *filter = new QLineEdit(panel);
    filter->setPlaceholderText(QObject::tr("Filter channels by name"));
    layout->addWidget(filter);
    layout->addWidget(tree);
    QObject::connect(
        filter, &QLineEdit::textChanged, tree, [tree](const QString &query) {
          tree->clearSelection();
          for (int i = 0; i < tree->topLevelItemCount(); ++i) {
            auto *item = tree->topLevelItem(i);
            item->setHidden(
                !item->text(0).contains(query, Qt::CaseInsensitive));
          }
        });
    layout->addWidget(copy);
    tree->setRootIsDecorated(false);
    tree->setHeaderLabels({QObject::tr("Channel"), QObject::tr("Type"),
                           QObject::tr("Sampling (X × Y)")});
    tree->setColumnWidth(0, 240);
    for (const auto &part : *parts)
      selector->addItem(QStringLiteral("%1   %2   [%3]")
                            .arg(selector->count())
                            .arg(QString::fromStdString(part.name))
                            .arg(QString::fromStdString(part.storage)));
    auto refresh = [=](int index) {
      tree->clear();
      filter->clear();
      copy->setEnabled(false);
      if (index < 0) return;
      const auto &part = parts->at(index);
      windows->setText(
          QObject::tr("Data %1     Display %2")
              .arg(exrBounds(part.dataWindow), exrBounds(part.displayWindow)) +
          (part.deep
               ? QObject::tr("\nDeep samples retained in file. Metadata only.")
               : QString()));
      for (const auto &c : part.channels) {
        const auto type = c.type == otexr::SampleType::Half   ? "HALF"
                          : c.type == otexr::SampleType::UInt ? "UINT"
                                                              : "FLOAT";
        new QTreeWidgetItem(
            tree,
            QStringList{
                QString::fromStdString(c.name), QString::fromLatin1(type),
                QStringLiteral("%1 × %2").arg(c.xSampling).arg(c.ySampling)});
      }
    };
    QObject::connect(selector,
                     QOverload<int>::of(&QComboBox::currentIndexChanged), panel,
                     refresh);
    QObject::connect(tree, &QTreeWidget::itemSelectionChanged, panel, [=] {
      copy->setEnabled(!tree->selectedItems().isEmpty());
    });
    QObject::connect(copy, &QPushButton::clicked, panel, [=] {
      if (auto *item = tree->currentItem())
        QApplication::clipboard()->setText(item->text(0));
    });
    refresh(selector->currentIndex());
    panel->resize(580, 410);
    panel->show();
  };
  auto *browse = menu->addAction(QObject::tr("EXR Inspector..."));
  QObject::connect(browse, &QAction::triggered, menu, [inspect] {
    inspect(QFileDialog::getOpenFileName(QApplication::activeWindow(),
                                         QObject::tr("Inspect OpenEXR"),
                                         QString(), "OpenEXR (*.exr *.EXR)"));
  });
  auto *current = menu->addAction(QObject::tr("Inspect Current EXR Cell"));
  QObject::connect(current, &QAction::triggered, menu, [inspect] {
    auto *app   = TApp::instance();
    auto *sheet = app->getCurrentXsheet()->getXsheet();
    auto *scene = app->getCurrentScene()->getScene();
    int col     = app->getCurrentColumn()->getColumnIndex();
    if (scene && sheet && col >= 0 &&
        !app->getCurrentFrame()->isEditingLevel()) {
      auto cell = sheet->getCell(app->getCurrentFrame()->getFrame(), col);
      if (auto *level = cell.getSimpleLevel()) {
        auto path = scene->decodeFilePath(level->getPath());
        if (path.getType() == "exr") {
          if (!path.getFrame().isNoFrame())
            path = path.withFrame(cell.getFrameId());
          inspect(path.getQString());
          return;
        }
      }
    }
    QMessageBox::information(
        QApplication::activeWindow(), QObject::tr("EXR Inspector"),
        QObject::tr("Select an exposed EXR cell in the Xsheet."));
  });
}
}  // namespace
