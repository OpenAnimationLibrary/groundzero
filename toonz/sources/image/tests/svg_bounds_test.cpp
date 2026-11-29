// SPDX-License-Identifier: BSD-3-Clause

// The SVG reader copied element ids into 50-byte buffers with strcpy and
// scanned unit and colour tokens into 8- and 32-byte buffers without a
// width. A long id overwrote the attributes stored after it (an element's
// fill colour among them) and a long unit overran the parser's stack. Long
// tokens are now cut at their buffers.

#include "tnzimage.h"
#include "tlevel_io.h"
#include "tpalette.h"
#include "tcolorstyles.h"
#include "tenv.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

void writeFile(const QString& path, const QByteArray& text) {
  QFile file(path);
  require(file.open(QIODevice::WriteOnly) && file.write(text) == text.size(),
          "cannot write the SVG fixture");
}

// The palette the SVG level reader builds from one drawing.
TPaletteP readPalette(const QString& folder, const QByteArray& svg) {
  writeFile(QDir(folder).filePath("drawing.0001.svg"), svg);
  TLevelReaderP reader(
      TFilePath(QDir(folder).filePath("drawing..svg").toStdWString()));
  require(bool(reader), "no SVG level reader");
  const TLevelP level = reader->loadInfo();
  require(level && level->getPalette(), "the SVG level has no palette");
  return TPaletteP(level->getPalette());
}

bool hasColor(const TPalette& palette, const TPixel32& color) {
  for (int id = 0; id < palette.getStyleCount(); ++id)
    if (palette.getStyle(id)->getMainColor() == color) return true;
  return false;
}

QByteArray square(const QByteArray& attributes,
                  const QByteArray& svgAttributes) {
  return "<svg xmlns=\"http://www.w3.org/2000/svg\" " + svgAttributes +
         "><path fill=\"#ff0000\" " + attributes +
         " d=\"M0 0 L10 0 L10 10 L0 10 Z\"/></svg>";
}
}  // namespace

int main(int argc, char* argv[]) {
  QCoreApplication application(argc, argv);
  try {
    QTemporaryDir folder;
    require(folder.isValid(), "no temporary folder");
    TEnv::setApplicationFullName("svg_bounds_test");
    initImageIo();
    const QByteArray longId = "id=\"" + QByteArray(200, 'A') + "\"";
    TPaletteP palette       = readPalette(folder.path(), square(longId, ""));
    require(hasColor(*palette, TPixel32(255, 0, 0, 255)),
            "a long id changed the fill colour stored after it");
    const QByteArray longUnits = "width=\"10" + QByteArray(300, 'm') +
                                 "\" height=\"10" + QByteArray(300, 'm') + "\"";
    palette = readPalette(folder.path(), square("", longUnits));
    require(hasColor(*palette, TPixel32(255, 0, 0, 255)),
            "an SVG with long width units lost its fill");
    palette = readPalette(
        folder.path(),
        "<svg xmlns=\"http://www.w3.org/2000/svg\"><path fill=\"rgb(0" +
            QByteArray(200, ' ') +
            ",0,255)\" d=\"M0 0 L10 0 L10 10 Z\"/></svg>");
    std::cout << "svg_bounds: PASS long ids, units and colour separators stay "
                 "within their buffers"
              << std::endl;
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "svg_bounds: " << error.what() << std::endl;
    return 1;
  }
}
