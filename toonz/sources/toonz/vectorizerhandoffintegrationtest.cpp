#include "vectorizerhandoffintegrationtest.h"

#include "flipbook.h"
#include "nativeuiintegrationtest.h"
#include "pane.h"
#include "scriptconsolepanel.h"
#include "tapp.h"
#include "vectorizerpopup.h"
#include "vectorizerswatch.h"

#include "tpalette.h"
#include "trasterimage.h"
#include "tstroke.h"
#include "ttoonzimage.h"
#include "tvectorimage.h"
#include "toonz/imagemanager.h"
#include "toonz/scriptengine.h"
#include "toonz/tcenterlinevectorizer.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/tframehandle.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/txshcell.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshlevelhandle.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/vectorizerparameters.h"
#include "toonzqt/scriptconsole.h"

#include <QApplication>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEvent>
#include <QEventLoop>
#include <QObject>
#include <QString>
#include <QThread>

#include <atomic>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {
// A black vertical line on white paper, 6 pixels wide. The frame has it at the
// left; the editor's edit in each case moves it to the right, so that a
// vectorization of the frame as it was has its drawing left of the centre and a
// vectorization of the frame as it became has it right of it.
constexpr int canvasSize = 96;
constexpr double dpi = 96.0;
constexpr int lineWidth = 6;
constexpr int lineTop = 16;
constexpr int lineBottom = 80;
constexpr int leftLine = 16;
constexpr int rightLine = 72;

// A thread that is not served by the GUI thread cannot write the level; the
// check that the level is still empty waits this long, in which the worker has
// vectorized its small frame many times over.
constexpr int settleMs = 500;
constexpr int timeoutMs = 60000;

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

void resetScene() {
  QString error;
  if (!resetNativeUiIntegrationScene(&error))
    throw std::runtime_error(error.toStdString());
}

// Serves the GUI thread's events, as the loop of the popup that waits for the
// vectorization does, until the condition holds. The condition is checked after
// every pass over the events, so that a check that follows a particular event
// is not preceded by the events that the thread queues after it.
void pumpUntil(const std::function<bool()>& condition, const char* message) {
  QElapsedTimer timer;
  timer.start();
  while (!condition()) {
    require(timer.elapsed() < timeoutMs, message);
    QCoreApplication::processEvents(QEventLoop::AllEvents);
    QThread::msleep(1);
  }
}

// Lets a thread that a failed check left blocked on the GUI thread finish, so
// that the thread object is not destroyed while it runs.
class ThreadGuard final {
  Vectorizer& m_vectorizer;

 public:
  explicit ThreadGuard(Vectorizer& vectorizer) : m_vectorizer(vectorizer) {}
  ~ThreadGuard() {
    m_vectorizer.cancel();
    QElapsedTimer timer;
    timer.start();
    while (m_vectorizer.isRunning() && timer.elapsed() < timeoutMs)
      QCoreApplication::processEvents(QEventLoop::AllEvents);
    m_vectorizer.wait(timeoutMs);
  }
};

struct Fixture {
  TXshSimpleLevel* m_level;
  TFrameId m_fid;
};

std::vector<TPixel32> styleColors(const TPalette* palette) {
  std::vector<TPixel32> colors;
  for (int s = 0; s < palette->getStyleCount(); ++s)
    colors.push_back(palette->getStyle(s)->getMainColor());
  return colors;
}

bool isLineColumn(int x, int lineX) {
  return x >= lineX && x < lineX + lineWidth;
}

// Paints the frame as the editor's tools do: on the image the level holds, on
// the GUI thread. The frame is the line at lineX alone.
void paintLine(const TImageP& image, int levelType, int lineX) {
  if (levelType == TZP_XSHLEVEL) {
    TToonzImageP indexed = image;
    require(bool(indexed), "the Toonz raster fixture lost its indexed image");
    TRasterCM32P raster = indexed->getRaster();
    raster->fill(TPixelCM32());
    for (int y = lineTop; y < lineBottom; ++y)
      for (int x = lineX; x < lineX + lineWidth; ++x)
        raster->pixels(y)[x] = TPixelCM32(1, 0, 0);
    return;
  }
  TRasterImageP fullColor = image;
  require(bool(fullColor), "the raster fixture lost its image");
  TRaster32P raster = fullColor->getRaster();
  raster->fill(TPixel32::White);
  for (int y = lineTop; y < lineBottom; ++y)
    for (int x = lineX; x < lineX + lineWidth; ++x)
      raster->pixels(y)[x] = TPixel32::Black;
}

bool hasLineAt(const TImageP& image, int levelType, int lineX) {
  const int y = (lineTop + lineBottom) / 2;
  bool onLine = false;
  bool offLine = false;
  for (int x = 0; x < canvasSize; ++x) {
    bool ink = false;
    if (levelType == TZP_XSHLEVEL) {
      TToonzImageP indexed = image;
      ink = indexed->getRaster()->pixels(y)[x] == TPixelCM32(1, 0, 0);
    } else {
      TRasterImageP fullColor = image;
      TRaster32P raster = fullColor->getRaster();
      ink = raster->pixels(y)[x] == TPixel32::Black;
    }
    (isLineColumn(x, lineX) ? onLine : offLine) |= ink;
  }
  return onLine && !offLine;
}

// A level with the frame, exposed in the first cell and made current, as the
// swatch of the popup reads it.
Fixture makeFixture(int levelType) {
  auto* app = TApp::instance();
  TPaletteP palette = new TPalette;
  palette->setStyle(1, TPixel32::Black);
  auto* level = app->getCurrentScene()
                    ->getScene()
                    ->createNewLevel(levelType, L"VectorizerHandoffFixture",
                                     TDimension(canvasSize, canvasSize), dpi)
                    ->getSimpleLevel();
  require(level, "the vectorizer fixture level was not created");
  level->setPalette(palette.getPointer());
  TImageP image;
  if (levelType == TZP_XSHLEVEL) {
    TRasterCM32P raster(canvasSize, canvasSize);
    TToonzImageP drawing(raster, raster->getBounds());
    drawing->setDpi(dpi, dpi);
    image = drawing;
  } else {
    TRaster32P raster(canvasSize, canvasSize);
    TRasterImageP drawing(raster);
    drawing->setDpi(dpi, dpi);
    image = drawing;
  }
  paintLine(image, levelType, leftLine);
  image->setPalette(palette.getPointer());
  const TFrameId fid(1);
  level->setFrame(fid, image);
  app->getCurrentXsheet()->getXsheet()->setCell(0, 0, TXshCell(level, fid));
  app->getCurrentXsheet()->notifyXsheetChanged();
  app->getCurrentFrame()->setFrame(0);
  app->getCurrentColumn()->setColumnIndex(0);
  app->getCurrentLevel()->setLevel(level);
  return {level, fid};
}

// The editor's edit: the line moves to the right on the level's own image.
void editLevel(const Fixture& fixture, int levelType) {
  paintLine(fixture.m_level->getFrame(fixture.m_fid, true), levelType,
            rightLine);
}

// The vectorized frame must be what the frame was when the worker was handed
// it (the line at the left), not what the editor made of it afterwards.
void checkVectorizedFrame(TXshSimpleLevel* vectorized, const Fixture& fixture,
                          int levelType, const char* who) {
  TVectorImageP drawing = vectorized->getFrame(fixture.m_fid, false);
  const std::string name = who;
  require(drawing && drawing->getStrokeCount() > 0,
          (name + " did not vectorize the frame").c_str());
  require(drawing->getPalette() == vectorized->getPalette(),
          (name + " left the drawing without the new level's palette").c_str());
  const TRectD box = drawing->getBBox();
  require(box.x1 < 0, (name + " vectorized the frame as the editor painted it "
                              "after the hand-off: its worker read the level's "
                              "own image")
                          .c_str());
  require(
      hasLineAt(fixture.m_level->getFrame(fixture.m_fid, false), levelType,
                rightLine),
      (name + ": the editor's edit did not reach the level's image").c_str());
}

// The palette that the vectorizers leave when they are given the palette of the
// new level and run on this thread, as they did before the worker was given a
// copy: the vectorizers add the styles of the colours they find to it.
std::vector<TPixel32> directlyVectorizedColors(
    const Fixture& fixture, const VectorizerParameters& parameters,
    const TPalette* levelPalette) {
  TPaletteP palette = levelPalette->clone();
  TImageP frame     = fixture.m_level->getFullsampledFrameCopy(
      fixture.m_fid, ImageManager::dontPutInCache);
  std::unique_ptr<VectorizerConfiguration> configuration(
      parameters.getCurrentConfiguration(0.0));
  VectorizerCore core;
  require(bool(core.vectorize(frame, *configuration, palette.getPointer())),
          "the reference vectorization of the frame failed");
  return styleColors(palette.getPointer());
}

// The run behind the popup: the thread takes each frame from the GUI thread
// and stores each drawing there. The test is the GUI thread, and serves the
// thread only when it chooses to. The outline vectorization of a full-color
// frame adds the colours of the frame to the palette it is given: the new
// level's palette must not be written by the thread, and must have them once
// the drawing is stored.
void checkPopupRun(int levelType, bool outline) {
  resetScene();
  const Fixture fixture = makeFixture(levelType);

  VectorizerParameters parameters;
  parameters.m_isOutline = outline;
  Vectorizer vectorizer;
  ThreadGuard guard(vectorizer);
  vectorizer.setParameters(parameters);
  vectorizer.setLevel(fixture.m_level);
  vectorizer.setFids({fixture.m_fid});
  TXshSimpleLevel* vectorized = vectorizer.getVectorizedLevel();
  require(vectorized && vectorized->getFrameCount() == 0,
          "the vectorizer did not create an empty level");
  const std::vector<TPixel32> startColors =
      styleColors(vectorized->getPalette());
  const std::vector<TPixel32> expectedColors = directlyVectorizedColors(
      fixture, parameters, vectorized->getPalette());
  if (outline && levelType == OVL_XSHLEVEL)
    require(expectedColors != startColors,
            "the outline vectorization of the full-color frame added no "
            "style, so this run would not show a write to the palette");

  // The thread announces the frame after it has taken its copy and before it
  // vectorizes it, and waits for the GUI thread to serve the announcement.
  // The edit made in it is the editor painting after the hand-off.
  std::atomic<bool> edited{false};
  std::atomic<bool> editedOnGuiThread{false};
  QObject guiThread;
  QObject::connect(
      &vectorizer, &Vectorizer::frameName, &guiThread,
      [&](const QString&) {
        editedOnGuiThread = QThread::currentThread() == qApp->thread();
        editLevel(fixture, levelType);
        edited = true;
      },
      Qt::BlockingQueuedConnection);
  vectorizer.start();
  pumpUntil([&] { return edited.load(); },
            "the vectorizing thread never announced its frame");
  require(editedOnGuiThread,
          "the popup test's edit did not run on the GUI thread");

  // The thread now vectorizes its copy and then needs the GUI thread to store
  // the drawing. The GUI thread serves nothing for a while: a thread that
  // wrote the level itself would have done it, and be finished, by now.
  QThread::msleep(settleMs);
  require(vectorizer.isRunning() && vectorized->getFrameCount() == 0,
          "the vectorizing thread wrote the new level without the GUI thread");
  require(styleColors(vectorized->getPalette()) == startColors,
          "the vectorizing thread wrote the new level's palette without the "
          "GUI thread");

  pumpUntil([&] { return vectorizer.isFinished(); },
            "the vectorizing thread did not finish");
  vectorizer.wait();
  require(vectorized->getFrameCount() == 1,
          "the vectorizing thread did not store its drawing in the new level");
  checkVectorizedFrame(vectorized, fixture, levelType, "the popup's run");
  require(styleColors(vectorized->getPalette()) == expectedColors,
          "the new level's palette is not the one that the vectorization of "
          "the frame leaves");
  const TVectorImageP drawing = vectorized->getFrame(fixture.m_fid, false);
  for (UINT i = 0; i < drawing->getStrokeCount(); ++i)
    require(drawing->getStroke(i)->getStyle() <
                vectorized->getPalette()->getStyleCount(),
            "a stroke of the drawing has a style that the new level's palette "
            "does not have");
}

// Hands the swatch task's blocking start to the GUI thread as the event loop
// does, then makes the editor's edit before the worker, which the start
// releases, can read its image: the task's first queued call is the start that
// the worker waits for (the finish is the second).
class EditAfterSwatchHandoff final : public QObject {
  std::function<void()> m_edit;
  bool m_handedOff = false;

 public:
  explicit EditAfterSwatchHandoff(std::function<void()> edit)
      : m_edit(std::move(edit)) {}
  bool handedOff() const { return m_handedOff; }

  bool eventFilter(QObject* watched, QEvent* event) override {
    if (m_handedOff || event->type() != QEvent::MetaCall ||
        !qobject_cast<VectorizationSwatchTask*>(watched))
      return false;
    m_handedOff = true;
    watched->event(event);
    m_edit();
    return true;
  }
};

struct FilterGuard final {
  QObject* m_filter;
  explicit FilterGuard(QObject* filter) : m_filter(filter) {
    QCoreApplication::instance()->installEventFilter(filter);
  }
  ~FilterGuard() { QCoreApplication::instance()->removeEventFilter(m_filter); }
};

// The swatch of the popup, shown on the level's frame: its task is handed the
// image of the cell on the GUI thread and vectorizes it on a worker thread.
// The vectorizers may add styles to the palette they are given, so the worker
// is given a copy of the level's palette and never the level's own.
void checkSwatchTask(int levelType) {
  resetScene();
  const Fixture fixture = makeFixture(levelType);
  TPalette* levelPalette = fixture.m_level->getPalette();
  const std::vector<TPixel32> levelColors = styleColors(levelPalette);

  EditAfterSwatchHandoff handoff([&] { editLevel(fixture, levelType); });
  FilterGuard filter(&handoff);
  VectorizerSwatchArea area;
  area.resize(240, 150);
  area.show();
  struct HideArea {
    VectorizerSwatchArea& m_area;
    ~HideArea() { m_area.hide(); }
  } hide{area};

  VectorizerSwatchArea::Swatch* result = area.rightSwatch();
  pumpUntil(
      [&] {
        TVectorImageP drawing = result->image();
        return drawing && drawing->getStrokeCount() > 0;
      },
      "the swatch did not vectorize the frame");
  require(handoff.handedOff(),
          "the swatch task's start was not handed to the GUI thread");

  const TVectorImageP drawing = result->image();
  const TRectD box = drawing->getBBox();
  require(box.x1 < 0,
          "the swatch vectorized the frame as the editor painted it after the "
          "hand-off: its worker read the level's own image");
  require(hasLineAt(fixture.m_level->getFrame(fixture.m_fid, false), levelType,
                    rightLine),
          "the swatch test's edit did not reach the level's image");

  require(drawing->getPalette() != levelPalette,
          "the swatch vectorized the frame with the level's own palette: its "
          "worker could write it");
  require(fixture.m_level->getPalette() == levelPalette &&
              styleColors(levelPalette) == levelColors,
          "the swatch changed the source level's palette");
  if (levelType == TZP_XSHLEVEL)
    require(styleColors(drawing->getPalette()) == levelColors,
            "the swatch's palette is not a copy of the level's");
}

// The flipbook that shows an image of the given size, if there is one.
FlipBook* findFlipBookShowing(int width, int height) {
  for (QWidget* widget : QApplication::allWidgets()) {
    auto* flipBook = qobject_cast<FlipBook*>(widget);
    if (!flipBook) continue;
    TRasterImageP shown = flipBook->getImageViewer()->getImage();
    if (shown && shown->getRaster()->getLx() == width &&
        shown->getRaster()->getLy() == height)
      return flipBook;
  }
  return nullptr;
}

// Closes the floating flipbook that view() opened, which returns it to the pool.
struct DismissFlipBook final {
  FlipBook* m_flipBook;
  ~DismissFlipBook() {
    if (auto* panel = qobject_cast<TPanel*>(m_flipBook->parentWidget()))
      panel->dismissFloatingPanel();
  }
};

// The script console's view(image): the flipbook paints the image on the GUI
// thread, while the script thread goes on with its own image. The script
// shows a white image and paints it red as soon as view() returns; the
// flipbook must still show the white one.
void checkScriptConsoleView() {
  constexpr int viewWidth  = 37;
  constexpr int viewHeight = 29;
  require(!findFlipBookShowing(viewWidth, viewHeight),
          "a flipbook already shows an image of the script's size");

  ScriptConsolePanel panel;
  auto* console = qobject_cast<ScriptConsole*>(panel.widget());
  require(console, "the script console panel has no console");
  ScriptEngine* engine = console->getEngine();

  QString scriptError;
  bool finished = false;
  QObject receiver;
  QObject::connect(engine, &ScriptEngine::output, &receiver,
                   [&](int type, const QString& text) {
                     if (type == ScriptEngine::ExecutionError ||
                         type == ScriptEngine::SyntaxError)
                       scriptError = text;
                   });
  QObject::connect(engine, &ScriptEngine::evaluationDone, &receiver,
                   [&] { finished = true; });
  engine->evaluate(
      "var img = new ImageBuilder(37, 29, 'Raster').fill('white').image;\n"
      "view(img);\n"
      "img.fill('red');");
  pumpUntil([&] { return finished; }, "the script did not finish");
  require(scriptError.isEmpty(),
          ("the script failed: " + scriptError).toStdString().c_str());

  FlipBook* flipBook = findFlipBookShowing(viewWidth, viewHeight);
  require(flipBook, "view(image) did not show the image in a flipbook");
  DismissFlipBook dismiss{flipBook};
  TRaster32P shown = TRasterImageP(flipBook->getImageViewer()->getImage())
                         ->getRaster();
  require(shown->pixels(0)[0] == TPixel32::White &&
              shown->pixels(viewHeight - 1)[viewWidth - 1] == TPixel32::White,
          "the flipbook shows the script's own image: the script's edit after "
          "view() reached what the flipbook paints");
}

void checkVectorizerHandoff() {
  for (int levelType : {OVL_XSHLEVEL, TZP_XSHLEVEL}) {
    for (bool outline : {false, true}) {
      checkPopupRun(levelType, outline);
      std::cout << "vectorizer-handoff-native: popup run passed for level type "
                << levelType << (outline ? " in outline mode" : "")
                << std::endl;
    }
    checkSwatchTask(levelType);
    std::cout << "vectorizer-handoff-native: swatch task passed for level type "
              << levelType << std::endl;
  }
  checkScriptConsoleView();
  std::cout << "vectorizer-handoff-native: script console view passed"
            << std::endl;
}
}  // namespace

bool runVectorizerHandoffIntegrationTest(QString* error) {
  if (error) error->clear();
  QString failure;
  try {
    checkVectorizerHandoff();
  } catch (const std::exception& exception) {
    failure = QString::fromUtf8(exception.what());
  } catch (...) {
    failure = "Unknown exception during native vectorizer hand-off test";
  }
  if (!failure.isEmpty())
    std::cerr << "vectorizer-handoff-native: " << failure.toStdString()
              << std::endl;
  QString cleanup;
  if (!resetNativeUiIntegrationScene(&cleanup))
    failure += " Fixture cleanup: " + cleanup;
  if (error) *error = failure;
  if (!failure.isEmpty()) return false;
  std::cout << "vectorizer-handoff-native: PASS popup run and swatch task read "
               "a copy of the frame and the new level and its palette are "
               "written on the GUI thread; the script console shows a copy of "
               "the script's image"
            << std::endl;
  return true;
}
