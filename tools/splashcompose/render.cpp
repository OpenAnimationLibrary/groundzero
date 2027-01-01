#include "splashimage.h"
#include <QGuiApplication>
#include <QSaveFile>
#include <cstdio>

int main(int argc, char **argv) {
  QGuiApplication app(argc, argv);
  const QStringList args = app.arguments();
  if (args.size() != 4 || !args[3].endsWith(".png", Qt::CaseInsensitive)) {
    std::fprintf(stderr, "Usage: splashcompose template.svg art.png output.png\n");
    return 2;
  }
  if (QFileInfo::exists(args[3])) {
    std::fprintf(stderr, "Choose a new output filename.\n");
    return 1;
  }
  if (SplashImage::pngData(args[2]).isEmpty()) {
    std::fprintf(stderr, "Unable to read PNG artwork.\n");
    return 1;
  }
  const QPixmap image = SplashImage::render(args[1], {args[2]}, QSize(610, 344), true);
  QSaveFile output(args[3]);
  if (image.isNull() || !output.open(QIODevice::WriteOnly) ||
      !image.save(&output, "PNG") || !output.commit()) {
    std::fprintf(stderr, "Cannot render template or save output.\n");
    return 1;
  }
  return 0;
}
