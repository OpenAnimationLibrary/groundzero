// SPDX-License-Identifier: BSD-3-Clause
#pragma once

#include <QAction>
#include <QCollator>
#include <QFile>
#include <QMenu>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>

#include <algorithm>

namespace WindowsMenu {
// Keep the room editor, the built-in fallback and private copies of the old
// default in sync. Compare the entire Windows subtree, including labels,
// separators and order. Never write the upgraded layout back on startup.
inline QByteArray takeMenu(QXmlStreamReader& reader) {
  QByteArray xml;
  QXmlStreamWriter writer(&xml);
  int depth = 0;
  do {
    if (reader.isStartElement()) ++depth;
    if (reader.isEndElement()) --depth;
    if (!reader.isWhitespace() && !reader.isComment())
      writer.writeCurrentToken(reader);
    if (!depth) break;
    reader.readNext();
  } while (!reader.atEnd());
  return reader.hasError() ? QByteArray() : xml;
}

inline QByteArray standard() {
  static const QByteArray xml = [] {
    QFile file(QStringLiteral(":/menus/default.xml"));
    if (!file.open(QIODevice::ReadOnly)) return QByteArray();
    QXmlStreamReader reader(&file);
    if (reader.readNextStartElement()) {
      while (reader.readNextStartElement()) {
        if (reader.name().toString() == QStringLiteral("menu") &&
            reader.attributes().value("title").toString() ==
                QStringLiteral("Windows"))
          return takeMenu(reader);
        reader.skipCurrentElement();
      }
    }
    return QByteArray();
  }();
  return xml;
}

inline QByteArray readLayout(QXmlStreamReader& reader) {
  const QByteArray xml = takeMenu(reader);
  if (xml.isEmpty() || xml == standard()) return xml;
  static const QByteArray legacy = [] {
    QFile file(QStringLiteral(":/menus/legacy-windows.xml"));
    if (!file.open(QIODevice::ReadOnly)) return QByteArray();
    QXmlStreamReader old(&file);
    return old.readNextStartElement() ? takeMenu(old) : QByteArray();
  }();
  static const QByteArray beforePrimitives = QByteArray(legacy).replace(
      "<command>MI_OpenPrimitiveLibrary</command>", "");
  if ((xml == legacy || xml == beforePrimitives) && !standard().isEmpty())
    return standard();
  return xml;
}

// Identify destinations by their source title, even after a language switch.
// Double ampersands are Qt's literal menu ampersands.
inline constexpr auto capture =
    QT_TRANSLATE_NOOP("StackedMenuBar", "Capture && Audio");
inline constexpr auto rendering =
    QT_TRANSLATE_NOOP("StackedMenuBar", "FX && Rendering");
inline constexpr auto workspace =
    QT_TRANSLATE_NOOP("StackedMenuBar", "Workspace");

inline QMenu* section(QMenu* root, const char* source) {
  return root->findChild<QMenu*>(QString::fromLatin1(source),
                                 Qt::FindDirectChildrenOnly);
}

inline QString sortKey(const QAction* action) {
  QString label = action->text().section(QLatin1Char('\t'), 0, 0);
  label.remove(QLatin1Char('&'));
  if (label.endsWith(QStringLiteral(" [WIP]"))) label.chop(6);
  return label.trimmed();
}

// Reorder only within separator-delimited blocks. Never clear the menu:
// it owns the EXR actions, and all other actions retain their shortcuts.
inline void sortSections(QMenu* menu) {
  auto ordered = menu->actions();
  QCollator collator;
  collator.setCaseSensitivity(Qt::CaseInsensitive);
  for (int start = 0; start < ordered.size();) {
    int end = start;
    while (end < ordered.size() && !ordered.at(end)->isSeparator()) ++end;
    std::stable_sort(ordered.begin() + start, ordered.begin() + end,
                     [&](QAction* a, QAction* b) {
                       return collator.compare(sortKey(a), sortKey(b)) < 0;
                     });
    start = end + 1;
  }
  for (int i = 0; i < ordered.size(); ++i) {
    QAction* before = menu->actions().at(i);
    if (before != ordered.at(i)) menu->insertAction(before, ordered.at(i));
  }
}

// Delay collation until a menu is opened. This also picks up translated
// captions and the recorder command registered after the rooms are built.
inline void sortOnShow(QMenu* menu) {
  QObject::connect(menu, &QMenu::aboutToShow, menu,
                   [menu] { sortSections(menu); });
}
}  // namespace WindowsMenu
