#include "automation_export.h"

#include "automation_files.h"
#include "automation_jobs.h"
#include "automation_live_protocol.h"
#include "automation_ownership.h"
#include "automation_package.h"
#include "automation_render_profile.h"
#include "automation_sandbox.h"
#include "automation_shared_parse.h"
#include "exportlevelcommand.h"

#include "texception.h"
#include "timage_io.h"
#include "trasterimage.h"
#include "trop.h"
#include "toonz/levelproperties.h"
#include "toonz/levelset.h"
#include "toonz/lottieexporter.h"
#include "toonz/sceneproperties.h"
#include "toonz/tcamera.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjectid.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/txsheet.h"
#include "toutputproperties.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QStorageInfo>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <vector>

namespace GroundzeroAutomation {
namespace {

// The limits of one export (contract w7-recovery-export section 4): the
// animation parsed back at most 64 MiB, the files together at most 256 MiB.
constexpr int MaxExportImages              = 120;
constexpr int MaxExportLayers              = 4096;
constexpr int MaxTargets                   = 64;
constexpr int PollMs                       = 20;
constexpr qint64 MaxExportJsonBytes        = 64LL * 1024 * 1024;
constexpr qint64 MaxExportBytes            = 256LL * 1024 * 1024;
constexpr qint64 SnapshotReserveBytes      = PackageMaxBytes;
constexpr qint64 ExportFreeSpaceMargin     = 64LL * 1024 * 1024;
constexpr qint64 MaxRequestBytes           = 64 * 1024;
constexpr char AnimationName[]             = "animation.json";
constexpr char ImagesFolder[]              = "images";
constexpr char DataUriPrefix[]             = "data:image/png;base64,";
const QByteArray PngSignature("\x89PNG\r\n\x1a\n", 8);

const QStringList& checkNames() {
  static const QStringList names{"range", "size", "lane", "retention",
                                 "storage"};
  return names;
}

QString sha256Hex(const QByteArray& bytes) {
  return QString::fromLatin1(
      QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

[[noreturn]] void invalid(const QString& message, const QString& field) {
  throw Error("invalid_params", message, {{"field", field}});
}

// ------------------------------------------------------------------ request

struct Request final {
  int start    = 0;
  int end      = 0;
  bool embed   = true;
  QString name = "animation";
};

Request readRequest(const QJsonObject& params, int sceneFrames) {
  Request request;
  request.start = integerParam(params, "start_frame", 0, 1000000, 0);
  request.end =
      integerParam(params, "end_frame", 0, 1000000, std::max(0, sceneFrames - 1));
  const QJsonObject options = params.value("options").toObject();
  const QString images      = options.value("images").toString("embed");
  if (images != "embed" && images != "files")
    invalid("options.images is embed or files.", "options.images");
  request.embed = images == "embed";
  request.name  = options.value("name").toString("animation");
  if (request.name.isEmpty() || request.name.size() > 128)
    invalid("options.name has 1 to 128 characters.", "options.name");
  return request;
}

// What the frame range and the format ask for, apart from the checks.
QString rangeProblem(const Request& request, int sceneFrames) {
  if (sceneFrames <= 0) return "The scene has no frames.";
  if (request.start > request.end)
    return "start_frame is after end_frame.";
  if (request.end >= sceneFrames)
    return QString("end_frame is past the last frame (%1).")
        .arg(sceneFrames - 1);
  return QString();
}

// ----------------------------------------------------------- losses as rows

const char* treatmentText(const LottieExport::Loss& loss) {
  return loss.m_approximated ? "approximated" : "omitted";
}

QString targetKey(const LottieExport::LossTarget& target) {
  if (target.m_object != TStageObjectId::NoneId)
    return QString::fromStdString(target.m_object.toString());
  return "level:" + QString::fromStdWString(target.m_level);
}

// A loss as the helper reports it and the worker compares it: the code, its
// treatment, how often it was met and the keys of its first targets.
QJsonObject keyedRow(const LottieExport::Loss& loss) {
  QJsonArray keys;
  for (size_t index = 0;
       index < loss.m_targets.size() && index < size_t(MaxTargets); ++index)
    keys.append(targetKey(loss.m_targets[index]));
  return {{"code", loss.m_code},
          {"treatment", treatmentText(loss)},
          {"count", loss.m_count},
          {"total_targets", int(loss.m_targets.size())},
          {"targets", keys}};
}

QJsonArray keyedRows(const std::vector<LottieExport::Loss>& losses) {
  QJsonArray rows;
  for (const LottieExport::Loss& loss : losses) rows.append(keyedRow(loss));
  return rows;
}

// The handle of what a loss names in the document: a column, another stage
// object or a level; empty when the document no longer holds it.
QString targetHandle(Document& document, TXsheet* sheet,
                     const LottieExport::LossTarget& target) {
  if (target.m_object != TStageObjectId::NoneId) {
    if (target.m_object.isColumn()) {
      TXshColumn* column = sheet->getColumn(target.m_object.getIndex());
      return column ? document.idForColumn(column) : QString();
    }
    TStageObject* object =
        sheet->getStageObjectTree()->getStageObject(target.m_object, false);
    return object ? document.idForObject(object) : QString();
  }
  TXshLevel* level = document.scene->getLevelSet()->getLevel(target.m_level);
  return level ? document.idForLevel(level) : QString();
}

QJsonObject handleRow(Document& document, TXsheet* sheet,
                      const LottieExport::Loss& loss) {
  QJsonArray handles;
  for (const LottieExport::LossTarget& target : loss.m_targets) {
    if (handles.size() >= MaxTargets) break;
    const QString handle = targetHandle(document, sheet, target);
    if (!handle.isEmpty()) handles.append(handle);
  }
  return {{"code", loss.m_code},
          {"treatment", treatmentText(loss)},
          {"count", loss.m_count},
          {"targets", handles},
          {"total_targets", int(loss.m_targets.size())}};
}

QJsonArray handleRows(Document& document, TXsheet* sheet,
                      const std::vector<LottieExport::Loss>& losses) {
  QJsonArray rows;
  for (const LottieExport::Loss& loss : losses)
    rows.append(handleRow(document, sheet, loss));
  return rows;
}

// The codes of the losses that name a stage object.
QJsonArray codesNaming(const std::vector<LottieExport::Loss>& losses,
                       const TStageObjectId& object) {
  QJsonArray codes;
  for (const LottieExport::Loss& loss : losses)
    for (const LottieExport::LossTarget& target : loss.m_targets)
      if (target.m_object == object) {
        codes.append(loss.m_code);
        break;
      }
  return codes;
}

// ---------------------------------------------------------------------- plan

// Everything a request asks for, resolved against one revision of a document:
// the exporter's classification (a dry run), what each column becomes, the
// estimate and the digest export.submit quotes.
struct Plan final {
  Request request;
  double frameRate = 24;
  int width        = 0;
  int height       = 0;
  int sceneFrames  = 0;
  QString problem;
  LottieExport::Result result;
  qint64 animationBytes = 0;
  qint64 estimateBytes  = 0;
  int files             = 0;
  QJsonArray columns;
  QJsonObject camera;
  QJsonArray losses;
  QString digest;

  int frames() const { return request.end - request.start + 1; }
  bool embedded() const { return request.embed; }
};

// How a column's drawings in the range are exported, in the order met.
QJsonArray columnRepresentations(TXshColumn* column, const Request& request) {
  QStringList kinds;
  const auto add = [&kinds](const char* kind) {
    if (!kinds.contains(kind)) kinds.append(kind);
  };
  if (column->getColumnType() != TXshColumn::eLevelType || column->isMask()) {
    add("omitted");
    return QJsonArray::fromStringList(kinds);
  }
  TXshLevelColumn* levelColumn = column->getLevelColumn();
  if (!levelColumn) return {};
  for (int row = request.start; row <= request.end; ++row) {
    const TXshCell cell = levelColumn->getRemappedCell(row);
    TXshLevel* level    = cell.m_level.getPointer();
    if (!level) continue;
    if (level->getChildLevel()) {
      add("precomposition");
      continue;
    }
    TXshSimpleLevel* simple = level->getSimpleLevel();
    if (!simple) continue;
    switch (simple->getType()) {
    case PLI_XSHLEVEL:
      add("editable_vector");
      break;
    case TZP_XSHLEVEL:
    case OVL_XSHLEVEL:
      add(request.embed ? "embedded_raster" : "raster_files");
      break;
    default:
      add("omitted");
      break;
    }
  }
  return QJsonArray::fromStringList(kinds);
}

QJsonArray representationRows(Document& document, TXsheet* sheet,
                              const Request& request,
                              const std::vector<LottieExport::Loss>& losses) {
  QJsonArray rows;
  for (int index = 0; index < sheet->getColumnCount(); ++index) {
    TXshColumn* column = sheet->getColumn(index);
    if (!column || column->isEmpty() || !column->isPreviewVisible()) continue;
    const QJsonArray kinds = columnRepresentations(column, request);
    if (kinds.isEmpty()) continue;
    const TStageObjectId id = TStageObjectId::ColumnId(index);
    rows.append(QJsonObject{
        {"column_id", document.idForColumn(column)},
        {"name", QString::fromStdString(sheet->getStageObject(id)->getName())},
        {"representations", kinds},
        {"losses", codesNaming(losses, id)}});
  }
  return rows;
}

QJsonObject cameraRow(Document& document, TXsheet* sheet, const Plan& plan,
                      const std::vector<LottieExport::Loss>& losses) {
  TStageObjectTree* tree      = sheet->getStageObjectTree();
  const TStageObjectId camera = tree->getCurrentCameraId();
  TStageObject* object        = tree->getStageObject(camera, false);
  return {{"object_id", object ? QJsonValue(document.idForObject(object))
                               : QJsonValue()},
          {"representation", "composition"},
          {"width", plan.width},
          {"height", plan.height},
          {"losses", codesNaming(losses, camera)}};
}

qint64 base64Bytes(qint64 bytes) { return (bytes + 2) / 3 * 4; }

// SHA-256 of what a plan decides, over the revision it was made for: the
// request, the resolved range, what each column becomes, the losses with
// their targets and the estimate.
QString planDigest(const QString& revision, const Plan& plan) {
  const QJsonObject canonical{
      {"format", "lottie"},
      {"source_revision", revision},
      {"start_frame", plan.request.start},
      {"end_frame", plan.request.end},
      {"images", plan.request.embed ? "embed" : "files"},
      {"name", plan.request.name},
      {"frame_rate", plan.frameRate},
      {"width", plan.width},
      {"height", plan.height},
      {"columns", plan.columns},
      {"losses", plan.losses},
      {"layers", plan.result.m_contentLayers},
      {"files", plan.files},
      {"bytes", double(plan.estimateBytes)}};
  return "plan:" +
         sha256Hex(QJsonDocument(canonical).toJson(QJsonDocument::Compact));
}

void classify(Document& document, Plan& plan) {
  TXsheet* sheet = document.scene->getXsheet();
  plan.sceneFrames = sheet->getFrameCount();
  plan.frameRate =
      document.scene->getProperties()->getOutputProperties()->getFrameRate();
  if (TCamera* camera = sheet->getStageObjectTree()->getCurrentCamera()) {
    plan.width  = camera->getRes().lx;
    plan.height = camera->getRes().ly;
  }
  plan.problem = rangeProblem(plan.request, plan.sceneFrames);
  if (plan.problem.isEmpty()) {
    LottieExport::Options options;
    options.m_r0           = plan.request.start;
    options.m_r1           = plan.request.end;
    options.m_frameRate    = plan.frameRate;
    options.m_name         = plan.request.name;
    options.m_embedImages  = plan.request.embed;
    options.m_imagesFolder = QString(ImagesFolder) + "/";
    options.m_dryRun       = true;
    plan.result            = LottieExport::exportXsheet(sheet, options);
    plan.animationBytes    = QJsonDocument(plan.result.m_animation)
                              .toJson(QJsonDocument::Compact)
                              .size();
    const qint64 pixels = plan.result.m_rasterBytes;
    plan.estimateBytes =
        plan.animationBytes + (plan.embedded() ? base64Bytes(pixels) : pixels);
    plan.files = 1 + (plan.embedded() ? 0 : plan.result.m_imageCount);
    plan.columns =
        representationRows(document, sheet, plan.request, plan.result.m_losses);
  }
  plan.losses = handleRows(document, sheet, plan.result.m_losses);
  plan.camera = cameraRow(document, sheet, plan, plan.result.m_losses);
}

Plan makePlan(Document& document, const QJsonObject& params) {
  Plan plan;
  plan.request = readRequest(params, document.scene->getXsheet()->getFrameCount());
  classify(document, plan);
  plan.digest = planDigest(document.revisionText(), plan);
  return plan;
}

// The checks of an export, in their reporting order.
PreflightChecks runChecks(Context& context, const Plan& plan) {
  PreflightChecks checks(checkNames());
  if (!plan.problem.isEmpty())
    checks.fail("range", "invalid_params", plan.problem);
  else if (plan.result.m_contentLayers == 0)
    checks.fail("range", "invalid_params",
                "No column holds anything the exporter can write in this "
                "range.");
  else
    checks.pass("range");

  const qint64 inJson =
      plan.animationBytes + (plan.embedded() ? base64Bytes(plan.result.m_rasterBytes) : 0);
  if (!plan.problem.isEmpty())
    checks.unknown("size", "The range check failed.");
  else if (plan.result.m_imageCount > MaxExportImages)
    checks.fail("size", "resource_limit",
                QString("The range holds %1 raster drawings; an export holds "
                        "at most %2.")
                    .arg(plan.result.m_imageCount)
                    .arg(MaxExportImages));
  else if (plan.result.m_contentLayers > MaxExportLayers)
    checks.fail("size", "resource_limit",
                QString("The range exports %1 layers; an export holds at "
                        "most %2.")
                    .arg(plan.result.m_contentLayers)
                    .arg(MaxExportLayers));
  else if (inJson > MaxExportJsonBytes)
    checks.fail("size", "resource_limit",
                "The animation would exceed 64 MiB; use options.images files "
                "or a shorter range.");
  else if (plan.estimateBytes > MaxExportBytes)
    checks.fail("size", "resource_limit",
                "The export would exceed 256 MiB; use a shorter range.");
  else
    checks.pass("size");

  JobRegistry& registry = jobRegistry(context);
  const QString active  = registry.active(JobLane::Render);
  if (!active.isEmpty())
    checks.fail("lane", "render_busy",
                "Wait for the active render or export job " + active +
                    " to finish or cancel it.");
  else
    checks.pass("lane");

  if (registry.retained(JobLane::Render) >= JobsPerLane)
    checks.fail("retention", "render_limit",
                retentionMessage(JobLane::Render));
  else
    checks.pass("retention");

  const qint64 needed = SnapshotReserveBytes + plan.estimateBytes;
  if (registry.reservedBytes(JobLane::Render) + needed >
      context.renderStorageBudget)
    checks.fail("storage", "render_limit",
                "This worker has reached its render output storage limit. "
                "Release finished jobs with job.discard, then try again.");
  else if (context.renderFreeSpaceChecked &&
           QStorageInfo(context.workspace()).bytesAvailable() <
               needed + ExportFreeSpaceMargin)
    checks.fail("storage", "render_limit",
                "The workspace volume has too little free space for this "
                "export.");
  else
    checks.pass("storage");
  return checks;
}

QJsonObject estimateObject(const Plan& plan) {
  return {{"layers", plan.result.m_contentLayers},
          {"files", plan.files},
          {"bytes", double(plan.estimateBytes)}};
}

QJsonObject compositionObject(const Plan& plan) {
  return {{"width", plan.width},
          {"height", plan.height},
          {"frame_rate", plan.frameRate},
          {"start_frame", plan.request.start},
          {"end_frame", plan.request.end},
          {"frames", std::max(0, plan.frames())}};
}

QJsonArray possibleLosses(const Plan& plan) {
  if (plan.result.m_imageCount == 0) return {};
  return {QJsonObject{
      {"code", "raster_render_failed"},
      {"reason", "a raster drawing the renderer cannot produce is left out; "
                 "list the code in accept_losses to export anyway"}}};
}

QJsonObject optionsObject(const Plan& plan) {
  return {{"images", plan.request.embed ? "embed" : "files"},
          {"name", plan.request.name}};
}

QJsonValue preflight(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  if (requiredString(params, "expected_revision") != document.revisionText())
    throw Error(
        "stale_revision",
        "The document changed; inspect it before an export preflight.",
        {{"document_id", document.id}, {"revision", document.revisionText()}});
  requiredString(params, "format");
  const Plan plan              = makePlan(document, params);
  const PreflightChecks checks = runChecks(context, plan);
  const QJsonValue failure     = checks.firstFailure();
  return QJsonObject{
      {"format", "lottie"},
      {"ready", failure.isNull()},
      {"first_failure", failure},
      {"checks", checks.report()},
      {"source_revision", document.revisionText()},
      {"options", optionsObject(plan)},
      {"composition", compositionObject(plan)},
      {"camera", plan.camera},
      {"representation", plan.columns},
      {"losses", plan.losses},
      {"possible_losses", possibleLosses(plan)},
      {"estimate", estimateObject(plan)},
      {"flattened_alternative",
       QJsonObject{{"tool", "render.submit"},
                   {"profiles", QJsonArray::fromStringList(profileNames())}}},
      {"plan_digest", plan.digest}};
}

// ----------------------------------------------------------------------- job

enum class State {
  Preparing,
  Running,
  Finalizing,
  Completed,
  Failed,
  Canceled,
  DeadlineExceeded
};

QString stateText(State state) {
  switch (state) {
  case State::Preparing:
    return "preparing";
  case State::Running:
    return "running";
  case State::Finalizing:
    return "finalizing";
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

struct OutputFile final {
  QString name;  // relative to the job's output directory
  QString path;  // absolute
  QString role;  // animation or image
  QString mediaType;
  qint64 bytes = 0;
  QString sha256;
};

// What a verification refuses: the job fails with this code, phase verify and
// cause unverified.
struct Unverified final {
  QString code;
  QString message;
};

[[noreturn]] void unverified(const QString& message) {
  throw Unverified{"export_verification_failed", message};
}

bool isRegularName(const QString& name, const QRegularExpression& pattern) {
  return pattern.match(name).hasMatch();
}

// One structured_export job: a verified snapshot of the document is exported
// by a contained helper process into <job>/work/output, and the output is
// verified (the animation parsed back, every referenced image present, layer
// count, span, composition size and losses equal to the plan's) before the job
// completes. A failed or canceled job leaves nothing.
class ExportJob final : public Job,
                        public std::enable_shared_from_this<ExportJob> {
public:
  ExportJob(Context& context, Document& document, const Plan& plan,
            QStringList accepted, int deadlineMs)
      : m_context(context)
      , m_accepted(std::move(accepted))
      , m_request(plan.request)
      , m_frameRate(plan.frameRate)
      , m_width(plan.width)
      , m_height(plan.height)
      , m_frames(plan.frames())
      , m_planLayers(plan.result.m_contentLayers)
      , m_planFiles(plan.files)
      , m_planDigest(plan.digest)
      , m_planLosses(plan.result.m_losses)
      , m_lossRows(plan.losses)
      , m_deadlineMs(deadlineMs)
      , m_reserved(std::min<qint64>(SnapshotReserveBytes + plan.estimateBytes,
                                    SnapshotReserveBytes + MaxExportBytes)) {
    JobRegistry& registry    = jobRegistry(context);
    common.id                = registry.newJobId();
    common.kind              = "structured_export";
    common.lane              = JobLane::Render;
    common.documentId        = document.id;
    common.revision          = document.revisionText();
    common.submittedMs       = registry.elapsedMs();
    common.sourceFingerprint = QString();
  }

  JobCommon common;

  QString id() const override { return common.id; }
  JobLane lane() const override { return JobLane::Render; }
  QString documentId() const override { return common.documentId; }
  bool terminal() const override {
    return m_state == State::Completed || m_state == State::Failed ||
           m_state == State::Canceled || m_state == State::DeadlineExceeded;
  }
  qint64 reservedBytes() const override {
    return m_state == State::Completed ? m_bytes : m_reserved;
  }
  const QString& directory() const { return m_directory; }

  // Creates the job's private directory, writes the snapshot and the request,
  // and starts the helper. Nothing stays when it throws.
  void prepare(Document& document) {
    try {
      m_directory = m_context.resolvePath(
          m_context.workspace() + "/renders/" + common.id, true);
    } catch (const Error&) {
      throw Error("render_output_failed",
                  "The worker's private render output folder is unavailable.");
    }
    m_work   = m_directory + "/work";
    m_output = m_work + "/output";
    if (QFileInfo::exists(m_directory) ||
        !QDir().mkpath(m_work + "/snapshot"))
      throw Error("render_output_failed",
                  "A new private export directory could not be created.");
    if (!m_claim.acquire(m_directory))
      throw Error("render_output_failed",
                  "A new private export directory could not be claimed.");
    common.snapshotManifest =
        writeAutomationSnapshot(m_context, document, m_work + "/snapshot");
    writeRequest();
    m_helper = std::make_unique<ParseHelperRun>(m_context, m_work,
                                                "lottie_export");
    m_state = State::Running;
  }

  // Removes what a job that did not start left behind.
  void abandon() {
    m_helper.reset();
    removeEverything();
  }

  void start() {
    common.startedMs = now();
    m_clock.start();
    schedule();
  }

  void cancel() override {
    if (!common.cancelRequested) {
      const qint64 asked     = m_interruptMs.load();
      common.cancelRequested = true;
      common.cancelMs        = asked >= 0 ? asked : now();
    }
    if (!terminal()) end(State::Canceled);
  }

  void interrupt(qint64 requestedMs) override {
    qint64 unset = -1;
    m_interruptMs.compare_exchange_strong(unset, requestedMs);
    m_interrupted = true;
  }

  QJsonObject record() const override {
    const QJsonObject limits{{"deadline_ms", m_deadlineMs},
                             {"storage_reserved_bytes", double(m_reserved)},
                             {"cancel_grace_ms", CancelGraceMs}};
    const bool done = m_state == State::Completed;
    const QJsonObject progress{{"unit", "files"},
                               {"done", done ? int(m_files.size()) : 0},
                               {"total", done ? int(m_files.size()) : m_planFiles}};
    const QJsonObject outputs{
        {"directory", m_directory.isEmpty()
                          ? QJsonValue()
                          : QJsonValue(QDir(m_context.workspace())
                                           .relativeFilePath(m_directory))},
        {"artifact_count", 0},
        {"result_rows", done ? int(m_files.size()) : 0}};
    QJsonObject result = commonRecord(m_context, common, stateText(m_state),
                                      terminal(), limits, progress, outputs);
    const auto when = [done](const QJsonValue& value) {
      return done ? value : QJsonValue();
    };
    result.insert(
        "export",
        QJsonObject{{"format", "lottie"},
                    {"plan_digest", m_planDigest},
                    {"start_frame", m_request.start},
                    {"end_frame", m_request.end},
                    {"frame_rate", m_frameRate},
                    {"width", m_width},
                    {"height", m_height},
                    {"content_layers", when(m_contentLayers)},
                    {"editable_layers", when(m_editableLayers)},
                    {"files", when(int(m_files.size()))},
                    {"bytes", when(double(m_bytes))},
                    {"losses_applied", when(int(m_lossRows.size()))}});
    return result;
  }

  QJsonValue result(Context&, const QJsonObject& params) override {
    if (m_state != State::Completed)
      throw Error("result_unavailable",
                  "An export job has a result only once it completed.",
                  {{"status", stateText(m_state)}});
    const int offset = integerParam(params, "offset", 0, 65536, 0);
    const int limit  = integerParam(params, "limit", 1, 256, 64);
    if (offset > int(m_files.size()))
      throw Error("invalid_params", "offset exceeds files_total.",
                  {{"files_total", int(m_files.size())}});
    QJsonArray page;
    const int end = std::min(offset + limit, int(m_files.size()));
    for (int index = offset; index < end; ++index)
      page.append(fileRow(m_files[index]));
    return QJsonObject{
        {"job_id", common.id},
        {"kind", "structured_export"},
        {"status", "completed"},
        {"format", "lottie"},
        {"source_revision", common.revision},
        {"composition", compositionJson()},
        {"content_layers", m_contentLayers},
        {"editable_layers", m_editableLayers},
        {"fidelity", fidelityJson()},
        {"losses", m_lossRows},
        {"files", page},
        {"files_total", int(m_files.size())},
        {"offset", offset},
        {"next_offset", end < int(m_files.size()) ? QJsonValue(end)
                                                  : QJsonValue()}};
  }

  qint64 removeOutputs() override {
    m_claim.release();
    return removeJobDirectory(m_directory);
  }

  // What delivery.publish copies; only a completed job has files.
  RenderedOutput rendered() const {
    if (m_state != State::Completed)
      throw Error("artifacts_unavailable",
                  "An export's files are available only once it completed.",
                  {{"job_id", common.id}, {"status", stateText(m_state)}});
    RenderedOutput output;
    output.record = record();
    output.record.insert("kind", "lottie");
    output.record.insert("start_frame", m_request.start);
    output.record.insert("end_frame", m_request.end);
    output.record.insert("step", 1);
    output.record.insert("frame_count", m_frames);
    output.record.insert("frame_rate", m_frameRate);
    output.record.insert("width", m_width);
    output.record.insert("height", m_height);
    for (const OutputFile& file : m_files)
      output.files.push_back({file.path, file.name, file.role, -1, file.bytes,
                              file.sha256, file.mediaType});
    output.structured = QJsonObject{{"format", "lottie"},
                                    {"losses", m_lossRows},
                                    {"editable_layers", m_editableLayers},
                                    {"content_layers", m_contentLayers},
                                    {"composition", compositionJson()}};
    return output;
  }

private:
  qint64 now() const { return jobRegistry(m_context).elapsedMs(); }

  // What the export keeps and gives up: a vector animation has no sample
  // depth or colour space of its own, its frame rate is the scene's, and the
  // codes of its typed losses are what it left out.
  QJsonObject fidelityJson() const {
    QJsonArray omitted;
    for (const QJsonValue& row : m_lossRows) {
      const QString code = row.toObject().value("code").toString();
      if (!omitted.contains(code)) omitted.append(code);
    }
    return {{"format", "lottie"},
            {"profile", QJsonValue(QJsonValue::Null)},
            {"sample", "vector"},
            {"bit_depth", QJsonValue(QJsonValue::Null)},
            {"color_space", QJsonValue(QJsonValue::Null)},
            {"alpha", "straight"},
            {"frame_rate", approximateRate(m_frameRate).toJson()},
            {"frame_count", m_frames},
            {"audio", QJsonValue(QJsonValue::Null)},
            {"conversions", QJsonArray()},
            {"omissions", omitted}};
  }

  QJsonObject compositionJson() const {
    return {{"width", m_width},
            {"height", m_height},
            {"frame_rate", m_frameRate},
            {"start_frame", m_request.start},
            {"end_frame", m_request.end},
            {"frames", m_frames}};
  }

  static QJsonObject fileRow(const OutputFile& file) {
    return {{"path", file.name},
            {"role", file.role},
            {"size_bytes", double(file.bytes)},
            {"sha256", file.sha256},
            {"media_type", file.mediaType}};
  }

  void schedule() {
    const auto self = shared_from_this();
    QTimer::singleShot(PollMs, QCoreApplication::instance(),
                       [self]() { self->step(); });
  }

  void step() {
    runPhase();
    jobRegistry(m_context).publish();
  }

  void writeRequest() {
    const QJsonObject request{{"format", "lottie"},
                              {"start_frame", m_request.start},
                              {"end_frame", m_request.end},
                              {"frame_rate", m_frameRate},
                              {"images", m_request.embed ? "embed" : "files"},
                              {"name", m_request.name}};
    QFile file(m_work + "/request.json");
    const QByteArray bytes =
        QJsonDocument(request).toJson(QJsonDocument::Compact);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() ||
        !file.flush())
      throw Error("render_output_failed",
                  "The export request could not be written.");
  }

  void runPhase() {
    if (terminal()) return;
    if (m_interrupted) return end(State::Canceled);
    if (m_clock.elapsed() > m_deadlineMs) return end(State::DeadlineExceeded);
    try {
      if (m_state == State::Running)
        pollHelper();
      else if (m_state == State::Finalizing)
        verify();
    } catch (const Unverified& refusal) {
      return fail(refusal.code, "verify", "unverified", refusal.message);
    } catch (const Error& error) {
      return fail(error.code, "verify", "native", error.message);
    }
    if (!terminal()) schedule();
  }

  void pollHelper() {
    const bool running = m_helper->poll();
    for (const QByteArray& line : m_helper->takeLines()) {
      const QJsonDocument reply = QJsonDocument::fromJson(line);
      if (reply.isObject()) m_reply = reply.object();
    }
    if (running) return;
    const QString cause      = m_helper->cause();
    const QString stderrTail = helperStderrTail(*m_helper);
    m_helper.reset();
    if (cause == "timeout") return end(State::DeadlineExceeded);
    if (!cause.isEmpty()) {
      const QString named = cause == "memory"
                                ? "memory"
                                : cause == SandboxFailedCause ? "sandbox_failed"
                                                              : "crashed";
      QJsonObject details;
      if (!stderrTail.isEmpty()) details.insert("stderr_tail", stderrTail);
      return fail("export_failed", "executor", named,
                  "The export helper ended without finishing (" + cause + ").",
                  details);
    }
    if (m_reply.value("status") != "exported") {
      QJsonObject details =
          helperRefusalDetails(m_reply.value("details").toObject());
      if (!stderrTail.isEmpty()) details.insert("stderr_tail", stderrTail);
      return fail("export_failed", "executor", "rejected",
                  m_reply.value("message")
                      .toString("The export helper gave no answer."),
                  details);
    }
    m_state = State::Finalizing;
  }

  // ------------------------------------------------------------ verification

  void verify() {
    const QJsonObject root = readAnimation();
    checkComposition(root);
    int editable = 0;
    const int content = checkLayers(root, editable);
    const QSet<QString> images = checkImageFiles();
    checkAssets(root, images, editable);
    checkLosses(content);
    QVector<OutputFile> files;
    qint64 bytes = 0;
    files.append(describe(AnimationName, "animation", "application/json"));
    QStringList names;
    for (const QString& image : images) names.append(image);
    names.sort();
    for (const QString& image : names)
      files.append(
          describe(QString(ImagesFolder) + "/" + image, "image", "image/png"));
    for (const OutputFile& file : files) bytes += file.bytes;
    if (bytes > MaxExportBytes)
      unverified("The export exceeds 256 MiB.");
    m_files         = files;
    m_bytes         = bytes;
    m_contentLayers = content;
    m_editableLayers = editable;
    removeSnapshot();
    m_state        = State::Completed;
    common.endedMs = now();
  }

  QJsonObject readAnimation() {
    QVector<EntryInfo> top;
    if (listApprovedDirectory(m_output, top, 16) != ListResult::Listed)
      unverified("The export wrote no output directory.");
    bool animation = false;
    for (const EntryInfo& entry : top) {
      if (entry.fileName() == AnimationName && entry.isFile())
        animation = true;
      else if (!(entry.fileName() == ImagesFolder && entry.isDir()))
        unverified("The export wrote an unexpected entry: " + entry.fileName());
    }
    if (!animation) unverified("The export wrote no animation.json.");
    QFile file;
    if (openApprovedFile(file, m_output + "/" + AnimationName) !=
        OpenResult::Opened)
      unverified("animation.json is not a readable regular file.");
    if (file.size() > MaxExportJsonBytes)
      unverified("animation.json exceeds 64 MiB.");
    const QByteArray bytes = file.readAll();
    if (bytes.size() != file.size())
      unverified("animation.json could not be read completely.");
    QJsonParseError parse;
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &parse);
    if (parse.error != QJsonParseError::NoError || !document.isObject())
      unverified("animation.json is not a JSON object.");
    try {
      Live::rejectDuplicateKeys(bytes);
    } catch (const Error&) {
      unverified("animation.json repeats a key.");
    }
    return document.object();
  }

  // Composition size, frame span and frame rate equal the plan's.
  void checkComposition(const QJsonObject& root) const {
    if (root.value("w").toInt(-1) != m_width ||
        root.value("h").toInt(-1) != m_height)
      unverified("The composition size differs from the plan's.");
    if (root.value("ip").toInt(-1) != 0 ||
        root.value("op").toInt(-1) != m_frames)
      unverified("The frame span differs from the plan's.");
    if (std::abs(root.value("fr").toDouble(-1) - m_frameRate) > 1e-3)
      unverified("The frame rate differs from the plan's.");
  }

  // The content layers (shapes, images, precompositions) of the root, each
  // within the span; counts the shape layers of the root and of every
  // precomposition into `editable`.
  int checkLayers(const QJsonObject& root, int& editable) const {
    int content = 0;
    for (const QJsonValue& value : root.value("layers").toArray()) {
      const QJsonObject layer = value.toObject();
      const double in         = layer.value("ip").toDouble(-1);
      const double out        = layer.value("op").toDouble(-1);
      if (in < 0 || out <= in || out > m_frames)
        unverified("A layer lies outside the frame span.");
      const int type = layer.value("ty").toInt(-1);
      if (type != 3) ++content;
      if (type == 4) ++editable;
    }
    return content;
  }

  // The image files the helper wrote, by name: regular files named image_N.png
  // in images/, at most MaxExportImages.
  QSet<QString> checkImageFiles() const {
    QSet<QString> names;
    QVector<EntryInfo> entries;
    const QString folder = m_output + "/" + ImagesFolder;
    if (!QFileInfo::exists(folder)) return names;
    if (listApprovedDirectory(folder, entries, MaxExportImages + 1) !=
        ListResult::Listed)
      unverified("The export wrote more image files than it may.");
    static const QRegularExpression pattern(
        QRegularExpression::anchoredPattern("image_[0-9]{1,6}\\.png"));
    for (const EntryInfo& entry : entries) {
      if (!entry.isFile() || !isRegularName(entry.fileName(), pattern))
        unverified("The export wrote an unexpected image entry: " +
                   entry.fileName());
      names.insert(entry.fileName());
    }
    return names;
  }

  // Every image asset is embedded (images embed) or a file of images/ (images
  // files), every file is referenced, and precomposition assets add their
  // shape layers to `editable`.
  void checkAssets(const QJsonObject& root, const QSet<QString>& files,
                   int& editable) const {
    QSet<QString> referenced;
    for (const QJsonValue& value : root.value("assets").toArray()) {
      const QJsonObject asset = value.toObject();
      if (asset.contains("layers")) {
        for (const QJsonValue& layer : asset.value("layers").toArray())
          if (layer.toObject().value("ty").toInt(-1) == 4) ++editable;
        continue;
      }
      if (!asset.contains("p")) unverified("An asset names no image.");
      const bool embedded = asset.value("e").toInt(-1) == 1;
      if (embedded != m_request.embed)
        unverified("An image asset does not follow options.images.");
      const QString source = asset.value("p").toString();
      if (embedded) {
        if (!source.startsWith(QLatin1String(DataUriPrefix)) ||
            !QByteArray::fromBase64(source.mid(int(sizeof(DataUriPrefix)) - 1)
                                        .toLatin1())
                 .startsWith(PngSignature))
          unverified("An embedded image is not a PNG.");
        continue;
      }
      if (asset.value("u").toString() != QString(ImagesFolder) + "/" ||
          !files.contains(source))
        unverified("A referenced image file is missing.");
      referenced.insert(source);
    }
    if (referenced != files)
      unverified("The export wrote an image file nothing refers to.");
    if (m_request.embed && !files.isEmpty())
      unverified("An embedded export wrote image files.");
  }

  // The helper's losses equal the plan's; raster_render_failed, which only a
  // render can tell, is allowed when the request accepted it.
  void checkLosses(int content) {
    QJsonArray comparable;
    QJsonObject raster;
    for (const QJsonValue& value : m_reply.value("losses").toArray()) {
      if (value.toObject().value("code") == "raster_render_failed")
        raster = value.toObject();
      else
        comparable.append(value);
    }
    if (comparable != keyedRows(m_planLosses))
      unverified("The export's losses differ from the plan's.");
    if (raster.isEmpty()) {
      if (content != m_planLayers)
        unverified("The layer count differs from the plan's.");
      return;
    }
    if (!m_accepted.contains("raster_render_failed"))
      throw Unverified{"losses_not_accepted",
                       "A raster drawing could not be rendered and "
                       "raster_render_failed was not accepted."};
    if (content > m_planLayers)
      unverified("The layer count exceeds the plan's.");
    m_lossRows.append(QJsonObject{
        {"code", "raster_render_failed"},
        {"treatment", raster.value("treatment")},
        {"count", raster.value("count")},
        {"targets", levelHandles(raster.value("targets").toArray())},
        {"total_targets", raster.value("total_targets")}});
  }

  // The handles of the levels a reply names ("level:<name>"), or the names
  // when the document is gone.
  QJsonArray levelHandles(const QJsonArray& keys) {
    QJsonArray handles;
    Document* document = nullptr;
    try {
      document = &m_context.document(common.documentId);
    } catch (const Error&) {
    }
    for (const QJsonValue& key : keys) {
      const QString name = key.toString().mid(int(QString("level:").size()));
      TXshLevel* level =
          document ? document->scene->getLevelSet()->getLevel(
                         name.toStdWString())
                   : nullptr;
      handles.append(level ? document->idForLevel(level) : name);
    }
    return handles;
  }

  OutputFile describe(const QString& relative, const QString& role,
                      const QString& mediaType) const {
    OutputFile file;
    file.name      = relative;
    file.path      = m_output + "/" + relative;
    file.role      = role;
    file.mediaType = mediaType;
    QFile source;
    if (openApprovedFile(source, file.path) != OpenResult::Opened)
      unverified("An export file is not a readable regular file: " + relative);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    while (!source.atEnd()) {
      const QByteArray chunk = source.read(1024 * 1024);
      if (chunk.isEmpty()) break;
      hash.addData(chunk);
      file.bytes += chunk.size();
    }
    if (file.bytes != source.size() || file.bytes == 0)
      unverified("An export file could not be read completely: " + relative);
    file.sha256 = QString::fromLatin1(hash.result().toHex());
    return file;
  }

  // ------------------------------------------------------------------ ending

  // What the client is told of the contained helper's refusal: the helper is
  // less trusted than the worker, so only these keys pass, as short strings.
  static QJsonObject helperRefusalDetails(const QJsonObject& given) {
    QJsonObject kept;
    for (const char* key : {"error_code", "step", "check", "reason",
                            "unavailable_area", "file", "stage"}) {
      const QJsonValue value = given.value(QLatin1String(key));
      if (value.isString())
        kept.insert(QLatin1String(key), value.toString().left(256));
    }
    return kept;
  }

  // The end of what the helper wrote to standard error: why it refused or
  // ended where its reply cannot say, such as the "automation-redirect:" line
  // of a refused path with each final-path query the contained helper was
  // refused. The supervisor keeps at most 4 KiB, decoded with control
  // characters left out (HelperEnding::stderrTail); the last 2048 characters
  // pass, as one string, never parsed. A path it names is the job's private
  // folder or one the helper itself could open.
  static QString helperStderrTail(const ParseHelperRun& helper) {
    return helper.ending().stderrTail.trimmed().right(2048);
  }

  // `details` are those of the error the helper refused with (its code among
  // them), the only account of a refusal inside the contained helper.
  void fail(const QString& code, const QString& phase, const QString& cause,
            const QString& message, const QJsonObject& details = {}) {
    QJsonObject failure{{"code", code},
                        {"phase", phase},
                        {"cause", cause},
                        {"message", message.left(2048)}};
    if (!details.isEmpty()) failure.insert("details", details);
    common.failure = failure;
    end(State::Failed);
  }

  // The helper is killed when it still runs. A job that did not complete
  // leaves no directory; a completed one keeps its output for job.result and
  // delivery.publish until it is discarded.
  void end(State state) {
    if (m_helper) {
      common.forced.append("parse_helper");
      m_helper.reset();
    }
    m_state        = state;
    common.endedMs = now();
    if (state != State::Completed) removeEverything();
  }

  void removeSnapshot() {
    try {
      removeApprovedTree(m_work + "/snapshot");
    } catch (const Error&) {
    }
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
  QStringList m_accepted;
  Request m_request;
  double m_frameRate;
  int m_width;
  int m_height;
  int m_frames;
  int m_planLayers;
  int m_planFiles;
  QString m_planDigest;
  std::vector<LottieExport::Loss> m_planLosses;
  QJsonArray m_lossRows;
  int m_deadlineMs;
  qint64 m_reserved;
  QString m_directory;
  QString m_work;
  QString m_output;
  // The marker stays after the worker ends, so a later worker's sweep of
  // renders/job_* removes the output of a job nobody can discard any more.
  OwnershipClaim m_claim{true};
  QElapsedTimer m_clock;
  State m_state = State::Preparing;
  std::unique_ptr<ParseHelperRun> m_helper;
  QJsonObject m_reply;
  QVector<OutputFile> m_files;
  qint64 m_bytes       = 0;
  int m_contentLayers  = 0;
  int m_editableLayers = 0;
  std::atomic<qint64> m_interruptMs{-1};
  std::atomic<bool> m_interrupted{false};
};

// The request as admitted: the caller's arguments with every default filled.
QJsonObject admittedRequest(const QJsonObject& params, const Plan& plan,
                            const QStringList& accepted, int deadlineMs) {
  QJsonObject request = params;
  request.remove("operation_id");
  request.remove("expected_revision");
  request.insert("start_frame", plan.request.start);
  request.insert("end_frame", plan.request.end);
  request.insert("options", optionsObject(plan));
  request.insert("accept_losses", QJsonArray::fromStringList(accepted));
  request.insert("deadline_ms", deadlineMs);
  return request;
}

QStringList acceptedCodes(const QJsonObject& params) {
  QStringList accepted;
  for (const QJsonValue& value : params.value("accept_losses").toArray()) {
    const QString code = value.toString();
    if (!LottieExport::lossCodes().contains(code) || accepted.contains(code))
      throw Error("invalid_params",
                  "accept_losses holds unique loss codes of the export.",
                  {{"code", code}});
    accepted.append(code);
  }
  return accepted;
}

// A failed check refuses the submission before anything is created.
void refuseFailedCheck(const PreflightChecks& checks) {
  const QJsonValue name = checks.firstFailure();
  if (name.isNull()) return;
  const QJsonObject check = checks.failed(name.toString());
  throw Error(check.value("code").toString(), check.value("detail").toString(),
              {{"check", name}});
}

QJsonValue submit(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  requiredString(params, "format");
  const QStringList accepted = acceptedCodes(params);
  const int deadlineMs =
      integerParam(params, "deadline_ms", 1000, 600000, LottieExportDeadlineMs);
  const Plan plan = makePlan(document, params);
  if (plan.digest != requiredString(params, "plan_digest"))
    throw Error("plan_changed",
                "The export plan changed; call export.preflight again and "
                "quote its plan_digest.",
                {{"plan_digest", plan.digest}});
  QJsonArray missing;
  for (const LottieExport::Loss& loss : plan.result.m_losses)
    if (!accepted.contains(loss.m_code)) missing.append(loss.m_code);
  if (!missing.isEmpty())
    throw Error("losses_not_accepted",
                "Accept every loss code of the plan in accept_losses.",
                {{"missing", missing}});
  refuseFailedCheck(runChecks(context, plan));
  auto job = std::make_shared<ExportJob>(context, document, plan, accepted,
                                         deadlineMs);
  job->common.request = admittedRequest(params, plan, accepted, deadlineMs);
  context.markMutationStarted();
  try {
    job->prepare(document);
  } catch (...) {
    job->abandon();
    if (!QFileInfo::exists(job->directory())) context.resetMutationStarted();
    throw;
  }
  jobRegistry(context).add(job);
  job->start();
  return job->record();
}

// ---------------------------------------------------------------- the schema

QJsonObject frameSchema() {
  return {{"type", "integer"}, {"minimum", 0}, {"maximum", 1000000}};
}

QJsonObject optionsSchema() {
  return {
      {"type", "object"},
      {"additionalProperties", false},
      {"properties",
       QJsonObject{{"images", QJsonObject{{"type", "string"},
                                          {"enum", QJsonArray{"embed", "files"}}}},
                   {"name", boundedNameSchema(128, true)}}}};
}

QJsonObject requestProperties() {
  return {{"document_id", QJsonObject{{"type", "string"},
                                      {"minLength", 1},
                                      {"maxLength", 128}}},
          {"format",
           QJsonObject{{"type", "string"}, {"enum", QJsonArray{"lottie"}}}},
          {"start_frame", frameSchema()},
          {"end_frame", frameSchema()},
          {"options", optionsSchema()}};
}

}  // namespace

QJsonArray exportOperations() {
  QJsonObject preflightInputs = requestProperties();
  preflightInputs.insert("expected_revision", QJsonObject{{"type", "string"}});
  QJsonObject submitInputs = requestProperties();
  submitInputs.insert(
      "plan_digest", QJsonObject{{"type", "string"},
                                 {"minLength", 1},
                                 {"maxLength", 69},
                                 {"pattern", "^plan:[0-9a-f]{64}$"}});
  submitInputs.insert(
      "accept_losses",
      QJsonObject{{"type", "array"},
                  {"maxItems", 14},
                  {"items", QJsonObject{{"type", "string"},
                                        {"enum", QJsonArray::fromStringList(
                                                     LottieExport::lossCodes())}}}});
  submitInputs.insert("deadline_ms", QJsonObject{{"type", "integer"},
                                                 {"minimum", 1000},
                                                 {"maximum", 600000}});
  return {
      operation("export.preflight",
                "Plan a Lottie export without writing: what each column "
                "becomes (editable vector, raster image, precomposition, "
                "omitted), typed losses, an estimate, checks and a "
                "plan_digest.",
                preflightInputs,
                {"document_id", "expected_revision", "format"}),
      operation("export.submit",
                "Start a Lottie export job of the planned range in a "
                "contained helper process. Every loss code of the plan must "
                "be in accept_losses. Publish the files with "
                "delivery.publish.",
                submitInputs,
                {"document_id", "format", "plan_digest", "accept_losses"},
                true)};
}

QJsonValue executeExport(Context& context, const QString& method,
                         const QJsonObject& params) {
  if (method == "export.preflight") return preflight(context, params);
  if (method == "export.submit") return submit(context, params);
  throw Error("method_not_found", "The export operation is not available.");
}

std::optional<RenderedOutput> structuredOutput(const Job& job) {
  const auto* exported = dynamic_cast<const ExportJob*>(&job);
  if (!exported) return std::nullopt;
  return exported->rendered();
}

// ----------------------------------------------------------------- the helper

namespace {

QJsonObject readSmallJson(const QString& path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly) || file.size() > MaxRequestBytes)
    throw Error("rejected", "The export request cannot be read.");
  const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
  if (!document.isObject())
    throw Error("rejected", "The export request is not a JSON object.");
  return document.object();
}

// Renders a raster drawing as a PNG with the native level writers, never
// through OpenGL: the editor's own export of the drawing, in full color,
// written by the native PNG writer into the staging directory and read back.
bool renderRasterDrawing(const QString& staging, TXshSimpleLevel* level,
                         const TFrameId& frame,
                         LottieExport::RasterImage& image) {
  if (!level) return false;
  try {
    TRasterImageP exported = IoCmd::exportedImage("png", *level, frame);
    if (!exported || !exported->getRaster()) return false;
    const TRasterP source = exported->getRaster();
    TRaster32P full(source->getSize());
    const TRaster32P direct = source;
    if (direct)
      full->copy(direct);
    else
      TRop::convert(full, source);
    if (level->getType() == OVL_XSHLEVEL) {
      LevelProperties* properties = level->getProperties();
      if (properties->whiteTransp()) TRop::whiteTransp(full);
      if (properties->doPremultiply()) TRop::premultiply(full);
    }
    const QString path = staging + "/render.png";
    {
      TRasterImageP rendered(new TRasterImage(full));
      const TImageP drawing = rendered;
      TImageWriterP writer(TFilePath(path.toStdWString()));
      writer->save(drawing);
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return false;
    image.m_png = file.readAll();
    file.close();
    QFile::remove(path);
    const TPoint offset = exported->getOffset();
    image.m_width       = full->getLx();
    image.m_height      = full->getLy();
    image.m_offset      = TPointD(offset.x, offset.y);
    return !image.m_png.isEmpty();
  } catch (...) {
    return false;
  }
}

void writeOutputFile(const QString& path, const QByteArray& bytes) {
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() ||
      !file.flush())
    throw Error("rejected", "An export file cannot be written.");
}

QJsonObject exportInHelper(Context& context) {
  const QString work         = context.workspace();
  const QJsonObject request  = readSmallJson(work + "/request.json");
  std::unique_ptr<ToonzScene> scene =
      reopenAutomationSnapshot(context, work + "/snapshot");
  LottieExport::Options options;
  options.m_r0           = request.value("start_frame").toInt();
  options.m_r1           = request.value("end_frame").toInt();
  options.m_frameRate    = request.value("frame_rate").toDouble(24.0);
  options.m_name         = request.value("name").toString();
  options.m_embedImages  = request.value("images").toString() == "embed";
  options.m_imagesFolder = QString(ImagesFolder) + "/";
  bool failRaster = false;
#ifdef BUILD_UI_PORT_TESTS
  // Test fault: the renderer makes no raster drawing (export_reports_unrenderable_raster).
  failRaster = context.childFault == "export-raster-failure";
#endif
  options.m_renderRaster = [&work, failRaster](
                               TXshSimpleLevel* level, const TFrameId& frame,
                               LottieExport::RasterImage& image) {
    return !failRaster && renderRasterDrawing(work, level, frame, image);
  };
  const LottieExport::Result result =
      LottieExport::exportXsheet(scene->getXsheet(), options);
  if (result.m_contentLayers == 0)
    throw Error("rejected", "The snapshot holds nothing the exporter writes.");
  const QString output = work + "/output";
  if (!QDir().mkpath(output + "/" + ImagesFolder))
    throw Error("rejected", "The export directory cannot be created.");
  writeOutputFile(output + "/" + AnimationName,
                  QJsonDocument(result.m_animation)
                      .toJson(QJsonDocument::Compact));
  for (const LottieExport::ImageFile& image : result.m_imageFiles)
    writeOutputFile(output + "/" + ImagesFolder + "/" + image.m_fileName,
                    image.m_data);
  return {{"status", "exported"},
          {"content_layers", result.m_contentLayers},
          {"images", int(result.m_imageFiles.size())},
          {"losses", keyedRows(result.m_losses)}};
}

}  // namespace

int runLottieExportHelper(Context& context, QFile& output) {
  QJsonObject reply;
  try {
    reply = exportInHelper(context);
  } catch (const Error& error) {
    QJsonObject details = error.details;
    details.insert("error_code", error.code);
    reply = {{"status", "rejected"},
             {"message", error.message.left(512)},
             {"details", details}};
  } catch (const TException& error) {
    reply = {{"status", "rejected"},
             {"message",
              QString::fromStdWString(error.getMessage()).left(512)}};
  } catch (const std::exception& error) {
    reply = {{"status", "rejected"},
             {"message", QString::fromUtf8(error.what()).left(512)}};
  } catch (...) {
    reply = {{"status", "rejected"},
             {"message", "Unrecognized native error."}};
  }
  const QByteArray line =
      QJsonDocument(reply).toJson(QJsonDocument::Compact) + '\n';
  if (output.write(line) != line.size() || !output.flush()) return 2;
  return 0;
}

}  // namespace GroundzeroAutomation
