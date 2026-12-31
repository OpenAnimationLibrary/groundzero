// SPDX-License-Identifier: BSD-3-Clause
#include "splashimage.h"
#include "splashsettings.h"

#include <QApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QImageReader>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QSaveFile>
#include <QScreen>
#include <QSvgRenderer>

namespace SplashImage {
namespace {

const QString builtIn = QStringLiteral(":/Resources/splash.svg");

QPixmap artwork(const QString &path, qreal ratio) {
  const QFileInfo info(path);
  if (path.isEmpty() || !info.isFile() || info.size() > 64 * 1024 * 1024)
    return {};

  const QSize size = QSize(610, 344) * ratio;
  QPixmap pixmap(size);
  pixmap.fill(QColor(32, 34, 38));
  {
    QPainter painter(&pixmap);
    const QString ext = info.suffix().toLower();
    if (ext == "svg") {
      QSvgRenderer svg(path);
      if (!svg.isValid() || svg.defaultSize().isEmpty()) return {};
      QRect bounds(QPoint(),
                   svg.defaultSize().scaled(size, Qt::KeepAspectRatio));
      bounds.moveCenter(pixmap.rect().center());
      svg.render(&painter, bounds);
    } else {
      if (ext != "png" && ext != "jpg" && ext != "jpeg" && ext != "bmp")
        return {};
      QImageReader reader(path);
      reader.setAutoTransform(true);
      // Limit work on the startup path, including Qt 5 decoders that allocate
      // the original raster even when a smaller image was requested.
      const QSize original = reader.size();
      if (original.isEmpty() ||
          qint64(original.width()) * original.height() > 64000000)
        return {};
      if (original.width() > size.width() || original.height() > size.height())
        reader.setScaledSize(original.scaled(size, Qt::KeepAspectRatio));
      const QImage image = reader.read();
      if (image.isNull()) return {};
      QRect bounds(QPoint(), image.size().scaled(size, Qt::KeepAspectRatio));
      bounds.moveCenter(pixmap.rect().center());
      painter.setRenderHint(QPainter::SmoothPixmapTransform);
      painter.drawImage(bounds, image);
    }
  }
  pixmap.setDevicePixelRatio(ratio);
  return pixmap;
}

QPixmap resolve(const QString &path, qreal ratio, bool &missing) {
  if (!path.isEmpty()) {
    const QPixmap image = artwork(path, ratio);
    if (!image.isNull()) return image;
    missing = true;
  }
  return artwork(builtIn, ratio);
}

}  // namespace

QPixmap current() {
  const auto screen = QGuiApplication::primaryScreen();
  bool missing      = false;
  return resolve(SplashSettings::path(),
                 screen ? screen->devicePixelRatio() : 1, missing);
}

void Screen::drawContents(QPainter *painter) {
  // Keep loading messages readable over light artwork and clear of credits.
  const QString text =
      fontMetrics().elidedText(message(), Qt::ElideMiddle, width() - 40);
  if (text.isEmpty()) return;
  QRect box = fontMetrics().boundingRect(text).adjusted(-10, -4, 10, 4);
  box.moveCenter(QPoint(width() / 2, height() * 77 / 100));
  painter->fillRect(box, QColor(0, 0, 0, 165));
  painter->setPen(Qt::white);
  painter->drawText(box, Qt::AlignCenter, text);
}

QHBoxLayout *controls(QLabel *preview) {
  auto *row  = new QHBoxLayout;
  auto *path = new QLineEdit;
  path->setReadOnly(true);
  auto *label = new QLabel(QObject::tr("Splash image"));
  label->setBuddy(path);
  auto *browse = new QPushButton(QObject::tr("Browse..."));
  auto *reset  = new QPushButton(QObject::tr("Restore Default"));
  row->addWidget(label);
  row->addWidget(path, 1);
  row->addWidget(browse);
  row->addWidget(reset);

  const auto refresh = [=] {
    const QString file = SplashSettings::path();
    bool missing       = false;
    preview->setPixmap(resolve(file, preview->devicePixelRatioF(), missing));
    path->setEnabled(!file.isEmpty());
    reset->setEnabled(!file.isEmpty());
    path->setText(file.isEmpty() ? QObject::tr("Built-in splash")
                                 : QDir::toNativeSeparators(file));
    path->setToolTip(path->text());
    if (missing)
      path->setText(QObject::tr("Image unavailable. Using default."));
    path->setCursorPosition(0);
  };
  const auto apply = [=](const QString &file) {
    if (!SplashSettings::setPath(file)) {
      QMessageBox::warning(preview, QObject::tr("Splash Image"),
                           QObject::tr("Could not save the splash setting."));
      return;
    }
    refresh();
  };
  QObject::connect(browse, &QPushButton::clicked, preview, [=] {
    const QString file = QFileDialog::getOpenFileName(
        preview, QObject::tr("Choose Splash Image"), SplashSettings::path(),
        QObject::tr("Images (*.png *.jpg *.jpeg *.bmp *.svg)"));
    if (file.isEmpty()) return;
    if (artwork(file, preview->devicePixelRatioF()).isNull()) {
      QMessageBox::warning(
          preview, QObject::tr("Splash Image"),
          QObject::tr("Cannot load this image. Choose a valid PNG, JPEG, BMP "
                      "or SVG up to 64 MiB and 64 megapixels."));
      return;
    }
    apply(file);
  });
  QObject::connect(reset, &QPushButton::clicked, preview,
                   [=] { apply(QString()); });
  refresh();
  return row;
}

bool storeFrame(const QImage &frame) {
  if (frame.isNull()) return false;
  const QString file = SplashSettings::generatedFile();
  if (file.isEmpty() || QFileInfo(file).isSymLink() ||
      !QDir().mkpath(QFileInfo(file).absolutePath()))
    return false;

  // Never write through the selected path. Replace only our managed snapshot.
  QSaveFile output(file);
  if (!output.open(QIODevice::WriteOnly) || !frame.save(&output, "PNG") ||
      !output.commit())
    return false;
  return SplashSettings::path() == file || SplashSettings::setPath(file);
}

}  // namespace SplashImage
