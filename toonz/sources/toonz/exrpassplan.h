// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include "toonz/txsheet.h"
#include "toonz/fxdag.h"
#include "toonz/tcolumnfxset.h"
#include "tfx.h"
#include "toonz/amlevelrender.h"
#include "toonz/txshcolumn.h"
#include "tparamcontainer.h"
#include "tnotanimatableparam.h"
#include "toutputproperties.h"
#include "columnselection.h"
#include "toonzqt/tselectionhandle.h"
#include "tapp.h"
#include <QString>
#include <QSet>
#include <vector>
#include <stdexcept>

namespace exrrender {
struct Pass {
  QString name;
  TFxP root;
  bool raw;
};

struct Plan {
  std::vector<Pass> passes{{QString(), TFxP(), false}};
  QSet<QString> names;

  void add(QString name, TFx *root, bool raw = false) {
    name = name.trimmed();
    if (!root || name.isEmpty() || name.contains('.') ||
        name.contains(QChar(0)) || name.toUtf8().size() > 250 ||
        names.contains(name.toCaseFolded()))
      throw std::runtime_error(
          "EXR layers need connected sources and unique names without dots "
          "(250 UTF-8 bytes maximum).");
    names.insert(name.toCaseFolded());
    passes.push_back({name, TFxP(root), raw});
  }

  // Build transient #83 nodes per model. Keep their column connections
  // alive for this render only. They never enter the persisted FX DAG.
  void models(TXsheet *sheet, int mask) {
    const auto before = passes.size();
    for (int i = 0; i < sheet->getColumnCount(); ++i) {
      auto column = sheet->getColumn(i);
      if (!column || !column->isPreviewVisible() ||
          !isNativeModelColumn(column->getFx()))
        continue;
      for (int mode = 0; mode < 2; ++mode) {
        if (!(mask & (mode ? TOutputProperties::Depth3D
                           : TOutputProperties::Coverage3D)))
          continue;
        TFxP node(TFx::create("STD_renderPass3DFx"));
        if (!node) throw std::runtime_error("3D Render Pass FX unavailable.");
        auto param =
            dynamic_cast<TIntEnumParam *>(node->getParams()->getParam("pass"));
        if (!param) throw std::runtime_error("Missing 3D pass selector.");
        param->setValue(mode);
        QString name =
            QStringLiteral("Col%1_").arg(i + 1) +
            (mode ? QStringLiteral("Depth") : QStringLiteral("Coverage"));
        node->setFxId(name.toStdWString());
        node->getInputPort(0)->setFx(column->getFx());
        add(name, node.getPointer(), true);
      }
    }
    if (passes.size() == before)
      throw std::runtime_error(
          "No visible native A:M or GLB model columns for 3D EXR passes.");
  }

  void columns(TXsheet *sheet) {
    auto selection = dynamic_cast<TColumnSelection *>(
        TApp::instance()->getCurrentSelection()->getSelection());
    if (!selection || selection->isEmpty())
      throw std::runtime_error(
          "Select Xsheet column headers before rendering EXR layers.");
    for (int index : selection->getIndices()) {
      auto column = index >= 0 && index < sheet->getColumnCount()
                        ? sheet->getColumn(index)
                        : nullptr;
      if (!column || !column->isPreviewVisible() || column->isEmpty() ||
          (column->getColumnType() != TXshColumn::eLevelType &&
           column->getColumnType() != TXshColumn::eZeraryFxType))
        throw std::runtime_error(
            "Select only visible, populated level or generator columns.");
      // A stable column index keeps the layer name identical across holds,
      // drawing substitutions and localized column captions.
      add(QStringLiteral("Col%1").arg(index + 1), column->getFx());
    }
  }

  void named(TXsheet *sheet) {
    auto nodes = sheet->getFxDag()->getInternalFxs();
    for (int i = 0; i < nodes->getFxCount(); ++i) {
      TFx *fx = nodes->getFx(i);
      if (fx->getFxType() != "STD_exrPassFx") continue;
      auto source = fx->getInputPort(0)->getFx();
      add(QString::fromStdWString(fx->getName().empty() ? fx->getFxId()
                                                        : fx->getName()),
          source, source && source->getFxType() == "STD_renderPass3DFx");
    }
    if (names.isEmpty())
      throw std::runtime_error(
          "Add an EXR Pass FX to the schematic and connect its Source.");
  }
};
}  // namespace exrrender
