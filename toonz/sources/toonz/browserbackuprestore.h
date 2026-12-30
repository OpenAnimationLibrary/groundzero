#pragma once

#include "toonzqt/browserbackup.h"
#include "toonz/libraryitems.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <algorithm>
#include <filesystem>

namespace BrowserBackup {

enum class RestoreResult {
  Restored,
  Conflict,
  InvalidName,
  InvalidSource,
  Failed
};

// Restore exactly one file in its own folder. Only retry with overwrite set
// after the user confirms replacement of this particular name.
inline RestoreResult restore(const QString &backupPath, const QString &fileName,
                             bool overwrite = false) {
  const QFileInfo source(backupPath);
  if (originalName(source.fileName()).isEmpty() || !source.isFile() ||
      source.isSymLink())
    return RestoreResult::InvalidSource;

  const auto name = fileName.toStdWString();
  if (fileName.trimmed().isEmpty() || fileName.endsWith('.') ||
      fileName.endsWith(' ') || LibraryItems::isReservedName(name) ||
      std::any_of(name.begin(), name.end(), LibraryItems::isForbiddenChar))
    return RestoreResult::InvalidName;

  QFileInfo target(source.absoluteDir(), fileName);
  if (target.isSymLink() || (target.exists() && !target.isFile()))
    return RestoreResult::InvalidName;

  if (!target.exists()) {
    // QFile::rename refuses to overwrite a newly arrived file.
    if (QFile::rename(source.absoluteFilePath(), target.absoluteFilePath()))
      return RestoreResult::Restored;
    target.refresh();
    return target.isFile() && !target.isSymLink() ? RestoreResult::Conflict
                                                  : RestoreResult::Failed;
  }

  namespace fs          = std::filesystem;
  const auto nativePath = [](const QString &path) {
#ifdef Q_OS_WIN
    return fs::path(path.toStdWString());
#else
    return fs::path(QFile::encodeName(path).constData());
#endif
  };
  const auto from = nativePath(source.absoluteFilePath());
  const auto to   = nativePath(target.absoluteFilePath());
  std::error_code error;
  // Include alternate spellings and hard links to the backup itself.
  if (fs::equivalent(from, to, error)) return RestoreResult::InvalidName;
  // Even if the target is locked, offer to use another name.
  if (!overwrite) return RestoreResult::Conflict;
  if (error) return RestoreResult::Failed;

  // Same-directory replacement in one operation. Never remove the current
  // file first, even if it is locked or the rename fails.
  fs::rename(from, to, error);
  return error ? RestoreResult::Failed : RestoreResult::Restored;
}

}  // namespace BrowserBackup
