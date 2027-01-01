#pragma once

#include "toonz/lut3d.h"

#include <QDateTime>
#include <QFileInfo>
#include <QImage>
#include <QObject>
#include <QStringList>
#include <QVector>
#include <QThread>

namespace LutComparison {

constexpr int DefaultCount = 4;
constexpr int MaxCount     = 6;

struct Result {
  QString path;
  QImage image;
  QString error;
  qint64 size = 0;
  QDateTime modified;

  bool unchanged() const {
    const QFileInfo file(path);
    return file.isFile() && file.isReadable() && file.size() == size &&
           file.lastModified() == modified;
  }
};

// Match the Bake FX's nonlinear, straight RGB sampling and SDR clipping.
// Each result owns its pixels. No candidate writes to the captured frame.
inline QImage grade(const QImage &source, const Lut3D &lut,
                    double intensity = 1.0) {
  QImage result = source.copy();
  for (int y = 0; y < result.height(); ++y) {
    auto *row = reinterpret_cast<QRgb *>(result.scanLine(y));
    for (int x = 0; x < result.width(); ++x) {
      const QRgb pixel = row[x];
      const int a      = qAlpha(pixel);
      if (!a) {
        row[x] = 0;
        continue;
      }
      float r = float(qRed(pixel)) / a;
      float g = float(qGreen(pixel)) / a;
      float b = float(qBlue(pixel)) / a;
      lut.convert(r, g, b);
      const auto channel = [a](float v) {
        return int(qBound(0.0f, v, 1.0f) * a + 0.5f);
      };
      const auto blend = [intensity](int from, int to) {
        return qRound(from + (to - from) * intensity);
      };
      row[x] = qRgba(blend(qRed(pixel), channel(r)),
                     blend(qGreen(pixel), channel(g)),
                     blend(qBlue(pixel), channel(b)), a);
    }
  }
  return result;
}

// Parse only visible slots, one table at a time, on the thumbnail worker.
inline QVector<Result> compare(const QImage &source, const QStringList &paths,
                               double intensity = 1.0) {
  QVector<Result> results;
  for (const auto &path : paths) {
    if (results.size() >= MaxCount ||
        QThread::currentThread()->isInterruptionRequested())
      break;
    Result result;
    result.path = path;
    const QFileInfo file(path);
    result.size     = file.size();
    result.modified = file.lastModified();
    Lut3D lut;
    if (!file.isFile() || result.size > 128 * 1024 * 1024)
      result.error = QObject::tr("Missing file or larger than 128 MiB.");
    else if (lut.load(path, &result.error)) {
      if (result.unchanged())
        result.image = grade(source, lut, intensity);
      else
        result.error = QObject::tr("File changed. Refresh to reload.");
    }
    results.push_back(result);
  }
  return results;
}

}  // namespace LutComparison
