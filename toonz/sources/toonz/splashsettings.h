// SPDX-License-Identifier: BSD-3-Clause
#pragma once

#include "tenv.h"
#include "tfilepath.h"
#include "toonz/toonzfolders.h"
#include "tsystem.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QUrl>

namespace SplashSettings {

// The two applications can share a Stuff tree and report the same Qt app name.
inline QString product() { return QStringLiteral("groundzero"); }

// One UTF-8 path per profile. Startup can read it without initializing
// Preferences, copying templates or creating directories.
inline QString settingsFile() {
  const QDir profile(ToonzFolder::getMyModuleDir().getQString());
  return profile.absoluteFilePath("splash-" + product() + ".path");
}

inline QString path() {
  const QString root = TEnv::getStuffDir().getQString();
  if (root.isEmpty()) return {};

  QFile file(settingsFile());
  if (!QFileInfo(file).isFile() || !file.open(QIODevice::ReadOnly)) return {};
  const QByteArray bytes = file.read(128 * 1024);
  if (!file.atEnd() || file.error() != QFile::NoError || bytes.isEmpty() ||
      bytes.contains('\0'))
    return {};

  const QString stored = QString::fromUtf8(bytes);
  if (QDir::isAbsolutePath(stored)) return stored;
  return QDir(root).absoluteFilePath(stored);
}

inline bool setPath(const QString &absolutePath) {
  const QString root = TEnv::getStuffDir().getQString();
  if (root.isEmpty()) return false;
  const QString target = settingsFile();
  if (absolutePath.isEmpty())
    return !QFileInfo::exists(target) || QFile::remove(target);
  if (!QDir::isAbsolutePath(absolutePath)) return false;

  // Keep images inside Stuff portable. External choices stay absolute.
  const QString full = QDir::fromNativeSeparators(absolutePath);
  QString stored     = QDir(root).relativeFilePath(full);
  if (stored == ".." || stored.startsWith("../") ||
      QDir::isAbsolutePath(stored))
    stored = full;

  if (!QDir().mkpath(QFileInfo(target).absolutePath())) return false;
  const QByteArray bytes = stored.toUtf8();
  QSaveFile file(target);
  return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() &&
         file.commit();
}

inline QString generatedFile() {
  const QString root = TEnv::getStuffDir().getQString();
  if (root.isEmpty()) return {};

  const QString user =
      QString::fromLatin1(QUrl::toPercentEncoding(TSystem::getUserName()));
  return QDir(root).absoluteFilePath("splash/" + product() + "-" + user +
                                     ".png");
}

}  // namespace SplashSettings
