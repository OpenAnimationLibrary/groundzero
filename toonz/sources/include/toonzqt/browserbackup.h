#pragma once

#include <QString>

namespace BrowserBackup {

// Only the final suffix belongs to the backup. Keep dots, case, frame
// numbers and the original extension intact, including in a full path.
inline QString originalName(const QString &name) {
  if (!name.endsWith(QStringLiteral(".bak"), Qt::CaseInsensitive)) return {};
  return name.left(name.size() - 4);
}

}  // namespace BrowserBackup
