// SPDX-License-Identifier: BSD-3-Clause
#pragma once

#include "toonzqt/qtcompat.h"

#include <QHash>
#include <QMenuBar>
#include <QSet>

namespace PanelMenuPaths {
// Remove mnemonic indicators but preserve the literal '&' in category names.
inline QString label(const QString& text) {
  QString result;
  for (int i = 0; i < text.size(); ++i) {
    if (text.at(i) != QLatin1Char('&')) {
      result += text.at(i);
    } else if (i + 1 < text.size() && text.at(i + 1) == QLatin1Char('&')) {
      result += QLatin1Char('&');
      ++i;
    }
  }
  return result.trimmed();
}

using Paths = QHash<QAction*, QString>;

// Never trigger aboutToShow. Menu actions own translated, room-specific
// captions. Submenu actions map to the path including their own title.
inline void collectMenu(const QList<QAction*>& actions, const QString& parent,
                        Paths& paths, QSet<QMenu*>& visited) {
  for (QAction* action : actions) {
    if (!action->isVisible() || action->isSeparator()) continue;
    if (QMenu* child = menuOfAction(action)) {
      if (visited.contains(child)) continue;
      visited.insert(child);
      const QString path = parent.isEmpty() ? label(action->text())
                                            : parent + QStringLiteral(" > ") +
                                                  label(action->text());
      paths.insert(action, path);
      collectMenu(child->actions(), path, paths, visited);
    } else if (!paths.contains(action)) {
      paths.insert(action, parent);
    }
  }
}

inline Paths collect(QMenuBar* bar) {
  Paths paths;
  QSet<QMenu*> visited;
  if (bar) collectMenu(bar->actions(), QString(), paths, visited);
  return paths;
}
}  // namespace PanelMenuPaths
