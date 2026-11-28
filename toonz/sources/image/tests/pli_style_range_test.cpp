// SPDX-License-Identifier: BSD-3-Clause

// A style parameter must stay inside the range its class declares, through
// the class's own default (the Normal stroke style's Light Y Pos default of
// 200 lay outside a range of -100 to 100) and through a PLI save and load (a
// PLI keeps a parameter in 16.16 fixed point and cuts the fraction, so a
// value at a range minimum such as 0.1 was read back 1/65536 below it).
// BUGS M45.

#include "tcolorstyles.h"
#include "tenv.h"
#include "texception.h"
#include "tlevel_io.h"
#include "tnzimage.h"
#include "tpalette.h"
#include "tstroke.h"
#include "tthread.h"
#include "tvectorimage.h"

#include <QCoreApplication>
#include <QDir>
#include <QTemporaryDir>

#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

DV_IMPORT_API void initColorFx();

namespace {

const int NormalStyleTag = 120;
const int ParamCount     = 5;

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

double valueOf(const TColorStyle& style, int index) {
  return style.getParamValue(TColorStyle::double_tag(), index);
}

void requireInsideTheRange(const TColorStyle& style, const std::string& when) {
  for (int i = 0; i < ParamCount; ++i) {
    double min = 0, max = 0;
    style.getParamRange(i, min, max);
    const double value = valueOf(style, i);
    require(min <= value && value <= max,
            when + ": parameter " + std::to_string(i) + " is " +
                std::to_string(value) + ", outside " + std::to_string(min) +
                " to " + std::to_string(max));
  }
}

void checkTheDefaultsAreInsideTheRanges() {
  std::unique_ptr<TColorStyle> style(TColorStyle::create(NormalStyleTag));
  require(bool(style) && style->getParamCount() == ParamCount,
          "the Normal stroke style is not registered");
  requireInsideTheRange(*style, "the default Normal style");
  std::cout << "  the Normal stroke style's defaults are inside its ranges"
            << std::endl;
}

void checkLimitsStayInsideTheRangesThroughAPliSave(const QString& directory) {
  TPaletteP palette  = new TPalette;
  TColorStyle* style = TColorStyle::create(NormalStyleTag);
  // Every parameter at its minimum, which 1/65536 does not divide for 0.1
  for (int i = 0; i < ParamCount; ++i) {
    double min = 0, max = 0;
    style->getParamRange(i, min, max);
    style->setParamValue(i, min);
  }
  TPalette::Page* page = palette->getPage(0);
  const int styleId    = page->getStyleId(page->addStyle(style));

  TVectorImageP image = new TVectorImage;
  image->setPalette(palette.getPointer());
  TStroke* stroke =
      new TStroke(std::vector<TThickPoint>{{0, 0, 2}, {5, 10, 2}, {10, 0, 2}});
  stroke->setStyle(styleId);
  image->addStroke(stroke);

  const QString path = QDir(directory).filePath("range.pli");
  {
    TLevelWriterP writer{TFilePath(path.toStdWString())};
    writer->getFrameWriter(TFrameId(1))->save(TImageP(image));
  }
  TLevelReaderP reader{TFilePath(path.toStdWString())};
  // The palette of a PLI belongs to its level; a frame read alone carries none.
  const TLevelP level = reader->loadInfo();
  TVectorImageP loaded = reader->getFrameReader(TFrameId(1))->load();
  require(loaded && level && level->getPalette(), "the drawing did not reopen");
  const TColorStyle* back = level->getPalette()->getStyle(styleId);
  require(back && back->getTagId() == NormalStyleTag,
          "the Normal style did not reopen");
  requireInsideTheRange(*back, "after a PLI save of the minimums");
  require(valueOf(*back, 2) == 0.1, "Shininess at its minimum reopened as " +
                                        std::to_string(valueOf(*back, 2)));
  std::cout << "  parameters at their range minimums reopen inside the range"
            << std::endl;
}

}  // namespace

int main(int argc, char* argv[]) {
  QCoreApplication application(argc, argv);
  try {
    QTemporaryDir directory;
    require(directory.isValid(), "no temporary directory");
    const QString stuff = QDir(directory.path()).filePath("stuff");
    require(QDir().mkpath(stuff + "/profiles/layouts/rooms/Default"),
            "no stuff folder");
    TEnv::setStuffDir(TFilePath(stuff.toStdWString()));
    TEnv::setApplicationFullName("pli_style_range_test");
    TThread::init();
    initImageIo();
    initColorFx();
    checkTheDefaultsAreInsideTheRanges();
    checkLimitsStayInsideTheRangesThroughAPliSave(directory.path());
  } catch (const TException& error) {
    std::cerr << QString::fromStdWString(error.getMessage()).toStdString()
              << std::endl;
    return 1;
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << std::endl;
    return 1;
  }
  std::cout << "pli_style_range: PASS" << std::endl;
  return 0;
}
