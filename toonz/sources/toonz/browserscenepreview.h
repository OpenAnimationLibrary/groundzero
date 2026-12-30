#pragma once

#include "toonz/shellthumbnail.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QPointer>
#include <QProcess>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <array>
#include <functional>
#include <memory>

namespace BrowserScenePreview {

inline QImage readImage(const QString& path, unsigned side) {
  QFile file(path);
  std::array<unsigned char, ShellThumbnail::HeaderSize> header;
  unsigned width = 0, height = 0;
  if (!file.open(QIODevice::ReadOnly) ||
      file.read(reinterpret_cast<char*>(header.data()), header.size()) !=
          ShellThumbnail::HeaderSize ||
      !ShellThumbnail::dimensions(header.data(), width, height) ||
      width > side || height > side ||
      file.size() != ShellThumbnail::HeaderSize + width * height * 4)
    return {};

  QImage image(width, height, QImage::Format_ARGB32_Premultiplied);
  if (image.isNull()) return {};
  // The converter writes premultiplied BGRA from the bottom row up.
  std::array<unsigned char, ShellThumbnail::MaxSide * 4> row;
  for (int y = image.height() - 1; y >= 0; --y) {
    if (file.read(reinterpret_cast<char*>(row.data()), width * 4) != width * 4)
      return {};
    auto* target = reinterpret_cast<QRgb*>(image.scanLine(y));
    for (unsigned x = 0; x < width; ++x) {
      const auto* p = row.data() + x * 4;
      if (p[0] > p[3] || p[1] > p[3] || p[2] > p[3]) return {};
      target[x] = qRgba(p[2], p[1], p[0], p[3]);
    }
  }
  return image;
}

inline void request(QObject* context, const QString& absolutePath, int maxSide,
                    std::function<void(const QImage&)> done) {
  if (!context || !done) return;
#ifdef Q_OS_WIN
  const QString leaf = QStringLiteral("tconverter.exe");
#else
  const QString leaf = QStringLiteral("tconverter");
#endif
  const QString converter =
      QDir(QCoreApplication::applicationDirPath()).filePath(leaf);
  const QFileInfo input(absolutePath);
  auto temp = std::make_shared<QTemporaryDir>();
  if (!input.isAbsolute() ||
      (!absolutePath.endsWith(".tnz", Qt::CaseInsensitive) &&
       !absolutePath.endsWith(".tnz.bak", Qt::CaseInsensitive)) ||
      maxSide <= 0 || !temp->isValid()) {
    QTimer::singleShot(0, context, [done] { done({}); });
    return;
  }
  const unsigned side = qMin(unsigned(maxSide), ShellThumbnail::MaxSide);
  const auto output   = [temp] {
    return temp->filePath(QStringLiteral("frame.bin"));
  };
  // The popup may disappear before the renderer exits. Keep the process and
  // directory alive until it stops, without waiting in the popup destructor.
  auto* process = new QProcess(QCoreApplication::instance());
  process->setStandardInputFile(QProcess::nullDevice());
  process->setStandardOutputFile(QProcess::nullDevice());
  process->setStandardErrorFile(QProcess::nullDevice());
  QObject::connect(context, &QObject::destroyed, process, &QProcess::kill);
  auto* deadline = new QTimer(process);
  deadline->setSingleShot(true);
  QObject::connect(deadline, &QTimer::timeout, process, &QProcess::kill);
  const QPointer<QObject> popup(context);
  QObject::connect(process, &QProcess::started, process, [=] {
    if (!popup || !deadline->isActive()) process->kill();
  });
  auto finish = [=](bool success) {
    process->deleteLater();
    if (!popup) return;
    if (!success || !deadline->isActive()) {
      QTimer::singleShot(0, popup.data(), [done] { done({}); });
      return;
    }
    auto image   = std::make_shared<QImage>();
    auto* reader = QThread::create([=] { *image = readImage(output(), side); });
    QObject::connect(reader, &QThread::finished, popup.data(),
                     [image, done] { done(*image); });
    QObject::connect(reader, &QThread::finished, reader, &QObject::deleteLater);
    reader->start();
  };
  QObject::connect(process, &QProcess::errorOccurred, process,
                   [finish](QProcess::ProcessError error) {
                     if (error == QProcess::FailedToStart) finish(false);
                   });
  QObject::connect(process,
                   qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
                   process, [finish](int code, QProcess::ExitStatus status) {
                     finish(status == QProcess::NormalExit && code == 0);
                   });
  deadline->start(ShellThumbnail::TimeoutMs);
  process->start(converter, {QLatin1String(ShellThumbnail::Command),
                             absolutePath, QString::number(side), output()});
}

}  // namespace BrowserScenePreview
