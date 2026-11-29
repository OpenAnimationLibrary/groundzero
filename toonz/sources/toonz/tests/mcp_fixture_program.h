#pragma once

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QString>

namespace GroundzeroAutomation {

// The path of a test-only program (mcp_ffprobe_fixture, mcp_fake_rhubarb), or
// an empty string when none is built. The build puts these programs in an
// mcp-fixtures folder at the root of the build tree and never in the
// application, so a copy of the application carries none of them; the nearest
// mcp-fixtures folder above the application's folder holds them.
inline QString fixtureProgram(const QString& name) {
#ifdef _WIN32
  const QString file = name + ".exe";
#else
  const QString& file = name;
#endif
  QDir folder(QCoreApplication::applicationDirPath());
  do {
    const QString candidate = folder.filePath("mcp-fixtures/" + file);
    if (QFileInfo(candidate).isFile()) return candidate;
  } while (folder.cdUp());
  return QString();
}

}  // namespace GroundzeroAutomation
