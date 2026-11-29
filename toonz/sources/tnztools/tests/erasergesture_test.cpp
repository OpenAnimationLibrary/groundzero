// The Normal mode of the Toonz raster Eraser and of the raster Eraser keeps
// the engine and the options it took at the press until the release (the
// undo of the raster Eraser replays them, W8-17), and an
// event that arrives without its press does nothing. Before, the engine was
// chosen again at every event from the options as they were then, so a stroke
// started hard and released with the options now soft indexed an empty point
// list and called a null brush (E32), and a release without a press
// dereferenced a work raster that was never made (E33).

#include <tools/fullcoloreraserbuilder.h>
#include <tools/toolutils.h>
#include <tools/toonzrastereraserbuilder.h>
#include <tools/vectoreraserbuilder.h>

#include "toonz/ttileset.h"
#include "tpalette.h"
#include "tstroke.h"
#include "tvectorimage.h"

#include <QGuiApplication>

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void require(bool condition, const std::string &message) {
  if (!condition) throw std::runtime_error(message);
}

const int kSize = 64;

ToonzRasterEraser::Settings toonzSettings(double hardness) {
  ToonzRasterEraser::Settings settings;
  settings.size     = 8;
  settings.hardness = hardness;
  settings.target   = ToonzRasterEraser::LinesAndAreas;
  settings.brushPad = ToolUtils::getBrushPad(settings.size, hardness * 0.01);
  return settings;
}

// What the tool does with a gesture it has finished: the tiles go to the undo.
void discard(ToonzRasterEraser::Gesture &gesture) {
  gesture.closeTiles();
  delete gesture.tiles();
}

void hardGestureKeepsItsEngineAndOptions() {
  const TRasterCM32P raster(kSize, kSize);
  ToonzRasterEraser::Gesture gesture;
  gesture.start(raster, TPointD(0, 0), toonzSettings(100));
  require(gesture.hardActive() && !gesture.softActive(),
          "Hardness 100 did not start the hard engine");
  require(gesture.settings().hardness == 100,
          "the gesture does not keep the options of its press");

  TRectD changed;
  require(gesture.drag(raster, TPointD(10, 0), changed),
          "the hard engine did not take a drag");
  require(!gesture.releaseSoft(raster, TPointD(20, 0), changed),
          "a hard gesture was released through the soft engine");

  ColorType colorType;
  bool selective;
  const std::vector<TThickPoint> points =
      gesture.finishHard(colorType, selective);
  require(!points.empty(), "the hard engine returned no stroke points");
  require(!gesture.hardActive(), "finishing left the hard engine active");
  discard(gesture);
}

void softGestureKeepsItsEngineAndOptions() {
  const TRasterCM32P raster(kSize, kSize);
  ToonzRasterEraser::Gesture gesture;
  gesture.start(raster, TPointD(0, 0), toonzSettings(40));
  require(gesture.softActive() && !gesture.hardActive(),
          "Hardness 40 did not start the soft engine");
  require(gesture.settings().hardness == 40,
          "the gesture does not keep the options of its press");

  TRectD changed;
  require(gesture.drag(raster, TPointD(12, 0), changed),
          "the soft engine did not take a drag");
  require(gesture.releaseSoft(raster, TPointD(24, 0), changed),
          "the soft engine did not take its release");
  const std::vector<TThickPoint> points = gesture.finishSoft();
  require(points.size() >= 3, "the soft engine returned no stroke points");
  require(!gesture.softActive(), "finishing left the soft engine active");
  discard(gesture);
}

void eventsWithoutAPressDoNothing() {
  const TRasterCM32P raster(kSize, kSize);
  ToonzRasterEraser::Gesture gesture;
  TRectD changed;
  require(!gesture.hardActive() && !gesture.softActive() &&
              !gesture.savingTiles() && gesture.tiles() == nullptr,
          "a gesture that never started reports an engine or tiles");
  require(!gesture.drag(raster, TPointD(4, 4), changed),
          "a drag without a press was taken");
  require(!gesture.releaseSoft(raster, TPointD(8, 4), changed),
          "a release without a press was taken");
  ColorType colorType;
  bool selective;
  require(gesture.finishHard(colorType, selective).empty(),
          "finishing the hard engine without a press returned points");
  require(gesture.finishSoft().empty(),
          "finishing the soft engine without a press returned points");
}

void aNewPressDropsAnAbandonedGesture() {
  const TRasterCM32P raster(kSize, kSize);
  ToonzRasterEraser::Gesture gesture;
  gesture.start(raster, TPointD(0, 0), toonzSettings(100));
  require(gesture.hardActive(), "the first press did not start the hard engine");
  gesture.start(raster, TPointD(5, 5), toonzSettings(40));
  require(gesture.softActive() && !gesture.hardActive(),
          "a stale hard engine survived the next press");
  require(gesture.settings().hardness == 40,
          "the next press kept the options of the abandoned gesture");
  gesture.finishSoft();
  discard(gesture);
}

FullColorEraser::Settings fullColorSettings(int size = 8,
                                            double opacity = 100) {
  FullColorEraser::Settings settings;
  settings.size     = size;
  settings.hardness = 100;
  settings.opacity  = opacity;
  settings.brushPad = ToolUtils::getBrushPad(settings.size, 1.0);
  return settings;
}

void fullColorEventsWithoutAPressDoNothing() {
  const TRaster32P raster(kSize, kSize);
  FullColorEraser::Gesture gesture;
  TRectD changed;
  require(!gesture.active() && gesture.tiles() == nullptr,
          "a gesture that never started reports itself active");
  require(!gesture.drag(raster, TPointD(4, 4), changed),
          "a drag without a press was taken");
  require(!gesture.release(raster, TPointD(8, 4), changed),
          "a release without a press was taken");
  require(gesture.finish().empty(),
          "finishing without a press returned points");
}

void fullColorGestureEndsOnce() {
  const TRaster32P raster(kSize, kSize);
  FullColorEraser::Gesture gesture;
  TRectD changed;
  const FullColorEraser::Settings settings = fullColorSettings();
  gesture.start(raster, TPointD(0, 0), settings);
  require(gesture.active(), "the press did not start the gesture");
  require(gesture.drag(raster, TPointD(12, 0), changed),
          "the gesture did not take a drag");
  require(gesture.release(raster, TPointD(24, 0), changed),
          "the gesture did not take its release");
  require(gesture.finish().size() >= 3, "the gesture returned no stroke points");
  require(!gesture.active(), "finishing left the gesture active");
  require(gesture.tiles() != nullptr, "the gesture lost the tiles it saved");
  delete gesture.tiles();
  require(gesture.finish().empty(), "a second finish returned points");
}

void fullColorPressDropsAnAbandonedGesture() {
  const TRaster32P raster(kSize, kSize);
  FullColorEraser::Gesture gesture;
  const FullColorEraser::Settings settings = fullColorSettings();
  gesture.start(raster, TPointD(0, 0), settings);
  gesture.start(raster, TPointD(6, 6), settings);
  require(gesture.active(), "the second press did not start a gesture");
  require(gesture.finish().size() == 1,
          "the second press kept points of the abandoned gesture");
  delete gesture.tiles();
}

// The size of the invalidated rectangle of the first drag of a gesture pressed
// with \b settings.
double firstDragHeight(const FullColorEraser::Settings &settings) {
  const TRaster32P raster(kSize, kSize);
  FullColorEraser::Gesture gesture;
  TRectD changed;
  gesture.start(raster, TPointD(0, 0), settings);
  require(gesture.drag(raster, TPointD(12, 0), changed),
          "the gesture did not take a drag");
  gesture.finish();
  delete gesture.tiles();
  return changed.getLy();
}

void fullColorGestureKeepsTheOptionsOfItsPress() {
  const TRaster32P raster(kSize, kSize);
  FullColorEraser::Gesture gesture;
  gesture.start(raster, TPointD(0, 0), fullColorSettings(8, 40));
  require(gesture.settings().size == 8 && gesture.settings().hardness == 100 &&
              gesture.settings().opacity == 40,
          "the gesture does not keep the options of its press");
  gesture.finish();
  delete gesture.tiles();

  // The pieces after the press are as wide as the press's Size said: a
  // gesture takes no options from its events.
  require(firstDragHeight(fullColorSettings(20)) >
              firstDragHeight(fullColorSettings(4)),
          "the pieces of a gesture do not follow the Size of its press");

  // A press that follows an abandoned gesture replaces its options.
  gesture.start(raster, TPointD(0, 0), fullColorSettings(8, 40));
  gesture.start(raster, TPointD(2, 2), fullColorSettings(12, 70));
  require(gesture.settings().size == 12 && gesture.settings().opacity == 70,
          "the next press kept the options of the abandoned gesture");
  gesture.finish();
  delete gesture.tiles();
}

// The strokes an erase replaced and the pieces it left, as the tool keeps
// them for its undo.
class Recorder final : public VectorEraser::Record {
public:
  std::vector<int> removed, left;
  void oldStroke(int index, VIStroke *) override { removed.push_back(index); }
  void newStroke(int index, VIStroke *) override { left.push_back(index); }
};

// The vector Eraser cuts a stroke with TVectorImage::splitStroke, which read
// the slot removeStroke had freed (W8-46) and ended the process. A disc over
// the middle of an open stroke leaves its two ends, a disc over the side of
// a closed one leaves one open stroke around the rest.
void vectorEraserCutsAStroke() {
  // The eraser looks at the bounding box of the drawing, which needs a palette
  const TPaletteP palette = new TPalette;
  TVectorImageP image     = new TVectorImage;
  image->setPalette(palette.getPointer());
  auto *line = new TStroke(
      std::vector<TThickPoint>{{-50, 0, 1}, {0, 0, 1}, {50, 0, 1}});
  line->setStyle(1);
  image->addStroke(line);
  VectorEraser::Gesture gesture;
  Recorder record;
  QString problem;
  gesture.start(image, TPointD(0, 0), 1);
  require(gesture.erase(image, TPointD(0, 0), 10, 1, {}, record, problem) ==
              VectorEraser::Gesture::Erased,
          "the eraser did not apply its first sample: " +
              problem.toStdString());
  gesture.finish(image, record);
  require(image->getStrokeCount() == 2,
          "a disc over the middle of a stroke did not leave two pieces");
  for (UINT index = 0; index < 2; ++index)
    require(std::abs(image->getStroke(index)->getLength() - 40) < 0.5,
            "a piece the eraser left has the wrong length");
  require(record.removed == std::vector<int>{0} &&
              record.left == std::vector<int>{0, 1},
          "the eraser did not report the stroke it replaced and its pieces");

  TVectorImageP loop = new TVectorImage;
  loop->setPalette(palette.getPointer());
  auto *square = new TStroke(std::vector<TThickPoint>{
      {-50, -50, 1}, {0, -50, 1}, {50, -50, 1}, {50, 0, 1}, {50, 50, 1},
      {0, 50, 1}, {-50, 50, 1}, {-50, 0, 1}, {-50, -50, 1}});
  square->setSelfLoop(true);
  square->setStyle(1);
  loop->addStroke(square);
  VectorEraser::Gesture second;
  Recorder again;
  second.start(loop, TPointD(0, 50), 1);
  require(second.erase(loop, TPointD(0, 50), 10, 1, {}, again, problem) ==
              VectorEraser::Gesture::Erased,
          "the eraser did not apply a sample on a closed stroke: " +
              problem.toStdString());
  second.finish(loop, again);
  require(loop->getStrokeCount() == 1 && !loop->getStroke(0)->isSelfLoop(),
          "a disc over the side of a closed stroke did not open it");
  require(std::abs(loop->getStroke(0)->getLength() - 380) < 1,
          "the open stroke around the rest of a closed one has the wrong length");
}

}  // namespace

int main(int argc, char **argv) {
  QGuiApplication app(argc, argv);
  try {
    hardGestureKeepsItsEngineAndOptions();
    softGestureKeepsItsEngineAndOptions();
    eventsWithoutAPressDoNothing();
    aNewPressDropsAnAbandonedGesture();
    fullColorEventsWithoutAPressDoNothing();
    fullColorGestureEndsOnce();
    fullColorPressDropsAnAbandonedGesture();
    fullColorGestureKeepsTheOptionsOfItsPress();
    vectorEraserCutsAStroke();
  } catch (const std::exception &failure) {
    std::cerr << "FAIL: " << failure.what() << std::endl;
    return 1;
  }
  std::cout << "erasergesture: PASS" << std::endl;
  return 0;
}
