// SPDX-License-Identifier: BSD-3-Clause
#include "windowsmenu.h"

#include <QApplication>
#include <QSet>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char* reason) {
  if (!condition) throw std::runtime_error(reason);
}

QByteArray load(const QByteArray& xml) {
  QXmlStreamReader reader(xml);
  require(reader.readNextStartElement(), "missing XML menu");
  return WindowsMenu::readLayout(reader);
}

void checkLayout() {
  const auto layout = WindowsMenu::standard();
  require(!layout.isEmpty() && load(layout) == layout, "missing default menu");
  QFile file(QStringLiteral(":/menus/legacy-windows.xml"));
  require(file.open(QIODevice::ReadOnly), "missing legacy menu");
  const auto original = file.readAll();
  auto old            = original;
  require(old != layout && load(old) == layout, "stock layout did not upgrade");
  old.replace("<command>MI_OpenPrimitiveLibrary</command>", "");
  require(load(old) == layout, "pre-3D private copy did not upgrade");
  old.replace("<command>MI_OpenPalette",
              "<command label=\"Ink\">MI_OpenPalette");
  require(load(old).contains("label=\"Ink\""), "custom label discarded");
  old.replace(" label=\"Ink\"", "");
  old.replace("MI_OpenTimelineView", "MI_CustomCommand");
  require(load(old).contains("MI_CustomCommand"), "custom action discarded");

  QXmlStreamReader reader(layout);
  require(reader.readNextStartElement(), "missing Windows menu");
  int rows = 0;
  QSet<QString> commands;
  auto checkCommand = [&](const QString& group) {
    const QString id = reader.readElementText();
    require(!commands.contains(id), "duplicate command");
    commands.insert(id);
    if (id == QStringLiteral("MI_OpenPrimitiveLibrary"))
      require(group == QStringLiteral("3D"), "misplaced primitive library");
    if (id == QStringLiteral("MI_ToggleSessionRecordingPanel"))
      require(group == QLatin1String(WindowsMenu::capture),
              "misplaced recorder");
    if (id == QStringLiteral("MI_FxParamEditor"))
      require(group == QLatin1String(WindowsMenu::rendering),
              "misplaced FX editor");
  };
  while (reader.readNextStartElement()) {
    const auto name = reader.name().toString();
    if (name == QStringLiteral("separator")) {
      reader.skipCurrentElement();
      continue;
    }
    ++rows;
    if (name == QStringLiteral("command")) {
      checkCommand(QString());
      continue;
    }
    const QString group = reader.attributes().value("title").toString();
    while (reader.readNextStartElement()) {
      if (reader.name().toString() == QStringLiteral("command"))
        checkCommand(group);
      else
        reader.skipCurrentElement();
    }
  }
  require(!reader.hasError() && rows == 19, "unexpected Windows layout");
  require(
      commands.contains(QStringLiteral("MI_OpenPrimitiveLibrary")) &&
          commands.contains(QStringLiteral("MI_ToggleSessionRecordingPanel")) &&
          commands.contains(QStringLiteral("MI_FxParamEditor")),
      "missing category anchors");
  QXmlStreamReader legacy(original);
  while (!legacy.atEnd()) {
    legacy.readNext();
    if (legacy.isStartElement() &&
        legacy.name().toString() == QStringLiteral("command")) {
      const QString id = legacy.readElementText();
      require(commands.contains(id), "lost a legacy command");
    }
  }
}

void checkOrder() {
  QMenu menu;
  auto* z     = menu.addAction(QStringLiteral("&Zulu"));
  auto* a     = menu.addAction(QStringLiteral("Alpha [WIP]"));
  auto* sep   = menu.addSeparator();
  auto* reset = menu.addAction(QStringLiteral("A reset"));
  WindowsMenu::sortSections(&menu);
  require(menu.actions().at(0) == a && menu.actions().at(1) == z &&
              menu.actions().at(2) == sep && menu.actions().last() == reset,
          "sorting crossed a separator or changed command identity");
  z->setText(QStringLiteral("Aardvark"));
  WindowsMenu::sortSections(&menu);
  require(menu.actions().first() == z, "changed caption did not sort");
}
}  // namespace

int main(int argc, char** argv) {
  qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("offscreen"));
  QApplication app(argc, argv);
  try {
    checkLayout();
    checkOrder();
  } catch (const std::exception& error) {
    std::cerr << error.what() << std::endl;
    return 1;
  }
  return 0;
}
