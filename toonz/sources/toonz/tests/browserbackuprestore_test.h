#pragma once

#include "../browserbackuprestore.h"

#include <QStringList>
#include <QTemporaryDir>
#include <stdexcept>

inline void runBrowserBackupRestoreTest() {
  using namespace BrowserBackup;
  using Result     = RestoreResult;
  const auto check = [](bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
  };
  const auto write = [&](const QString &path, const QByteArray &bytes) {
    QFile file(path);
    check(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(),
          "Cannot write backup fixture");
  };
  const auto read = [&](const QString &path) {
    QFile file(path);
    check(file.open(QIODevice::ReadOnly), "Cannot read restored file");
    return file.readAll();
  };

  QTemporaryDir dir;
  check(dir.isValid(), "Cannot create backup fixture folder");
  const QString leaf     = QStringLiteral("Scene.\u00e9.0001.png.BAK");
  const QString name     = originalName(leaf);
  const QString backup   = dir.filePath(leaf);
  const QString original = dir.filePath(name);
  check(name == QStringLiteral("Scene.\u00e9.0001.png"), "Wrong restore name");
  write(backup, "first");
  check(restore(backup, name) == Result::Restored && !QFile::exists(backup) &&
            read(original) == "first",
        "Restoring a missing original did not move the backup");

  write(backup, "second");
  check(restore(backup, name) == Result::Conflict &&
            read(original) == "first" && read(backup) == "second",
        "A name conflict changed the backup or original");
  const QString other = dir.filePath("New.png");
  check(restore(backup, "New.png") == Result::Restored &&
            !QFile::exists(backup) && read(original) == "first" &&
            read(other) == "second",
        "Restoring to another name changed the original");

  write(backup, "third");
  check(
      restore(backup, "New.png") == Result::Conflict && read(other) == "second",
      "An alternate name was overwritten without confirmation");
  check(restore(original, "New.png", true) == Result::InvalidSource &&
            restore(dir.filePath("missing.bak"), name, true) ==
                Result::InvalidSource,
        "Restore accepted an ordinary or missing file");
  check(QDir(dir.path()).mkdir("folder.bak") &&
            restore(dir.filePath("folder.bak"), name, true) ==
                Result::InvalidSource,
        "Restore accepted a directory as a backup");
  for (const QString &invalid :
       QStringList{"", ".", "..", "../test", "a/b", "a\\b", "C:stream",
                   "NUL.tnz", "name.", "folder.bak", leaf}) {
    check(restore(backup, invalid, true) == Result::InvalidName,
          "Restore accepted an unsafe name or the backup itself");
  }
#ifndef Q_OS_WIN
  check(QFile::link(backup, dir.filePath("link.bak")) &&
            restore(dir.filePath("link.bak"), name, true) ==
                Result::InvalidSource,
        "Restore accepted a symbolic link as a backup");
  check(QFile::link(original, dir.filePath("link.png")) &&
            restore(backup, "link.png", true) == Result::InvalidName,
        "Restore accepted a symbolic link as a target");
#endif
  check(read(backup) == "third" && read(original) == "first" &&
            read(other) == "second",
        "A rejected restore changed a file");
  check(restore(backup, name, true) == Result::Restored &&
            !QFile::exists(backup) && read(original) == "third" &&
            read(other) == "second",
        "Confirmed replacement did not move just the selected backup");
}
