#include "toonz/levelupdater.h"
#include "toonz/movierenderer.h"
#include "toonz/sceneproperties.h"
#include "toonz/tcamera.h"
#include "toonz/toonzscene.h"
#include "movierenderoutput.h"
#include "tenv.h"
#include "texception.h"
#include "toutputproperties.h"
#include "tproperty.h"
#include "tsystem.h"
#include "tthread.h"
#include "ttile.h"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QTemporaryDir>
#include <QTimer>

#include <iostream>
#include <stdexcept>

namespace {

void require(bool condition, const char *message) {
  if (!condition) throw std::runtime_error(message);
}

void writeFile(const QString &path, const QByteArray &bytes) {
  QFile file(path);
  require(file.open(QIODevice::WriteOnly), "cannot open fixture output");
  require(file.write(bytes) == bytes.size(), "cannot write fixture output");
}

QByteArray readFile(const QString &path) {
  QFile file(path);
  require(file.open(QIODevice::ReadOnly), "cannot read fixture output");
  return file.readAll();
}

struct Probe {
  bool failFrame = false;
  bool failFinalize = false;
  int saves                   = 0;
  int interrupts              = 0;
  int finalizeCalls = 0;
  int abortCalls = 0;
  int destructorFinalizations = 0;
  int destroyed = 0;
};

Probe *currentProbe = nullptr;

class ProbeFrameWriter final : public TImageWriter {
  Probe &m_probe;
public:
  ProbeFrameWriter(const TFilePath &path, Probe &probe)
      : TImageWriter(path), m_probe(probe) {}
  void save(const TImageP &) override {
    ++m_probe.saves;
    if (m_probe.failFrame) throw TException("Injected frame failure");
  }
};

// Model a staged encoder with legacy destructor finalization. The regression
// must exercise LevelUpdater's real ownership/destruction, not just a flag in
// a separate state helper: releasing this writer without abort publishes data.
class ProbeLevelWriter final : public TLevelWriter {
  Probe &m_probe;
  bool m_done = false;
public:
  ProbeLevelWriter(const TFilePath &path, TPropertyGroup *properties)
      : TLevelWriter(path, properties), m_probe(*currentProbe) {}
  ~ProbeLevelWriter() override {
    if (!m_done) {
      ++m_probe.destructorFinalizations;
      try { finalize(); } catch (...) {}
    }
    ++m_probe.destroyed;
  }
  TImageWriterP getFrameWriter(TFrameId) override {
    return new ProbeFrameWriter(m_path, m_probe);
  }
  void finalize() override {
    if (m_done) return;
    ++m_probe.finalizeCalls;
    if (m_probe.failFinalize) throw TException("Injected encoder failure");
    writeFile(m_path.getQString(), "replacement");
    m_done = true;
  }
  void abort() noexcept override {
    if (m_done) return;
    ++m_probe.abortCalls;
    m_done = true;
  }
  void requestAbort() noexcept override { ++m_probe.interrupts; }
};

TLevelWriter *createProbeWriter(const TFilePath &path,
                               TPropertyGroup *properties) {
  return new ProbeLevelWriter(path, properties);
}

// Native AVI/QuickTime writers rely on destruction to flush their file before
// LevelUpdater can rename a temporary output. finalize() remains a no-op.
class LegacyProbeWriter final : public TLevelWriter {
  Probe &m_probe;
public:
  LegacyProbeWriter(const TFilePath &path, TPropertyGroup *properties)
      : TLevelWriter(path, properties), m_probe(*currentProbe) {}
  ~LegacyProbeWriter() override {
    ++m_probe.destructorFinalizations;
    try { writeFile(m_path.getQString(), "legacy replacement"); } catch (...) {}
    ++m_probe.destroyed;
  }
  TImageWriterP getFrameWriter(TFrameId) override {
    return new ProbeFrameWriter(m_path, m_probe);
  }
};

TLevelWriter *createLegacyWriter(const TFilePath &path,
                                TPropertyGroup *properties) {
  return new LegacyProbeWriter(path, properties);
}

void legacyWriterClosesBeforeReturn(const QString &path) {
  Probe probe;
  currentProbe = &probe;
  writeFile(path, "previous");
  TPropertyGroup properties;
  LevelUpdater updater(TFilePath(path), &properties,
                       TFrameId(TFrameId::NO_FRAME), true);
  TLevelWriterP cancelOwner =
      MovieRenderOutput::cancelableWriter(updater.getLevelWriter());
  updater.update(TFrameId(1), TImageP());
  updater.close();
  require(probe.destroyed == 1 && probe.destructorFinalizations == 1,
          "cancellation owner kept legacy output open past updater close");
  require(readFile(path) == "legacy replacement",
          "legacy output was not flushed before updater close returned");
}

void ffmpegReplacementKeepsCancelOwnership(const QString &path) {
  Probe probe;
  currentProbe = &probe;
  writeFile(path, "previous");
  const TFilePath output(path);
  TPropertyGroup properties;
  LevelUpdater updater(output, &properties, TFrameId(TFrameId::NO_FRAME),
                       MovieRenderOutput::usesFfmpeg(output));
  require(updater.getLevelWriter()->getFilePath() == output,
          "FFmpeg replacement incorrectly uses legacy temporary-file rename");
  TLevelWriterP cancelOwner =
      MovieRenderOutput::cancelableWriter(updater.getLevelWriter());
  require(!!cancelOwner, "FFmpeg output lost its finalization cancellation owner");
  updater.update(TFrameId(1), TImageP());
  updater.abort();
  require(probe.destroyed == 0, "cancellation owner was released too early");
  cancelOwner = TLevelWriterP();
  require(probe.destroyed == 1 && probe.abortCalls == 1 &&
              probe.destructorFinalizations == 0 && readFile(path) == "previous",
          "aborted FFmpeg replacement published output during cleanup");
}

class FailingFx final : public TRasterFx {
public:
  int computations = 0;
  std::string getPluginId() const override { return "abort-probe"; }
  const TPersistDeclaration *getDeclaration() const override { return nullptr; }
  bool canHandle(const TRenderSettings &, double) override { return true; }
  bool doGetBBox(double, TRectD &bounds, const TRenderSettings &) override {
    bounds = TRectD(-8, -8, 8, 8);
    return true;
  }
  std::string getAlias(double frame, const TRenderSettings &) const override {
    return "abort-probe-" + std::to_string(int(frame) / 2);
  }
  void doCompute(TTile &tile, double frame, const TRenderSettings &) override {
    ++computations;
    if (frame == 12) throw TException("Injected FX failure");
    tile.getRaster()->clear();
  }
};

class RenderListener final : public MovieRenderer::Listener {
public:
  QEventLoop loop;
  bool cancelAfterFirst = false;
  int completed = 0, failures = 0, failedFrame = -1, terminal = 0;
  MovieRenderer::CompletionStatus status =
      MovieRenderer::CompletionStatus::Completed;
  std::wstring frameError, error;

  bool onFrameCompleted(int) override {
    ++completed;
    return !cancelAfterFirst;
  }
  bool onFrameFailed(int frame, TException &e) override {
    ++failures;
    failedFrame = frame;
    frameError  = e.getMessage();
    return true;  // The renderer must stop without a listener veto.
  }
  void onSequenceCompleted(const TFilePath &) override { ++terminal; }
  void onSequenceFinished(const TFilePath &, MovieRenderer::CompletionStatus s,
                          const std::wstring &message) override {
    ++terminal;
    status = s;
    error  = message;
    loop.quit();
  }
};

void checkRenderStop(const QString &path, bool cancel) {
  Probe probe;
  currentProbe = &probe;
  writeFile(path, "previous");
  ToonzScene scene;
  scene.getCurrentCamera()->setRes(TDimension(16, 16));
  scene.getProperties()->getOutputProperties()->setRange(10, 15, 1);
  RenderListener listener;
  listener.cancelAfterFirst = cancel;
  MovieRenderer renderer(&scene, TFilePath(path), 1, false);
  renderer.addListener(&listener);
  renderer.enablePrecomputing(false);
  renderer.getTRenderer()->enableFrameStrips(false);
  // Each window has two identical exposures. Save the first pair, fail the
  // second once, and never start the third. No worker timing is assumed.
  renderer.getTRenderer()->setOutputRasterBudget(2 * 16 * 16 * 4 * 2);
  TFxPair roots;
  auto *fx       = new FailingFx;
  roots.m_frameA = fx;
  for (int frame = 10; frame <= 15; ++frame) renderer.addFrame(frame, roots);
  QTimer::singleShot(10000, &listener.loop, [] {
    qFatal("MovieRenderer did not finish after a stop request");
  });
  renderer.start();
  listener.loop.exec();
  require(listener.terminal == 1, "missing or repeated terminal notification");
  if (cancel) {
    require(listener.status == MovieRenderer::CompletionStatus::Canceled &&
                !listener.failures && listener.completed == 1 &&
                probe.saves == 1,
            "a user cancellation was lost or reported as a failure");
  } else {
    require(
        fx->computations == 2 && listener.completed == 2 && probe.saves == 2,
        "render continued after a failed computation");
    require(listener.failures == 1 && listener.failedFrame == 12 &&
                listener.frameError == L"Injected FX failure",
            "wrong or repeated frame failure");
    require(
        listener.status == MovieRenderer::CompletionStatus::Failed &&
            listener.error == listener.frameError,
        "the FX error was replaced with cancellation or a secondary failure");
  }
  require(probe.interrupts == 1 && probe.abortCalls == 1 &&
              probe.finalizeCalls == 0 && probe.destroyed == 1 &&
              readFile(path) == "previous",
          "failed FX render leaked a writer or published a partial movie");
}

void checkLifecycle(const QString &path, bool cancel, bool frameFailure,
                    bool encoderFailure) {
  Probe probe;
  currentProbe = &probe;
  writeFile(path, "previous");
  {
    TPropertyGroup properties;
    LevelUpdater updater(TFilePath(path), &properties,
                         TFrameId(TFrameId::NO_FRAME), true);
    updater.update(TFrameId(1), TImageP());
    if (frameFailure) {
      probe.failFrame = true;
      bool rejected = false;
      try { updater.update(TFrameId(2), TImageP()); }
      catch (const TException &) { rejected = true; }
      require(rejected, "fixture did not inject the frame failure");
    }
    if (cancel || frameFailure) {
      updater.abort();
      updater.abort();
      updater.close();
    } else {
      probe.failFinalize = encoderFailure;
      bool rejected = false;
      try { updater.close(); }
      catch (const TException &) { rejected = true; }
      require(rejected == encoderFailure, "close lost encoder failure status");
    }
    require(!updater.opened(), "terminal cleanup left the updater open");
  }
  const bool discard = cancel || frameFailure || encoderFailure;
  require(readFile(path) == (discard ? "previous" : "replacement"),
          "failed or canceled update replaced the prior destination");
  require(probe.abortCalls == (discard ? 1 : 0), "abort was lost or repeated");
  require(probe.finalizeCalls == (cancel || frameFailure ? 0 : 1),
          "discarded output was finalized or close was repeated");
  require(probe.destructorFinalizations == 0 && probe.destroyed == 1,
          "destructor retried publication or leaked the writer");
}

}  // namespace

int main(int argc, char **argv) {
  QCoreApplication application(argc, argv);
  try {
    QTemporaryDir storage;
    require(storage.isValid(), "cannot create test storage");
    QDir dir(storage.path());
    const QString stuff = dir.filePath("stuff");
    QDir().mkpath(QDir(stuff).filePath("profiles/layouts/rooms/Default"));
    TEnv::setStuffDir(TFilePath(stuff));
    TEnv::setApplicationFullName("levelupdater_abort_test");
    TLevelWriter::define("abortprobe", createProbeWriter, false);
    const QString path = dir.filePath("output.abortprobe");
    checkLifecycle(path, true, false, false);
    checkLifecycle(path, false, true, false);
    checkLifecycle(path, false, false, true);
    checkLifecycle(path, false, false, false);
    LevelUpdater unopened;
    unopened.abort();
    unopened.close();

    TLevelWriter::define("avi", createLegacyWriter, false);
    legacyWriterClosesBeforeReturn(dir.filePath("legacy.avi"));
    TLevelWriter::define("apng", createProbeWriter, false);
    ffmpegReplacementKeepsCancelOwnership(dir.filePath("output.apng"));
    TThread::init();
    TSystem::hasMainLoop(true);
    TRenderer::initialize();
    checkRenderStop(dir.filePath("failure.apng"), false);
    checkRenderStop(dir.filePath("canceled.apng"), true);
    TLevelWriter::define("mov", createProbeWriter, false);
    ffmpegReplacementKeepsCancelOwnership(dir.filePath("output.mov"));
    // This process-local flag follows the same native-MOV registration branch
    // as initImageIo(). Set it last because QuickTime selection is one-way.
    Tiio::useQuicktime(true);
    TLevelWriter::define("mov", createLegacyWriter, false);
    legacyWriterClosesBeforeReturn(dir.filePath("legacy.mov"));
    std::cout << "level updater abort and publication lifecycle passed\n";
    return 0;
  } catch (const TException &) {
    std::cerr << "Unexpected updater exception\n";
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
  }
  return 1;
}
