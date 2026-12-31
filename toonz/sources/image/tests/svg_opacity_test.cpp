#include "tnzimage.h"
#include "tfilepath.h"
#include "tlevel_io.h"
#include "timage_io.h"
#include "tvectorimage.h"
#include "tstroke.h"
#include "tpalette.h"
#include "tproperty.h"
#include "tenv.h"
#include "../svg/plisvgexport.h"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QSvgRenderer>
#include <QTemporaryDir>
#include <QXmlStreamReader>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <vector>

static void require(bool ok, const char *message) {
  if (!ok) throw std::runtime_error(message);
}

static void checkPliExport(const QDir &dir) {
  const QString single = dir.filePath("bird.v2.svg");
  const TFrameId last(7, 'b');
  require(PliSvg::outputPaths(dir.filePath("bird.v2"), {last}) ==
              QStringList{single},
          "A single SVG should keep its exact name");
  const auto paths = PliSvg::outputPaths(single, {1, last});
  require(paths == QStringList{dir.filePath("bird.v2.0001.svg"),
                               dir.filePath("bird.v2.0007b.svg")},
          "SVG sequence lost a dotted name or sparse drawing ID");
  bool rejected = false;
  try {
    PliSvg::outputPaths(single, {last, TFrameId(7, 'B')});
  } catch (const TImageException &) {
    rejected = true;
  }
  require(rejected, "Duplicate SVG destinations were accepted");

  TPaletteP palette     = new TPalette;
  TVectorImageP drawing = new TVectorImage;
  drawing->setPalette(palette.getPointer());
  auto *stroke = new TStroke(std::vector<TThickPoint>{
      {-13.125, 7.625, 8}, {36.875, 7.625, 8}, {86.875, 7.625, 8}});
  stroke->setStyle(palette->addStyle(TPixel32(200, 50, 30, 255)));
  drawing->addStroke(stroke);
  const TRectD bounds    = drawing->getBBox();
  const QString viewport = QString("0 0 %1 %2")
                               .arg(QString::number(bounds.getLx(), 'g', 17),
                                    QString::number(bounds.getLy(), 'g', 17));

  for (bool outline : {false, true}) {
    const QString path = outline ? paths.back() : single;
    PliSvg::writeDrawing(TFilePath(path), last, drawing, outline);
    QFile document(path);
    require(document.open(QIODevice::ReadOnly), "Missing exported SVG");
    QXmlStreamReader xml(&document);
    require(xml.readNextStartElement() && xml.name() == QLatin1String("svg") &&
                xml.attributes().value("viewBox") == viewport,
            "SVG viewport lost its drawing bounds");
    bool hasPath = false;
    while (!xml.atEnd()) {
      if (xml.readNext() == QXmlStreamReader::StartElement &&
          xml.name() == QLatin1String("path")) {
        const QString style = xml.attributes().value("style").toString();
        hasPath |= style.contains(outline ? "fill:" : "stroke:");
      }
    }
    require(!xml.hasError() && hasPath, "Missing exported vector stroke");
  }

  // A blank drawing must replace any old artwork at the same destination.
  TVectorImageP blank = new TVectorImage;
  blank->setPalette(palette.getPointer());
  PliSvg::writeDrawing(TFilePath(single), last, blank, false);
  QFile emptySvg(single);
  require(emptySvg.open(QIODevice::ReadOnly), "Missing blank SVG");
  QXmlStreamReader xml(&emptySvg);
  require(xml.readNextStartElement() && xml.name() == QLatin1String("svg") &&
              !xml.readNextStartElement() && !xml.hasError(),
          "Blank drawing retained old artwork");

  require(dir.mkdir("blocked.svg"), "Could not create a blocked destination");
  try {
    PliSvg::writeDrawing(TFilePath(dir.filePath("blocked.svg")), last, drawing,
                         false);
  } catch (const TImageException &) {
    return;
  }
  throw std::runtime_error("SVG write failure went unreported");
}

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  try {
    QTemporaryDir dir;
    require(dir.isValid(), "temporary SVG directory");
    const QString stuff = dir.filePath("stuff");
    require(QDir().mkpath(stuff + "/profiles/layouts/rooms/Default"), "isolated settings");
    TEnv::setStuffDir(TFilePath(stuff));
    TEnv::setApplicationFullName("svg_opacity_test");
    initImageIo();
    checkPliExport(QDir(dir.path()));
    const TFilePath path(dir.filePath("drawing..svg"));
    require(path.isLevelName(), "SVG sequence pattern not recognized");
    for (int number : {1, 7}) {
      const TFilePath frame = path.withFrame(number);
      require(frame.getFrame() == TFrameId(number) &&
                  frame.getLevelName() == path.getLevelName(),
              "Numbered SVG frame lost its sequence identity");
    }
    for (const auto &mode : {L"Centerline", L"Outline"}) {
      TPropertyGroup properties;
      TEnumProperty strokeMode("Stroke Mode");
      strokeMode.addValue(L"Centerline"); strokeMode.addValue(L"Outline"); strokeMode.setValue(mode);
      TEnumProperty quality("Outline Quality"); quality.addValue(L"High");
      properties.bind(strokeMode); properties.bind(quality);
      for (double opacity : {0.0, .327, 1.0}) {
        TPaletteP palette = new TPalette;
        const int style = palette->addStyle(TPixel32(200, 50, 30, 128));
        TVectorImageP image = new TVectorImage; image->setPalette(palette.getPointer());
        auto *stroke = new TStroke(std::vector<TThickPoint>{
            {-13.125,7.625,8},{36.875,7.625,8},{86.875,7.625,8}});
        stroke->setStyle(style); stroke->setOpacity(opacity); image->addStroke(stroke);
        TFilePath written;
        {
          TLevelWriterP writer(path, &properties);
          TImageWriterP frame = writer->getFrameWriter(TFrameId(1));
          written = frame->getFilePath(); frame->save(TImageP(image));
        }
        QFile document(written.getQString());
        require(document.open(QIODevice::ReadOnly), "SVG placement metadata unavailable");
        QXmlStreamReader xml(&document);
        require(xml.readNextStartElement() && xml.name() == QLatin1String("svg"),
                "SVG root missing");
        bool xValid = false, yValid = false;
        const double levelX = xml.attributes().value("data-groundzero-level-x").toDouble(&xValid);
        const double levelY = xml.attributes().value("data-groundzero-level-y").toDouble(&yValid);
        const TRectD bounds = image->getBBox();
        require(xValid && yValid && std::abs(levelX - bounds.x0) < 1e-12 &&
                    std::abs(levelY - bounds.y1) < 1e-12,
                "SVG crop lost its precise source drawing origin");
        require(xml.readNextStartElement() && xml.name() == QLatin1String("g"),
                "SVG drawing transform missing");
        require(xml.attributes().value("transform") ==
                    QString("translate(%1,%2)").arg(QString::number(-bounds.x0, 'g', 17),
                                                   QString::number(-bounds.y0, 'g', 17)),
                "SVG crop rounded its placement transform");
        document.close();
        QSvgRenderer renderer(written.getQString());
        require(renderer.isValid(), "independent SVG reader rejected export");
        QImage pixels(320, 100, QImage::Format_ARGB32_Premultiplied); pixels.fill(Qt::transparent);
        QPainter painter(&pixels); renderer.render(&painter, QRectF(0,0,320,100)); painter.end();
        int maximum = 0;
        for (int y = 0; y < pixels.height(); ++y)
          for (int x = 0; x < pixels.width(); ++x)
            maximum = std::max(maximum, qAlpha(pixels.pixel(x,y)));
        require(std::abs(maximum - int(std::lround(128 * opacity))) <= 1,
                "SVG did not multiply palette and stroke opacity");
      }
    }
    std::cout << "Native SVG export independently rendered opacity passed\n";
  } catch (const TException &error) {
    std::wcerr << error.getMessage() << L'\n';
    return 1;
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
