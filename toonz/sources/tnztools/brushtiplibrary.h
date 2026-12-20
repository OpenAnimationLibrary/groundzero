#pragma once

#include "toonz/toonzfolders.h"
#include "tproperty.h"
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <algorithm>

namespace BrushTipLibrary {
inline QString folderPath() {
  return ToonzFolder::getLibraryFolder().getQString() + "/brushtips";
}

// Both raster tools share the file list format but keep separate selections.
inline bool refresh(TEnumProperty &tip, bool &loaded, QStringList &cached,
                    const std::string &saved) {
  const int c_maxTips = 2000;
  QString folder = folderPath();
  QStringList files;
  QDirIterator it(folder, QStringList() << "*.png", QDir::Files,
                  QDirIterator::Subdirectories);
  while (it.hasNext() && files.size() < c_maxTips) {
    it.next();
    files << QDir(folder).relativeFilePath(it.filePath());
  }
  files.sort(Qt::CaseInsensitive);
  if (loaded && files.size() == cached.size() &&
      std::equal(files.begin(), files.end(), cached.begin()))
    return false;
  std::wstring current = loaded ? tip.getValue()
                                : QString::fromStdString(saved).toStdWString();
  loaded = true;
  cached = files;
  tip.deleteAllValues();
  tip.addValue(L"<round>");
  tip.setItemUIName(L"<round>", QCoreApplication::translate("FullColorBrushTool", "Round"));
  for (const QString &file : files) {
    QString name = file;
    if (name.endsWith(".png", Qt::CaseInsensitive)) name.chop(4);
    tip.addValueWithUIName(file.toStdWString(), name);
  }
  if (!tip.isValue(current)) current = L"<round>";
  tip.setValue(current);
  return true;
}
}  // namespace BrushTipLibrary
