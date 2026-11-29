#include "automation_fx_cache.h"

#include "automation_curve_data.h"
#include "automation_drawing_digest.h"
#include "automation_fx.h"
#include "automation_fx_parameter.h"
#include "automation_fx_particles.h"
#include "automation_files.h"
#include "automation_fx_profile.h"
#include "automation_jobs.h"
#include "automation_ownership.h"
#include "automation_resources.h"
#include "particlecachebakesource.h"

#include "tconst.h"
#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "texception.h"
#include "tfx.h"
#include "tfxattributes.h"
#include "tnotanimatableparam.h"
#include "toutputproperties.h"
#include "tparamcontainer.h"
#include "tparamset.h"
#include "trenderer.h"
#include "tzeraryfx.h"
#include "toonz/dpiscale.h"
#include "toonz/fxdag.h"
#include "toonz/particlebake.h"
#include "toonz/particlecache.h"
#include "toonz/tcamera.h"
#include "toonz/tcolumnfx.h"
#include "toonz/sceneproperties.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/txsheet.h"
#include "toonz/txshzeraryfxcolumn.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QStorageInfo>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <thread>
#include <utility>
#include <vector>

// Particle caches (w8-particles S7). A bake job records a particle node's
// frames into a package in its private job directory from a private snapshot
// of the document; particles.cache.replace admits the package as a resource
// and puts a cache effect in the node's place; an export job writes a cache
// resource in another particle format. Both jobs are render-lane jobs that run
// on a thread of their own from the private snapshot, so the application
// thread keeps answering requests while they run; a cancel sets an atomic flag
// that the job reads between frames, and the outcome is handed back to the
// application thread.

namespace GroundzeroAutomation {
namespace {

constexpr const char* kManifestName     = "cache.otpc";
constexpr int kMaximumFileRows          = 256;
constexpr qint64 kBakeReserveBytes      = 640LL * 1024 * 1024;
constexpr qint64 kExportReserveBytes    = 256LL * 1024 * 1024;
constexpr qint64 kFreeSpaceMargin       = 64LL * 1024 * 1024;
constexpr int kMaximumDigestRows        = 10000;
constexpr int kMaximumDigestDepth       = 16;
// A custom capture rectangle names camera pixels within this distance of the
// camera's centre; its size is held to the native capture's own limits.
constexpr double kMaximumBoundsCoordinate = 1000000;
constexpr int kBoundsPixelBytes           = 4;
const char* const kCacheType            = "STD_particleCacheFx";
const char* const kParticlesType        = "STD_particlesFx";

// --- the source digest -------------------------------------------------------

void addText(QCryptographicHash& hash, const QString& text) {
  const QByteArray bytes = text.toUtf8();
  hash.addData(QByteArray::number(bytes.size()) + ":");
  hash.addData(bytes);
}

void addNumber(QCryptographicHash& hash, double value) {
  addText(hash, QString::number(value, 'g', 17));
}

void addKey(QCryptographicHash& hash, const TDoubleKeyframe& key) {
  for (double value :
       {double(key.m_type), double(key.m_prevType), key.m_frame, key.m_value,
        double(key.m_step), key.m_speedIn.x, key.m_speedIn.y, key.m_speedOut.x,
        key.m_speedOut.y})
    addNumber(hash, value);
  addText(hash, QString::fromStdString(key.m_expressionText));
}

void addParameter(QCryptographicHash& hash, TParam* param, int depth) {
  if (depth > kMaximumDigestDepth)
    throw Error("resource_limit", "Parameter nesting is too deep.");
  if (auto* number = dynamic_cast<TDoubleParam*>(param)) {
    addNumber(hash, number->getDefaultValue());
    for (int index = 0; index < number->getKeyframeCount(); ++index)
      addKey(hash, number->getKeyframe(index));
    return;
  }
  if (auto* set = dynamic_cast<TParamSet*>(param)) {
    for (int index = 0; index < set->getParamCount(); ++index)
      addParameter(hash, set->getParam(index).getPointer(), depth + 1);
    return;
  }
  if (auto* integer = dynamic_cast<TIntParam*>(param))
    return addNumber(hash, integer->getValue());
  if (auto* boolean = dynamic_cast<TBoolParam*>(param))
    return addNumber(hash, boolean->getValue() ? 1 : 0);
  if (auto* menu = dynamic_cast<TEnumParam*>(param))
    return addNumber(hash, menu->getValue());
  std::set<double> frames;
  param->getKeyframes(frames);
  frames.insert(0);
  for (double frame : frames) {
    addNumber(hash, frame);
    addText(hash, QString::fromStdString(param->getValueAlias(frame, 17)));
  }
}

// What a drawing holds, never where its file is: a package rebases a level to
// $scenefolder/assets/level-N, and a reopened drawing digests as it did when
// it was saved. A drawing the digest cannot read (a missing frame, or a kind
// without a content digest) is named by that, so its level's name and frame
// still count.
QString drawingIdentity(TXshSimpleLevel* level, const TFrameId& frame) {
  const TImageP image = level->getFrame(frame, false);
  if (!image) return "missing";
  try {
    return drawingContentDigest(image);
  } catch (const Error& error) {
    if (error.code != "unsupported_type") throw;
    return "unsupported";
  }
}

// The texture column's exposure and placement: the level and drawing of each
// row, and the column's placement there.
void addArtwork(QCryptographicHash& hash, TXsheet* sheet,
                const AutomationParticleArtwork& artwork) {
  addNumber(hash, artwork.firstRow);
  addNumber(hash, artwork.rowCount);
  TStageObject* object = sheet->getStageObjectTree()->getStageObject(
      TStageObjectId::ColumnId(artwork.column->getColumnIndex()), false);
  const int last = artwork.firstRow + std::min(artwork.rowCount, kMaximumDigestRows) - 1;
  std::map<std::pair<TXshSimpleLevel*, TFrameId>, QString> identities;
  for (int row = artwork.firstRow; row <= last; ++row) {
    const TXshCell& cell = artwork.column->getColumn()->getCell(row);
    if (cell.isEmpty()) {
      addText(hash, "-");
    } else {
      addText(hash, QString::fromStdWString(cell.m_level->getName()));
      if (TXshSimpleLevel* level = cell.getSimpleLevel()) {
        const auto key = std::make_pair(level, cell.m_frameId);
        auto found     = identities.find(key);
        if (found == identities.end())
          found =
              identities.emplace(key, drawingIdentity(level, cell.m_frameId))
                  .first;
        addText(hash, found->second);
      }
      addNumber(hash, cell.m_frameId.getNumber());
      addText(hash, cell.m_frameId.getLetter());
    }
    if (!object) continue;
    const TAffine placement = object->getPlacement(row);
    for (double value : {placement.a11, placement.a12, placement.a13,
                         placement.a21, placement.a22, placement.a23})
      addNumber(hash, value);
  }
}

// --- the cache effect's package ----------------------------------------------

QString stringValue(TFx* fx, const char* name) {
  auto* param = dynamic_cast<TStringParam*>(fx->getParams()->getParam(name));
  return param ? QString::fromStdWString(param->getValue()) : QString();
}

void setString(TFx* fx, const char* name, const QString& value) {
  auto* param = dynamic_cast<TStringParam*>(fx->getParams()->getParam(name));
  if (!param)
    throw Error("internal_error", "The cache effect lacks a text parameter.",
                {{"parameter", name}});
  param->setValue(value.toStdWString());
}

void setNumber(TFx* fx, const char* name, double value) {
  auto* param = dynamic_cast<TDoubleParam*>(fx->getParams()->getParam(name));
  if (!param)
    throw Error("internal_error", "The cache effect lacks a number parameter.",
                {{"parameter", name}});
  param->setDefaultValue(value);
}

void setMenu(TFx* fx, const char* name, int value) {
  auto* param = dynamic_cast<TEnumParam*>(fx->getParams()->getParam(name));
  if (!param)
    throw Error("internal_error", "The cache effect lacks a menu parameter.",
                {{"parameter", name}});
  param->setValue(value);
}

// The particle effects of a sheet's generator columns.
std::vector<TZeraryColumnFx*> particleColumns(TXsheet* sheet) {
  std::vector<TZeraryColumnFx*> result;
  for (int index = 0; index < sheet->getColumnCount(); ++index) {
    TXshColumn* column = sheet->getColumn(index);
    TXshZeraryFxColumn* zerary = column ? column->getZeraryFxColumn() : nullptr;
    TZeraryColumnFx* wrapper = zerary ? zerary->getZeraryColumnFx() : nullptr;
    if (wrapper && wrapper->getZeraryFx() &&
        wrapper->getZeraryFx()->getFxType() == kParticlesType)
      result.push_back(wrapper);
  }
  return result;
}

// --- jobs --------------------------------------------------------------------

enum class State { Running, Completed, Failed, Canceled, DeadlineExceeded };

QString stateText(State state, bool cancelRequested) {
  switch (state) {
  case State::Running:
    return cancelRequested ? "cancellation_requested" : "running";
  case State::Completed:
    return "completed";
  case State::Failed:
    return "failed";
  case State::Canceled:
    return "canceled";
  case State::DeadlineExceeded:
    return "deadline_exceeded";
  }
  return "failed";
}

// One file of a job's package or export.
struct OutputFile final {
  QString name;  // relative to the job's output folder
  QString path;  // absolute
  qint64 bytes = 0;
  QString sha256;
  QString mediaType;
};

QString sha256Of(const QString& path) {
  QFile file(path);
  QCryptographicHash hash(QCryptographicHash::Sha256);
  if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file))
    throw Error("io_error", "A cache file could not be read.",
                {{"file", QFileInfo(path).fileName()}});
  return QString::fromLatin1(hash.result().toHex());
}

std::vector<OutputFile> listFiles(const QString& root) {
  std::vector<OutputFile> files;
  QDirIterator walk(root, QDir::Files, QDirIterator::Subdirectories);
  const QDir base(root);
  while (walk.hasNext()) {
    const QString path = walk.next();
    OutputFile file;
    file.name      = base.relativeFilePath(path);
    file.path      = path;
    file.bytes     = QFileInfo(path).size();
    file.sha256    = sha256Of(path);
    file.mediaType = path.endsWith(".json") || path.endsWith(".otpc")
                         ? "application/json"
                         : "application/octet-stream";
    files.push_back(file);
  }
  std::sort(files.begin(), files.end(),
            [](const OutputFile& a, const OutputFile& b) {
              return a.name < b.name;
            });
  return files;
}

QJsonObject fileRow(const OutputFile& file) {
  return {{"path", file.name},
          {"role", "particles"},
          {"size_bytes", double(file.bytes)},
          {"sha256", file.sha256},
          {"media_type", file.mediaType}};
}

// What a bake or an export is asked to do, fixed at submission.
struct Bake final {
  QString fxId;
  QString nativeFxId;
  QString digest;
  int columnIndex = 0;
  int start       = 0;
  int end         = 0;
  int width       = 0;
  int height      = 0;
  // The rectangle the bake captures, in the camera's pixels at width x height:
  // origin at the camera's centre, y up. The camera frame unless the request
  // gave bounds.
  TRectD bounds;
  bool customBounds = false;
};

QJsonObject rectJson(const TRectD& rect) {
  return {{"x0", rect.x0}, {"y0", rect.y0}, {"x1", rect.x1}, {"y1", rect.y1}};
}

const char* framingText(const Bake& bake) {
  return bake.customBounds ? "custom" : "camera";
}

// The optional `bounds` of a bake request; the input schema has already held
// them to four numbers within kMaximumBoundsCoordinate. Their size is held to
// what the native capture takes: a raster of at most maxRasterDimension a side
// and maxArtworkBytes in all.
void readBounds(const QJsonObject& params, Bake& bake) {
  bake.bounds = TRectD(-.5 * bake.width, -.5 * bake.height, .5 * bake.width,
                       .5 * bake.height);
  if (!params.contains("bounds")) return;
  const QJsonObject rect = params.value("bounds").toObject();
  const TRectD bounds(rect.value("x0").toDouble(), rect.value("y0").toDouble(),
                      rect.value("x1").toDouble(), rect.value("y1").toDouble());
  if (!(bounds.x1 > bounds.x0) || !(bounds.y1 > bounds.y0))
    throw Error("INVALID_PARAMS",
                "bounds needs x1 greater than x0 and y1 greater than y0.",
                {{"field", "bounds"}, {"reason", "not_positive"}});
  const ParticleBake::Options limits;
  const double side   = double(limits.maxRasterDimension);
  const double pixels = std::ceil(bounds.getLx()) * std::ceil(bounds.getLy());
  if (std::ceil(bounds.getLx()) > side || std::ceil(bounds.getLy()) > side ||
      pixels * kBoundsPixelBytes > double(limits.maxArtworkBytes))
    throw Error("RESOURCE_LIMIT",
                "The bake's bounds are larger than the native capture takes: "
                "16384 pixels a side and 512 MiB of raster.",
                {{"field", "bounds"},
                 {"max_side_px", limits.maxRasterDimension},
                 {"max_raster_bytes", double(limits.maxArtworkBytes)},
                 {"width_px", std::ceil(bounds.getLx())},
                 {"height_px", std::ceil(bounds.getLy())}});
  bake.bounds       = bounds;
  bake.customBounds = true;
}

bool overlaps(const TRectD& a, const TRectD& b) {
  return a.x0 < b.x1 && a.x1 > b.x0 && a.y0 < b.y1 && a.y1 > b.y0;
}

// Keeps what a capture of `pixels` (output pixels) shows: a sprite whose box
// overlaps them, and a particle whose position lies in them or that has such
// a sprite. A background plate is the viewport itself and stays.
void cropToBounds(ParticleBake::Frame& frame, const TRectD& pixels) {
  std::set<std::uint64_t> shown;
  std::vector<ParticleBake::DrawSample> draws;
  for (ParticleBake::DrawSample& draw : frame.draws) {
    if (!draw.background && draw.artwork) {
      const TRectD box =
          frame.renderAffine * draw.rasterToWorld *
          TRectD(0, 0, draw.artwork->getLx(), draw.artwork->getLy());
      if (!overlaps(box, pixels)) continue;
    }
    shown.insert(draw.id);
    draws.push_back(std::move(draw));
  }
  frame.draws = std::move(draws);
  std::vector<ParticleBake::DrawSample> states;
  for (ParticleBake::DrawSample& state : frame.particles) {
    const TPointD at = frame.renderAffine * state.position;
    const bool inside = at.x >= pixels.x0 && at.x < pixels.x1 &&
                        at.y >= pixels.y0 && at.y < pixels.y1;
    if (inside || shown.count(state.id)) states.push_back(std::move(state));
  }
  frame.particles = std::move(states);
}

// A short name of what a bake captured, so that bakes of one node and range
// with other bounds, framing or camera size are other resources.
QString captureToken(const Bake& bake) {
  QCryptographicHash hash(QCryptographicHash::Sha256);
  addText(hash, QString("%1x%2 %3").arg(bake.width).arg(bake.height)
                    .arg(framingText(bake)));
  for (double value :
       {bake.bounds.x0, bake.bounds.y0, bake.bounds.x1, bake.bounds.y1})
    addNumber(hash, value);
  return QString::fromLatin1(hash.result().toHex().left(8));
}

struct Export final {
  QString resourceId;
  QString source;  // the store entry the resource holds
  QString format;
  bool allowLossy = false;
  int frames      = 0;
};

// One particle_bake or particle_export job: a private job directory, the
// work done on a thread of its own, and a package or an export that is
// verified before the job completes. A job that does not complete leaves
// nothing.
class CacheJob final : public Job,
                       public std::enable_shared_from_this<CacheJob> {
public:
  CacheJob(Context& context, const QString& kind, Document& document,
           qint64 reserved)
      : m_context(context), m_kind(kind), m_reserved(reserved) {
    JobRegistry& registry = jobRegistry(context);
    common.id             = registry.newJobId();
    common.kind           = kind;
    common.lane           = JobLane::Render;
    common.documentId     = document.id;
    common.revision       = document.revisionText();
    common.submittedMs    = registry.elapsedMs();
  }

  JobCommon common;
  Bake bake;
  Export out;

  QString id() const override { return common.id; }
  JobLane lane() const override { return JobLane::Render; }
  QString documentId() const override { return common.documentId; }
  bool terminal() const override { return m_state != State::Running; }
  qint64 reservedBytes() const override {
    return m_state == State::Completed ? m_bytes : m_reserved;
  }
  const QString& directory() const { return m_directory; }
  bool exportsFiles() const { return m_kind == "particle_export"; }

  // Makes the job's private directory and, for a bake, writes the snapshot
  // the bake reads. Nothing stays when it throws.
  void prepare(Document& document) {
    try {
      m_directory = m_context.resolvePath(
          m_context.workspace() + "/renders/" + common.id, true);
    } catch (const Error&) {
      throw Error("render_output_failed",
                  "The worker's private render output folder is unavailable.");
    }
    if (QFileInfo::exists(m_directory) || !QDir().mkpath(m_directory))
      throw Error("render_output_failed",
                  "A new private job directory could not be created.");
    if (!m_claim.acquire(m_directory))
      throw Error("render_output_failed",
                  "A new private job directory could not be claimed.");
    m_package = m_directory + "/package";
    if (exportsFiles()) return;
    m_scene = createRenderSnapshot(m_context, document, m_directory + "/snapshot",
                                   &common.snapshotManifest);
    preReadAutomationFileCurves(*m_scene);
  }

  void abandon() { removeEverything(); }

  void start() {
    common.startedMs = now();
    m_clock.start();
    QTimer::singleShot(0, QCoreApplication::instance(),
                       [self = shared_from_this()]() { self->step(); });
  }

  void cancel() override {
    if (!common.cancelRequested) {
      const qint64 asked     = m_interruptMs.load();
      common.cancelRequested = true;
      common.cancelMs        = asked >= 0 ? asked : now();
    }
    m_interrupted = true;
    if (!terminal() && !m_working) end(State::Canceled);
  }

  void interrupt(qint64 requestedMs) override {
    qint64 unset = -1;
    m_interruptMs.compare_exchange_strong(unset, requestedMs);
    m_interrupted = true;
  }

  QJsonObject record() const override {
    const QJsonObject limits{{"deadline_ms", kParticleCacheDeadlineMs},
                             {"storage_reserved_bytes", double(reservedBytes())},
                             {"cancel_grace_ms", CancelGraceMs}};
    const int total = exportsFiles() ? out.frames : bake.end - bake.start + 1;
    const QJsonObject progress{
        {"unit", "frames"},
        {"done", m_state == State::Completed ? total : m_done.load()},
        {"total", total}};
    const QJsonObject outputs{
        {"directory", m_directory.isEmpty()
                          ? QJsonValue()
                          : QJsonValue(QDir(m_context.workspace())
                                           .relativeFilePath(m_directory))},
        {"artifact_count", 0},
        {"result_rows", m_state == State::Completed ? int(m_files.size()) : 0}};
    QJsonObject result =
        commonRecord(m_context, common, stateText(m_state, common.cancelRequested),
                     terminal(), limits, progress, outputs);
    const bool done = m_state == State::Completed;
    const auto when = [done](const QJsonValue& value) {
      return done ? value : QJsonValue();
    };
    if (exportsFiles())
      result.insert("particle_export",
                    QJsonObject{{"resource_id", out.resourceId},
                                {"format", out.format},
                                {"allow_lossy", out.allowLossy},
                                {"frames", out.frames},
                                {"files", when(int(m_files.size()))},
                                {"bytes", when(double(m_bytes))}});
    else
      result.insert("particle_cache",
                    QJsonObject{{"fx_id", bake.fxId},
                                {"start_frame", bake.start},
                                {"end_frame", bake.end},
                                {"width", bake.width},
                                {"height", bake.height},
                                {"framing", framingText(bake)},
                                {"bounds", rectJson(bake.bounds)},
                                {"source_digest", bake.digest},
                                {"draws", when(m_draws.load())},
                                {"files", when(int(m_files.size()))},
                                {"bytes", when(double(m_bytes))}});
    return result;
  }

  QJsonValue result(Context&, const QJsonObject& params) override {
    if (m_state != State::Completed)
      throw Error("result_unavailable",
                  "A particle job has a result only once it completed.",
                  {{"status", stateText(m_state, common.cancelRequested)}});
    const int offset = integerParam(params, "offset", 0, 65536, 0);
    const int limit  = integerParam(params, "limit", 1, kMaximumFileRows, 64);
    if (offset > int(m_files.size()))
      throw Error("invalid_params", "offset exceeds files_total.",
                  {{"files_total", int(m_files.size())}});
    QJsonArray page;
    const int end = std::min(offset + limit, int(m_files.size()));
    for (int index = offset; index < end; ++index)
      page.append(fileRow(m_files[index]));
    QJsonObject result{
        {"job_id", common.id},
        {"kind", m_kind},
        {"status", "completed"},
        {"source_revision", common.revision},
        {"files", page},
        {"files_total", int(m_files.size())},
        {"offset", offset},
        {"next_offset", end < int(m_files.size()) ? QJsonValue(end)
                                                  : QJsonValue()}};
    if (exportsFiles()) {
      result.insert("format", out.format);
      result.insert("resource_id", out.resourceId);
    } else {
      result.insert("fx_id", bake.fxId);
      result.insert("source_digest", bake.digest);
      result.insert("start_frame", bake.start);
      result.insert("end_frame", bake.end);
      result.insert("framing", framingText(bake));
      result.insert("bounds", rectJson(bake.bounds));
    }
    return result;
  }

  qint64 removeOutputs() override {
    m_claim.release();
    return removeJobDirectory(m_directory);
  }

  // The package folder a completed bake holds.
  QString package() const { return m_package; }
  bool completed() const { return m_state == State::Completed; }

  // What delivery.publish copies; only a completed export has files.
  RenderedOutput rendered() const {
    if (m_state != State::Completed)
      throw Error("artifacts_unavailable",
                  "A particle export's files are available only once it "
                  "completed.",
                  {{"job_id", common.id},
                   {"status", stateText(m_state, common.cancelRequested)}});
    RenderedOutput output;
    output.record = record();
    output.record.insert("kind", "particle_export");
    output.record.insert("frame_count", out.frames);
    for (const OutputFile& file : m_files)
      output.files.push_back({file.path, file.name, "particles", -1, file.bytes,
                              file.sha256, file.mediaType});
    output.structured = QJsonObject{{"format", out.format},
                                    {"resource_id", out.resourceId},
                                    {"allow_lossy", out.allowLossy},
                                    {"frames", out.frames}};
    return output;
  }

private:
  qint64 now() const { return jobRegistry(m_context).elapsedMs(); }

  bool stopped() {
    if (m_interrupted) return true;
    if (m_clock.elapsed() > kParticleCacheDeadlineMs) {
      m_deadline = true;
      return true;
    }
    return false;
  }

  // Called from the thread of the bake or export.
  void progressed(int done) {
    m_done = done;
    QMetaObject::invokeMethod(
        QCoreApplication::instance(),
        [self = shared_from_this()]() { jobRegistry(self->m_context).publish(); },
        Qt::QueuedConnection);
  }

  // The bake or export runs on a thread of its own, from a private snapshot,
  // so that the worker keeps answering requests (a cancel) while it runs; the
  // thread holds the job until it has handed its outcome back.
  void step() {
    if (terminal()) return;
    if (m_interrupted || common.cancelRequested) return end(State::Canceled);
    m_working = true;
    std::thread([self = shared_from_this()]() { self->work(); }).detach();
  }

  void work() {
    QString failure;
    try {
      failure = exportsFiles() ? runExport() : runBake();
    } catch (const Error& error) {
      failure = error.message;
      m_code  = error.code;
    } catch (const TException& error) {
      failure = QString::fromStdWString(error.getMessage());
    } catch (const std::exception& error) {
      failure = QString::fromUtf8(error.what());
    }
    QMetaObject::invokeMethod(
        QCoreApplication::instance(),
        [self = shared_from_this(), failure]() { self->finished(failure); },
        Qt::QueuedConnection);
  }

  // Back on the application thread.
  void finished(const QString& failure) {
    m_working = false;
    if (m_deadline) return end(State::DeadlineExceeded);
    if (m_interrupted || common.cancelRequested) return end(State::Canceled);
    if (!failure.isEmpty()) return fail(failure);
    try {
      complete();
    } catch (const Error& error) {
      m_code = error.code;
      fail(error.message);
    }
    jobRegistry(m_context).publish();
  }

  // ---------------------------------------------------------------- the bake

  static bool usable(const TAffine& affine) {
    return ParticleBakeScene::validAffine(affine);
  }

  QString runBake() {
    TXsheet* sheet = m_scene->getXsheet();
    TOutputProperties* output = m_scene->getProperties()->getOutputProperties();
    const double fps = output->getFrameRate();
    TCamera* camera  = sheet->getStageObjectTree()->getCurrentCamera();
    if (!camera || !std::isfinite(fps) || fps <= 0)
      return "The scene needs a camera and a valid frame rate.";
    camera->setRes(TDimension(bake.width, bake.height));
    TXshColumn* column = sheet->getColumn(bake.columnIndex);
    TXshZeraryFxColumn* generator = column ? column->getZeraryFxColumn() : nullptr;
    TZeraryColumnFx* wrapper = generator ? generator->getZeraryColumnFx() : nullptr;
    TFxP source(wrapper ? wrapper->getZeraryFx() : nullptr);
    if (!source || !ParticleBake::isSupported(source.getPointer()))
      return "The snapshot lost the particle node.";
    // A node a cache replaced is disabled in the document; its snapshot bakes
    // it as the node is, enabled, so a changed node can be baked again.
    wrapper->getAttributes()->enable(true);
    source->getAttributes()->enable(true);
    const TAffine cameraDpi    = getDpiAffine(camera).inv();
    const TAffine outputAffine = output->getRenderSettings().m_affine;
    if (!usable(cameraDpi) || !usable(outputAffine))
      return "The camera or output transform is singular or invalid.";
    const TRectD cameraPixels = outputAffine * TRectD(-.5 * camera->getRes().lx,
                                                      -.5 * camera->getRes().ly,
                                                      .5 * camera->getRes().lx,
                                                      .5 * camera->getRes().ly);
    const TRectD capturePixels =
        bake.customBounds ? outputAffine * bake.bounds : cameraPixels;
    ParticleCache::Metadata metadata;
    metadata.firstFrame       = 0;
    metadata.lastFrame        = bake.end - bake.start;
    metadata.framesPerSecond  = fps;
    metadata.extra["sceneStartFrame"]      = bake.start;
    metadata.extra["sceneFramesPerSecond"] = fps;
    metadata.extra["sourceEffect"]         = kParticlesType;
    metadata.extra["sizeSemantics"]        = "artwork-scale";
    metadata.extra["captureFraming"]       = framingText(bake);
    metadata.extra["captureBounds"]        = rectJson(bake.bounds);
    metadata.extra["sourceDigest"]         = bake.digest;
    metadata.extra["sourceFxId"]           = bake.nativeFxId;
    ParticleBake::Options options;
    options.framesPerSecond = fps;
    options.proceduralArtworkLastFrame =
        std::max({0, bake.end, sheet->getFrameCount() - 1});
    metadata.extra["artworkLastFrame"] = options.proceduralArtworkLastFrame;
    TRenderSettings settings = output->getRenderSettings();
    settings.m_shrinkX = settings.m_shrinkY = 1;
    settings.m_bpp                          = 32;
    // Native particle colour math is nonlinear: prepared sprites keep that
    // appearance and the cache effect converts it in a linear scene.
    settings.m_linearColorSpace = false;
    settings.m_cameraBox        = cameraPixels;
    const auto cancel = [this]() { return stopped(); };
    const auto provider = [&](int index, ParticleBake::Frame& frame,
                              QString& failure) {
      return captureFrame(sheet, source, bake.start + index, settings, options,
                          cameraDpi, capturePixels, frame, failure);
    };
    QString error;
    const int total = bake.end - bake.start + 1;
    if (ParticleBake::writePackage(
            m_package, metadata, provider, error, cancel,
            [this, total](int done, int) { progressed(std::min(done, total)); }))
      return {};
    return error.isEmpty() ? QString("The bake failed.") : error;
  }

  // One frame of the bake, as the editor's bake command captures it; with
  // custom bounds, only what touches them is kept.
  bool captureFrame(TXsheet* sheet, const TFxP& source, int time,
                    const TRenderSettings& settings,
                    const ParticleBake::Options& options,
                    const TAffine& cameraDpi, const TRectD& capturePixels,
                    ParticleBake::Frame& frame, QString& failure) {
    try {
      ParticleBakeScene::Source prepared;
      if (!ParticleBakeScene::prepare(m_scene.get(), sheet, source, time,
                                      prepared, failure))
        return false;
      TRenderSettings frameSettings(settings);
      ParticleBake::Options frameOptions(options);
      frameSettings.m_affine =
          settings.m_affine * (prepared.native ? prepared.placement : cameraDpi);
      const TRectD viewport(
          capturePixels.x0, capturePixels.y0,
          capturePixels.x0 + std::ceil(capturePixels.getLx()),
          capturePixels.y0 + std::ceil(capturePixels.getLy()));
      frameOptions.pixelDomain = capturePixels;
      frameOptions.domain      = frameSettings.m_affine.inv() * capturePixels;
      if (prepared.native && !prepared.columnEffects.empty()) {
        if (bake.customBounds) {
          // The depth effects sample the particles in another space than the
          // output's pixels, which the bounds are in.
          m_code  = "bounds_unsupported";
          failure = "Bounds are not taken for a particle node whose column "
                    "has multiplane depth effects: bake it without bounds.";
          return false;
        }
        TRenderSettings nativeSettings(frameSettings);
        TRectD nativePixels;
        if (!ParticleBakeScene::samplingRequest(prepared, time, frameSettings,
                                                viewport, nativeSettings,
                                                nativePixels, failure))
          return false;
        frameSettings            = nativeSettings;
        frameOptions.pixelDomain = nativePixels;
        frameOptions.domain      = frameSettings.m_affine.inv() * nativePixels;
      }
      if (!prepared.native) {
        frame                  = ParticleBake::Frame();
        frame.frame            = time;
        frame.domain           = frameOptions.domain;
        frame.pixelDomain      = viewport;
        frame.renderAffine     = frameSettings.m_affine;
        frame.bitsPerPixel     = frameSettings.m_bpp;
        frame.linearColorSpace = frameSettings.m_linearColorSpace;
        frame.colorSpaceGamma  = frameSettings.m_colorSpaceGamma;
        return true;
      }
      struct RenderContext {
        TRenderer renderer;
        unsigned long id;
        double frame;
        explicit RenderContext(double time)
            : renderer(1), id(TRenderer::buildRenderId()), frame(time) {
          renderer.install(id);
          renderer.declareRenderStart(id);
          renderer.declareFrameStart(frame);
        }
        ~RenderContext() {
          renderer.declareFrameEnd(frame);
          renderer.declareRenderEnd(id);
          renderer.uninstall();
        }
      } context(time);
      if (!ParticleBake::captureFrame(prepared.native.getPointer(), time,
                                      frameSettings, frameOptions, frame,
                                      failure, [this]() { return stopped(); }))
        return false;
      if (bake.customBounds) cropToBounds(frame, capturePixels);
      m_draws += int(frame.draws.size());
      return true;
    } catch (const TException& error) {
      failure = QString::fromStdWString(error.getMessage());
    } catch (const std::exception& error) {
      failure = QString::fromUtf8(error.what());
    }
    return false;
  }

  // ---------------------------------------------------------------- the export

  QString runExport() {
    ParticleCache::Sequence sequence;
    QString error;
    if (!ParticleCache::openSequence(out.source, sequence, error))
      return error;
    ParticleCache::WriteOptions options;
    options.format     = out.format;
    options.compressed = false;
    options.allowLossy = out.allowLossy;
    const auto cancel  = [this]() { return stopped(); };
    if (ParticleCache::exportFiles(
            sequence, m_package, options, error, cancel,
            [this](int done, int) { progressed(done); }))
      return {};
    if (!out.allowLossy && (error.contains("lossy", Qt::CaseInsensitive) ||
                            error.contains("preserv", Qt::CaseInsensitive)))
      m_code = "lossy_write_not_allowed";
    return error.isEmpty() ? QString("The export failed.") : error;
  }

  // ------------------------------------------------------------ verification

  // Test-only (--test-write-fault particles:verify): the written package loses
  // a frame file, so the verification that follows meets a damaged package.
  void damagePackage() const {
    const QDir frames(m_package + "/frames");
    const QStringList names =
        frames.entryList({"*.bgeo"}, QDir::Files, QDir::Name);
    if (!names.isEmpty()) QFile::remove(frames.filePath(names.first()));
  }

  void complete() {
    if (!exportsFiles() && writeFaultFires(m_context, "particles:verify"))
      damagePackage();
    std::vector<OutputFile> files = listFiles(m_package);
    if (files.empty())
      throw Error("verification_failed", "The job wrote no file.");
    qint64 bytes = 0;
    for (const OutputFile& file : files) bytes += file.bytes;
    if (!exportsFiles()) verifyBake(files);
    m_files = files;
    m_bytes = bytes;
    removeSnapshot();
    m_state        = State::Completed;
    common.endedMs = now();
  }

  void verifyBake(const std::vector<OutputFile>& files) {
    const bool manifest =
        std::any_of(files.begin(), files.end(), [](const OutputFile& file) {
          return file.name == kManifestName;
        });
    ParticleCache::Sequence sequence;
    QString error;
    if (!manifest || !ParticleCache::openSequence(m_package, sequence, error))
      throw Error("verification_failed",
                  "The baked package does not open: " + error);
    if (int(sequence.frames.size()) != bake.end - bake.start + 1)
      throw Error("verification_failed",
                  "The baked package holds another number of frames than "
                  "the bake asked for.",
                  {{"frames", int(sequence.frames.size())}});
    for (const auto& frame : sequence.frames)
      if (!QFileInfo(frame.second).isFile())
        throw Error("verification_failed",
                    "The baked package lacks a frame file.");
  }

  // ----------------------------------------------------------------- the end

  void fail(const QString& message) {
    if (terminal()) return;
    common.failure =
        QJsonObject{{"code", m_code.isEmpty() ? QString("native_error") : m_code},
                    {"phase", exportsFiles() ? "export" : "bake"},
                    {"message", message.left(2048)}};
    end(State::Failed);
  }

  void end(State state) {
    if (terminal()) return;
    m_state        = state;
    common.endedMs = now();
    m_scene.reset();
    removeEverything();
    retireUnheldResources(m_context);
    jobRegistry(m_context).publish();
  }

  // The snapshot manifest held the store entries its resources name.
  void removeSnapshot() {
    m_scene.reset();
    try {
      removeApprovedTree(m_directory + "/snapshot");
    } catch (const Error&) {
    }
    retireUnheldResources(m_context);
  }

  void removeEverything() {
    if (m_directory.isEmpty()) return;
    m_claim.release();
    try {
      removeApprovedTree(m_directory);
    } catch (const Error&) {
    }
  }

  Context& m_context;
  QString m_kind;
  qint64 m_reserved;
  QString m_directory;
  QString m_package;
  std::unique_ptr<ToonzScene> m_scene;
  // The marker stays after the worker ends, so a later worker's sweep of
  // renders/job_* removes the output of a job nobody can discard any more.
  OwnershipClaim m_claim{true};
  QElapsedTimer m_clock;
  State m_state = State::Running;
  bool m_working = false;
  std::atomic<bool> m_deadline{false};
  QString m_code;
  std::vector<OutputFile> m_files;
  qint64 m_bytes = 0;
  std::atomic<int> m_done{0};
  std::atomic<int> m_draws{0};
  std::atomic<qint64> m_interruptMs{-1};
  std::atomic<bool> m_interrupted{false};
};

// --- submission ---------------------------------------------------------------

// The lane, retention and storage checks every render-lane job passes before
// anything is created.
void requireRenderLane(Context& context, qint64 reserved) {
  JobRegistry& registry = jobRegistry(context);
  const QString active  = registry.active(JobLane::Render);
  if (!active.isEmpty())
    throw Error("render_busy",
                "Wait for the active render or export job " + active +
                    " to finish or cancel it.",
                {{"job_id", active}});
  if (registry.retained(JobLane::Render) >= JobsPerLane)
    throw Error("render_limit", retentionMessage(JobLane::Render),
                retentionDetails(context, JobLane::Render));
  if (registry.reservedBytes(JobLane::Render) + reserved >
      context.renderStorageBudget)
    throw Error("render_limit",
                "This worker has reached its render output storage limit. "
                "Release finished jobs with job.discard, then try again.");
  if (context.renderFreeSpaceChecked &&
      QStorageInfo(context.workspace()).bytesAvailable() <
          reserved + kFreeSpaceMargin)
    throw Error("render_limit",
                "The workspace volume has too little free space for this "
                "job.");
}

// The particle node and its effect a handle names, in the top sheet.
struct Node final {
  TZeraryColumnFx* wrapper = nullptr;
  TFx* effect              = nullptr;
};

Node particleNode(Document& document, const QString& handle) {
  TFx* fx  = automationOwnedFx(document, handle);
  auto* wrapper = dynamic_cast<TZeraryColumnFx*>(fx);
  TFx* effect   = wrapper ? wrapper->getZeraryFx() : nullptr;
  if (!effect || effect->getFxType() != kParticlesType)
    throw Error("UNSUPPORTED_FX",
                "Only a particle generator (STD_particlesFx) of the top sheet "
                "can be baked.",
                {{"fx_id", handle}});
  automationRequireProfileFx(effect);
  return {wrapper, effect};
}

QJsonValue submitBake(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  const Node node    = particleNode(document, requiredString(params, "fx_id"));
  Bake bake;
  bake.fxId        = requiredString(params, "fx_id");
  bake.nativeFxId  = QString::fromStdWString(node.effect->getFxId());
  bake.start       = integerParam(params, "start_frame", 0, 1000000, 0);
  bake.end         = integerParam(params, "end_frame", 0, 1000000, 0);
  bake.width       = integerParam(params, "width", 1, 2048, 0);
  bake.height      = integerParam(params, "height", 1, 2048, 0);
  bake.columnIndex = node.wrapper->getColumnIndex();
  readBounds(params, bake);
  if (bake.end < bake.start)
    throw Error("INVALID_PARAMS", "end_frame must not precede start_frame.",
                {{"field", "end_frame"}});
  const int frames = bake.end - bake.start + 1;
  if (frames > kParticleBakeMaximumFrames)
    throw Error("RESOURCE_LIMIT", "A bake holds at most 120 whole frames.",
                {{"limit", kParticleBakeMaximumFrames}, {"value", frames}});
  preflightAutomationParticleNode(document, node.wrapper, bake.width,
                                  bake.height, bake.start, bake.end);
  bake.digest =
      automationParticleSourceDigest(document.scene->getXsheet(), node.effect);
  requireRenderLane(context, kBakeReserveBytes);
  auto job = std::make_shared<CacheJob>(context, "particle_bake", document,
                                        kBakeReserveBytes);
  job->bake = bake;
  QJsonObject request = params;
  request.remove("operation_id");
  request.remove("expected_revision");
  job->common.request = request;
  context.markMutationStarted();
  try {
    job->prepare(document);
  } catch (...) {
    job->abandon();
    if (!QFileInfo::exists(job->directory())) context.resetMutationStarted();
    throw;
  }
  jobRegistry(context).add(job);
  // The job's record is published now so that a poll or a cancel is answered
  // from it while the job runs on its own thread.
  jobRegistry(context).publish();
  job->start();
  return job->record();
}

const Resource& cacheResource(Document& document, const QString& id) {
  const Resource* resource = automationDocumentResource(document, id);
  if (!resource)
    throw Error("invalid_handle", "No resource of this document has that id.",
                {{"resource_id", id}});
  if (resource->kind != "particle_cache")
    throw Error("invalid_handle", "The resource is not a particle cache.",
                {{"resource_id", id}, {"kind", resource->kind}});
  return *resource;
}

QJsonValue submitExport(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  const Resource& resource =
      cacheResource(document, requiredString(params, "resource_id"));
  Export out;
  out.resourceId = resource.id;
  out.source     = automationResourcePath(document, resource);
  out.format     = requiredString(params, "format");
  out.allowLossy = params.value("allow_lossy").toBool(false);
  out.frames     = resource.frames;
  bool writable  = false;
  QStringList installed;
  for (const ParticleCache::FormatCapability& capability :
       ParticleCache::capabilities())
    if (capability.writable) {
      installed.append(capability.extension);
      writable = writable || capability.extension == out.format;
    }
  if (!writable)
    throw Error("unsupported_format",
                "The installed particle writers do not write this format.",
                {{"format", out.format}, {"formats", QJsonArray::fromStringList(installed)}});
  if (out.format == "rib" && !out.allowLossy)
    throw Error("lossy_write_not_allowed",
                "RenderMan points keep no attribute a reader can verify: "
                "pass allow_lossy to write them.",
                {{"format", out.format}});
  requireRenderLane(context, kExportReserveBytes);
  auto job = std::make_shared<CacheJob>(context, "particle_export", document,
                                        kExportReserveBytes);
  job->out = out;
  QJsonObject request = params;
  request.remove("operation_id");
  request.remove("expected_revision");
  job->common.request = request;
  context.markMutationStarted();
  try {
    job->prepare(document);
  } catch (...) {
    job->abandon();
    if (!QFileInfo::exists(job->directory())) context.resetMutationStarted();
    throw;
  }
  jobRegistry(context).add(job);
  // The job's record is published now so that a poll or a cancel is answered
  // from it while the job runs on its own thread.
  jobRegistry(context).publish();
  job->start();
  return job->record();
}

// --- the replacement ------------------------------------------------------------

// The completed bake job `id` of this document, whose source still matches.
std::shared_ptr<CacheJob> completedBake(Context& context, Document& document,
                                        const QString& id,
                                        const QString& digest) {
  const std::shared_ptr<Job> found = jobRegistry(context).find(id);
  auto job = std::dynamic_pointer_cast<CacheJob>(found);
  if (!job || job->exportsFiles() || job->documentId() != document.id)
    throw Error("invalid_handle",
                "The job is not a particle bake of this document.",
                {{"job_id", id}});
  if (!job->completed())
    throw Error("job_not_completed", "The bake has not completed.",
                {{"job_id", id}, {"status", job->record().value("status")}});
  if (job->bake.digest != digest)
    throw Error("INVALID_PARAMS",
                "The particle node changed after the bake; bake it again.",
                {{"reason", "source_changed"},
                 {"baked_digest", job->bake.digest},
                 {"current_digest", digest}});
  return job;
}

// The cache's own effect and column node, made through fx.create.
struct Created final {
  QString handle;
  TZeraryColumnFx* wrapper = nullptr;
  TFx* effect              = nullptr;
};

Created createCache(Context& context, Document& document, const Node& node,
                    const QString& name) {
  const int frames = std::clamp(node.wrapper->getXshColumn()->getMaxFrame() + 1,
                                1, 10000);
  const QJsonObject made = executeFx(context, "fx.create",
                                     {{"document_id", document.id},
                                      {"type", kCacheType},
                                      {"name", name},
                                      {"frame_count", frames}})
                               .toObject();
  Created created;
  created.handle  = made.value("fx_id").toString();
  created.wrapper = dynamic_cast<TZeraryColumnFx*>(
      automationOwnedFx(document, created.handle));
  created.effect  = created.wrapper ? created.wrapper->getZeraryFx() : nullptr;
  if (!created.effect)
    throw Error("NATIVE_FAILURE", "The cache effect was not created.");
  return created;
}

// The cache takes the source's place in its column's stage object and its
// parent, as a copy of the column would.
void copyPlacement(TXsheet* sheet, TZeraryColumnFx* from, TZeraryColumnFx* to) {
  TStageObjectTree* tree = sheet->getStageObjectTree();
  TStageObject* source   = tree->getStageObject(
      TStageObjectId::ColumnId(from->getColumnIndex()), false);
  TStageObject* target = tree->getStageObject(
      TStageObjectId::ColumnId(to->getColumnIndex()), false);
  if (!source || !target) return;
  std::unique_ptr<TStageObjectParams> state(source->getParams());
  target->assignParams(state.get());
  target->setParent(source->getParent());
  target->setParentHandle(source->getParentHandle());
}

// Every consumer of the source reads the cache, and the Xsheet node too.
void rewire(Document& document, TZeraryColumnFx* source, TZeraryColumnFx* cache) {
  std::vector<TFxPort*> consumers;
  for (int index = 0; index < source->getOutputConnectionCount(); ++index)
    consumers.push_back(source->getOutputConnection(index));
  for (TFxPort* port : consumers) port->setFx(cache);
  FxDag* graph = document.scene->getXsheet()->getFxDag();
  if (graph->getTerminalFxs()->containsFx(source)) {
    graph->removeFromXsheet(source);
    graph->addToXsheet(cache);
  }
  if (source->getOutputConnectionCount() != 0)
    throw Error("NATIVE_FAILURE",
                "A consumer of the particle node still reads it.");
}

// The refusals a bake of the same frames would meet (artwork, ticks, sprite
// size and a singular placement), for a cache resource that came without a
// bake job: the camera size is the scene's own.
void preflightResourceReplacement(Document& document, const Node& node,
                                  const ParticleCache::Sequence& sequence,
                                  int start) {
  TCamera* camera =
      document.scene->getXsheet()->getStageObjectTree()->getCurrentCamera();
  if (!camera)
    throw Error("NATIVE_FAILURE", "The scene has no camera.");
  const int frames = std::clamp(
      sequence.metadata.lastFrame - sequence.metadata.firstFrame + 1, 1,
      MaxParticleCacheFrames);
  preflightAutomationParticleNode(document, node.wrapper, camera->getRes().lx,
                                  camera->getRes().ly, start,
                                  start + frames - 1);
}

QJsonValue replaceCache(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  const bool hasJob      = params.contains("job_id");
  const bool hasResource = params.contains("resource_id");
  if (hasJob == hasResource)
    throw Error("INVALID_PARAMS", "Give exactly one of job_id and resource_id.");
  const Node node  = particleNode(document, requiredString(params, "fx_id"));
  TXsheet* sheet   = document.scene->getXsheet();
  QString resourceId;
  QString baked;
  int start = 0;
  if (hasJob) {
    const QString digest = automationParticleSourceDigest(sheet, node.effect);
    const auto job =
        completedBake(context, document, requiredString(params, "job_id"), digest);
    preflightAutomationParticleNode(document, node.wrapper, job->bake.width,
                                    job->bake.height, job->bake.start,
                                    job->bake.end);
    QJsonObject request{{"document_id", document.id},
                        {"kind", "particle_cache"},
                        {"path", job->package()},
                        {"name", QString("particles-%1-%2-%3-%4")
                                     .arg(digest.left(16))
                                     .arg(job->bake.start)
                                     .arg(job->bake.end)
                                     .arg(captureToken(job->bake))}};
    const QJsonObject imported =
        executeResources(context, "resource.import", request).toObject();
    resourceId = imported.value("resource").toObject().value("resource_id").toString();
    start      = job->bake.start;
  } else {
    resourceId = requiredString(params, "resource_id");
  }
  const Resource& resource = cacheResource(document, resourceId);
  ParticleCache::Sequence sequence;
  QString error;
  if (!ParticleCache::openSequence(automationResourcePath(document, resource),
                                   sequence, error))
    throw Error("invalid_package", "The cache package does not open: " + error,
                {{"resource_id", resourceId}});
  if (!hasJob) {
    start = sequence.metadata.extra.value("sceneStartFrame").toInt(0);
    preflightResourceReplacement(document, node, sequence, start);
  }
  const Created cache = createCache(
      context, document, node,
      "Cache of " + QString::fromStdWString(node.effect->getName()).left(200));
  setString(cache.effect, "cacheFile", automationResourcePath(document, resource));
  setString(cache.effect, "mappingJson",
            QString::fromUtf8(QJsonDocument(ParticleCache::mappingToJson(
                                                sequence.mapping))
                                  .toJson(QJsonDocument::Compact)));
  setNumber(cache.effect, "startFrame", start);
  setNumber(cache.effect, "sceneFps",
            document.scene->getProperties()->getOutputProperties()->getFrameRate());
  if (sequence.metadata.extra.value("sizeSemantics").toString() ==
      "artwork-scale")
    setMenu(cache.effect, "sizeMode", 1);
  const AutomationParticleArtwork artwork = automationParticleArtwork(node.effect);
  if (artwork.column)
    executeFx(context, "fx.connect",
              {{"document_id", document.id},
               {"fx_id", cache.handle},
               {"port", "Artwork1"},
               {"source_fx_id", document.idForFx(artwork.column)}});
  copyPlacement(sheet, node.wrapper, cache.wrapper);
  rewire(document, node.wrapper, cache.wrapper);
  executeFx(context, "fx.enabled.set",
            {{"document_id", document.id},
             {"fx_id", requiredString(params, "fx_id")},
             {"enabled", false}});
  return QJsonObject{{"cache_fx_id", cache.handle},
                     {"source_fx_id", requiredString(params, "fx_id")},
                     {"resource_id", resourceId},
                     {"source_enabled", false}};
}

QJsonObject jobStartTool(const char* name, const char* description,
                         QJsonObject properties, QJsonArray required) {
  return operation(name, description, properties, required, true);
}

}  // namespace

QString automationParticleSourceDigest(TXsheet* sheet, TFx* effect) {
  QCryptographicHash hash(QCryptographicHash::Sha256);
  addText(hash, QString::fromStdString(effect->getFxType()));
  addNumber(hash, effect->getFxVersion());
  TParamContainer* params = effect->getParams();
  for (int index = 0; index < params->getParamCount(); ++index) {
    const TParamVar* entry = params->getParamVar(index);
    if (entry->isObsolete()) continue;
    addText(hash, QString::fromStdString(entry->getName()));
    addParameter(hash, entry->getParam(), 0);
  }
  const AutomationParticleArtwork artwork = automationParticleArtwork(effect);
  addText(hash, artwork.reason);
  if (artwork.column) addArtwork(hash, sheet, artwork);
  return QString::fromLatin1(hash.result().toHex());
}

std::optional<AutomationParticleStale> automationParticleCacheStale(TFx* cache) {
  auto* zerary             = dynamic_cast<TZeraryFx*>(cache);
  TZeraryColumnFx* wrapper = zerary ? zerary->getColumnFx() : nullptr;
  TXshColumn* column       = wrapper ? wrapper->getXshColumn() : nullptr;
  TXsheet* sheet           = column ? column->getXsheet() : nullptr;
  if (!sheet) return std::nullopt;
  const QJsonObject source =
      automationResourceSummaryAt(stringValue(cache, "cacheFile"))
          .value("source")
          .toObject();
  const QString baked  = source.value("digest").toString();
  const QString nativeId = source.value("fx_id").toString();
  if (baked.isEmpty() || nativeId.isEmpty()) return std::nullopt;
  for (TZeraryColumnFx* candidate : particleColumns(sheet)) {
    TFx* effect = candidate->getZeraryFx();
    if (QString::fromStdWString(effect->getFxId()) != nativeId) continue;
    const QString current = automationParticleSourceDigest(sheet, effect);
    if (current == baked) return std::nullopt;
    return AutomationParticleStale{candidate, nativeId, baked, current};
  }
  return std::nullopt;
}

QJsonArray automationFxParticleCacheDiagnostics(TFx* fx) {
  const auto stale = automationParticleCacheStale(fx);
  if (!stale) return {};
  return {QJsonObject{
      {"code", "PARTICLE_CACHE_STALE"},
      {"source_native_fx_id", stale->sourceFxId},
      {"baked_digest", stale->bakedDigest},
      {"current_digest", stale->currentDigest},
      {"message",
       "The particle node this cache was baked from has changed; every "
       "render of this cache is refused. Bake and replace it again, or "
       "remove the cache."}}};
}

std::optional<RenderedOutput> particleExportOutput(const Job& job) {
  const auto* cache = dynamic_cast<const CacheJob*>(&job);
  if (!cache || !cache->exportsFiles()) return std::nullopt;
  return cache->rendered();
}

QJsonArray particleOperations() {
  const QJsonObject handle{
      {"type", "string"}, {"minLength", 1}, {"maxLength", 128}};
  const QJsonObject resourceId{{"type", "string"},
                               {"pattern", "^res_[0-9a-f]{32}$"}};
  const auto frame = [](int maximum) {
    return QJsonObject{
        {"type", "integer"}, {"minimum", 0}, {"maximum", maximum}};
  };
  const auto size = QJsonObject{
      {"type", "integer"}, {"minimum", 1}, {"maximum", 2048}};
  const QJsonObject coordinate{{"type", "number"},
                               {"minimum", -kMaximumBoundsCoordinate},
                               {"maximum", kMaximumBoundsCoordinate}};
  const QJsonObject bounds{
      {"type", "object"},
      {"additionalProperties", false},
      {"properties", QJsonObject{{"x0", coordinate},
                                 {"y0", coordinate},
                                 {"x1", coordinate},
                                 {"y1", coordinate}}},
      {"required", QJsonArray{"x0", "y0", "x1", "y1"}}};
  QJsonArray catalog;
  catalog.append(jobStartTool(
      "particles.bake.submit",
      "Bake an admitted particle node over whole frames into a cache package "
      "in the job's own directory. width and height are the camera's size in "
      "pixels. The bake captures the camera frame and keeps every sprite, "
      "unless bounds (x0, y0, x1, y1 in the camera's pixels at that size, "
      "origin at the camera's centre, y up) are given: then it keeps only "
      "the sprites that overlap them and the particles in them, and the job "
      "and the package record them. Does not change the document.",
      {{"document_id", handle},
       {"fx_id", handle},
       {"start_frame", frame(1000000)},
       {"end_frame", frame(1000000)},
       {"width", size},
       {"height", size},
       {"bounds", bounds}},
      {"document_id", "fx_id", "start_frame", "end_frame", "width", "height"}));
  catalog.append(operation(
      "particles.cache.replace",
      "Insert a particle cache effect in place of a particle node: from a "
      "completed bake job or a particle_cache resource. One revision. Refused "
      "with fx_preflight_failed where a bake of the node would be, as when "
      "its placement is singular.",
      {{"document_id", handle},
       {"fx_id", handle},
       {"job_id", handle},
       {"resource_id", resourceId}},
      {"document_id", "fx_id"}, true));
  catalog.append(jobStartTool(
      "particles.cache.export",
      "Write a particle cache resource to another format through the "
      "installed Partio writers, into the job's own directory.",
      {{"document_id", handle},
       {"resource_id", resourceId},
       {"format", QJsonObject{{"type", "string"},
                              {"enum", QJsonArray{"bgeo", "geo", "pdb", "ptc",
                                                  "prt", "pda", "pdc", "bin",
                                                  "rib"}}}},
       {"allow_lossy", QJsonObject{{"type", "boolean"}}}},
      {"document_id", "resource_id", "format"}));
  return catalog;
}

QJsonValue executeParticles(Context& context, const QString& method,
                            const QJsonObject& params) {
  if (method == "particles.bake.submit") return submitBake(context, params);
  if (method == "particles.cache.replace") return replaceCache(context, params);
  if (method == "particles.cache.export") return submitExport(context, params);
  throw Error("unknown_method", "Unknown particle operation: " + method);
}

}  // namespace GroundzeroAutomation
