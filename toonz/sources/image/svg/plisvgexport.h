// SPDX-License-Identifier: BSD-3-Clause
#pragma once

#include "tlevel_io.h"
#include "tvectorimage.h"

#include <QFileInfo>
#include <QSaveFile>
#include <QSet>
#include <QStringList>
#include <vector>

namespace PliSvg {

// Keep the chosen base name literal, including dots and trailing digits.
// Sequence numbers come from drawings in the PLI, never Xsheet row numbers.
inline QStringList outputPaths(QString base,
                               const std::vector<TFrameId> &fids) {
  if (base.isEmpty() || fids.empty())
    throw TImageException(TFilePath(base), "Missing SVG name or drawings");
  if (!base.endsWith(".svg", Qt::CaseInsensitive)) base += ".svg";
  if (QFileInfo(base).completeBaseName().isEmpty())
    throw TImageException(TFilePath(base), "Choose a name for the SVG file");
  if (fids.size() == 1) return {base};

  const QString extension = base.right(4);
  base.chop(4);
  QStringList paths;
  QSet<QString> seen;
  for (const TFrameId &fid : fids) {
    const QString suffix = fid.getLetter();
    if (fid.getNumber() < 0 || suffix.contains('/') || suffix.contains('\\') ||
        suffix.contains(':') || suffix.contains(QChar::Null))
      throw TImageException(TFilePath(base), "Invalid SVG drawing number");
    const QString path =
        base + "." + QString::fromStdString(fid.expand()) + extension;
    const QString key = path.toCaseFolded();
    if (seen.contains(key))
      throw TImageException(TFilePath(path),
                            "Two drawings have the same SVG file name");
    seen.insert(key);
    paths.append(path);
  }
  return paths;
}

inline void writeDrawing(const TFilePath &path, const TFrameId &fid,
                         TVectorImageP drawing, bool outline, int qualityIndex = 0) {
  if (!drawing) throw TImageException(path, "Cannot read the vector drawing");

  // The native SVG writer skips empty images. Keep intentional blanks in
  // sequences, including when replacing a formerly nonempty drawing.
  if (!drawing->getStrokeCount()) {
    QSaveFile file(path.getQString());
    const QByteArray blank =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"1\" height=\"1\" "
        "viewBox=\"0 0 1 1\"/>\n";
    if (!file.open(QIODevice::WriteOnly) || file.write(blank) != blank.size() ||
        !file.commit())
      throw TImageException(path, file.errorString().toStdString());
    return;
  }

  if (!drawing->getPalette())
    throw TImageException(path, "The vector drawing has no palette");
  TLevelWriterP writer(path);
  auto *props = writer->getProperties();
  auto *mode =
      props ? dynamic_cast<TEnumProperty *>(props->getProperty("Stroke Mode"))
            : nullptr;
  if (!mode) throw TImageException(path, "The SVG writer is unavailable");
  mode->setValue(outline ? L"Outline" : L"Centerline");
  if (outline) {
    auto *quality = dynamic_cast<TEnumProperty *>(props->getProperty("Outline Quality"));
    if (!quality) throw TImageException(path, "Missing SVG outline quality");
    quality->setValue(qualityIndex == 2 ? L"Low" :
                      qualityIndex == 1 ? L"Medium" : L"High");
  }
  TImageWriterP frame = writer->getFrameWriter(fid);
  // A single drawing uses the exact filename confirmed in the save dialog.
  frame->setFilePath(path);
  frame->save(TImageP(drawing));
}

}  // namespace PliSvg
