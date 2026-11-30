#include "automation.h"
#include "automation_cast.h"
#include "automation_drawing.h"
#include "automation_drawing_common.h"
#include "automation_files.h"
#include "automation_hook.h"
#include "automation_intake.h"
#include "automation_jobs.h"
#include "automation_level_lifecycle.h"
#include "automation_media_decode.h"
#include "automation_sandbox.h"
#include "automation_scene_shared.h"
#include "automation_shared_parse.h"

#include "tpalette.h"
#include "timage_io.h"
#include "tlevel_io.h"
#include "trasterimage.h"
#include "ttoonzimage.h"
#include "toonz/levelproperties.h"
#include "toonz/toonzscene.h"
#include "toonz/txshcell.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QTimer>
#include <QUuid>

#include <algorithm>
#include <atomic>
#include <map>
#include <memory>
#include <set>
#include <vector>

namespace GroundzeroAutomation {

using namespace SceneShared;

namespace {

constexpr int ProbeDeadlineMs        = 180000;
constexpr int MaxListing             = 16384;
constexpr int MaxSourceFiles         = 256;
constexpr int HelperPollMs           = 5;
constexpr qint64 MaxPngBytes         = 64LL * 1024 * 1024;
constexpr qint64 MaxJobBytes         = 1024LL * 1024 * 1024;
constexpr qint64 CopyChunkBytes      = 8LL * 1024 * 1024;

// What the source files are: which native level type they make.
enum class SourceKind { Vector, ToonzRaster, Raster };

QString levelTypeName(SourceKind kind) {
  if (kind == SourceKind::Vector) return "vector";
  return kind == SourceKind::ToonzRaster ? "toonz_raster" : "raster";
}

QString levelTypeName(int nativeType) {
  if (nativeType == PLI_XSHLEVEL) return "vector";
  return nativeType == TZP_XSHLEVEL ? "toonz_raster" : "raster";
}

bool drawingLevelType(int nativeType) {
  return nativeType == PLI_XSHLEVEL || nativeType == TZP_XSHLEVEL ||
         nativeType == OVL_XSHLEVEL;
}

// One file the probe copies: its name in the source folder (kept for its
// copy), its size, modified time and hash.
struct SourceFile final {
  QString name;
  // pli, tlv, tpl or png.
  QString format;
  // The drawing number of a PNG: its place in file_names or its sequence
  // number.
  int number    = 0;
  int digits    = 4;
  qint64 bytes  = 0;
  qint64 modifiedMs = 0;
  QString sha256;
};

struct SourcePlan final {
  QString directory;
  // files or sequence.
  QString selection;
  QString prefix;
  QString extension;
  SourceKind kind = SourceKind::Raster;
  std::vector<SourceFile> files;
};

QString suffixOf(const QString& name) {
  const int dot = name.lastIndexOf('.');
  return dot < 0 ? QString() : name.mid(dot + 1).toLower();
}

bool plainName(const QString& name) {
  return !name.isEmpty() && name.size() <= 255 && name != "." && name != ".." &&
         !name.contains('/') && !name.contains('\\') &&
         !name.contains(QChar::Null);
}

[[noreturn]] void selectionError(const QString& reason, const QString& text) {
  throw Error("invalid_params", text, {{"reason", reason}});
}

// The listing of the approved source folder, as intake lists it.
QVector<EntryInfo> listSources(const QString& directory) {
  const QFileInfo target(directory);
  if (target.exists() && !target.isSymLink() && !target.isDir())
    throw Error("invalid_path", "source_directory must name a directory.");
  QVector<EntryInfo> entries;
  const ListResult listed =
      listApprovedDirectory(directory, entries, MaxListing);
  if (listed == ListResult::TooMany)
    throw Error("resource_limit",
                "The source directory holds more than 16384 entries.",
                {{"limit", "directory_entries"}, {"maximum", MaxListing}});
  if (listed == ListResult::Failed) {
    if (!target.exists())
      throw Error("not_found", "The source directory does not exist.");
    if (!target.isDir())
      throw Error("invalid_path", "source_directory must name a directory.");
    throw Error("io_error", "Cannot list the source directory.");
  }
  return entries;
}

// file_names: one .pli; one .tlv with its .tpl; or PNG files, which become
// drawings 1, 2, ... in the order given.
void addNamedFiles(SourcePlan& plan, const QJsonArray& names) {
  if (names.isEmpty() || names.size() > MaxSourceFiles)
    selectionError("file_names", "file_names holds 1 to 256 names.");
  QSet<QString> seen;
  QStringList pli, tlv, tpl, png;
  for (const QJsonValue& value : names) {
    const QString name = value.toString();
    if (!plainName(name) || seen.contains(name))
      selectionError("file_name", "file_names holds distinct plain file names.");
    seen.insert(name);
    const QString suffix = suffixOf(name);
    if (suffix == "pli") pli.append(name);
    else if (suffix == "tlv") tlv.append(name);
    else if (suffix == "tpl") tpl.append(name);
    else if (suffix == "png") png.append(name);
    else
      throw Error("unsupported_format",
                  "A relink source is a .pli, a .tlv with its .tpl, or PNG "
                  "files.",
                  {{"name", name.left(255)}});
  }
  const bool onlyPng = !png.isEmpty() && pli.isEmpty() && tlv.isEmpty() &&
                       tpl.isEmpty();
  const bool onePli  = pli.size() == 1 && names.size() == 1;
  const bool oneTlv  = tlv.size() == 1 && tpl.size() == 1 && names.size() == 2;
  if (!onlyPng && !onePli && !oneTlv)
    selectionError("file_names_shape",
                   "Name one .pli, or one .tlv with its .tpl, or PNG files "
                   "only.");
  plan.selection = "files";
  if (onlyPng) {
    plan.kind = SourceKind::Raster;
    for (const QString& name : png) {
      SourceFile file;
      file.name   = name;
      file.format = "png";
      file.number = int(plan.files.size()) + 1;
      plan.files.push_back(file);
    }
  } else if (onePli) {
    plan.kind = SourceKind::Vector;
    plan.files.push_back({pli.front(), "pli"});
  } else {
    if (QFileInfo(tlv.front()).completeBaseName() !=
        QFileInfo(tpl.front()).completeBaseName())
      selectionError("tlv_palette_name",
                     "The .tpl must have the .tlv's name.");
    plan.kind = SourceKind::ToonzRaster;
    plan.files.push_back({tlv.front(), "tlv"});
    plan.files.push_back({tpl.front(), "tpl"});
  }
}

// sequence_prefix and sequence_extension: the PNG files of the folder named
// <prefix>.<digits>.<extension>, numbered as their names say.
void addSequenceFiles(SourcePlan& plan, const QJsonObject& params,
                      const QVector<EntryInfo>& entries) {
  const QRegularExpression prefixRule("^[^/\\\\\\x00]{1,128}$");
  const QRegularExpression extensionRule("^[A-Za-z0-9]{1,8}$");
  plan.selection = "sequence";
  plan.prefix    = requiredString(params, "sequence_prefix");
  plan.extension = requiredString(params, "sequence_extension");
  if (!prefixRule.match(plan.prefix).hasMatch())
    selectionError("sequence_prefix",
                   "sequence_prefix has characters a sequence name cannot "
                   "hold.");
  if (!extensionRule.match(plan.extension).hasMatch())
    selectionError("sequence_extension",
                   "sequence_extension has characters a sequence name cannot "
                   "hold.");
  if (plan.extension.toLower() != "png")
    throw Error("unsupported_format",
                "A sequence relink reads PNG files; name a .pli or a .tlv "
                "with file_names.",
                {{"reason", "sequence_extension"}});
  plan.kind = SourceKind::Raster;
  std::map<int, SourceFile> byNumber;
  for (const EntryInfo& entry : entries) {
    const SequenceName parsed =
        parseSequenceName(entry.fileName(), plan.prefix, plan.extension);
    if (!parsed.matches) continue;
    if (byNumber.count(parsed.number))
      throw Error("invalid_params",
                  "Two files of the sequence have the same number.",
                  {{"reason", "sequence_duplicates"},
                   {"number", parsed.number}});
    SourceFile file;
    file.name       = entry.fileName();
    file.format     = "png";
    file.number     = parsed.number;
    file.digits     = parsed.digits;
    byNumber[parsed.number] = file;
  }
  if (byNumber.empty())
    throw Error("not_found", "No file in the directory matches the sequence.",
                {{"reason", "no_sequence_files"}});
  if (byNumber.size() > size_t(MaxSourceFiles))
    throw Error("resource_limit", "A sequence holds at most 256 frames.",
                {{"limit", "sequence_frames"},
                 {"maximum", MaxSourceFiles},
                 {"count", int(byNumber.size())}});
  for (auto& entry : byNumber) plan.files.push_back(entry.second);
}

// Check one named file against the listing: a regular file within the byte
// bound of its kind.
void describeFile(SourceFile& file, const QHash<QString, EntryInfo>& listing) {
  const auto found = listing.constFind(file.name);
  if (found == listing.constEnd())
    throw Error("not_found", "A source file is not in the directory.",
                {{"name", file.name.left(255)}});
  if (found->isSymLink())
    throw Error("path_denied", "A source file is a symbolic link.",
                {{"name", file.name.left(255)}, {"reason", "symbolic_link"}});
  if (!found->isFile())
    throw Error("invalid_asset", "A source file is not a regular file.",
                {{"name", file.name.left(255)}, {"reason", "not_regular"}});
  const qint64 limit =
      file.format == "png" ? MaxPngBytes : MediaDecodeFileLimitBytes;
  if (found->size() > limit)
    throw Error("resource_limit", "A source file is larger than its bound.",
                {{"limit", "file_bytes"},
                 {"maximum", double(limit)},
                 {"name", file.name.left(255)}});
  file.bytes = found->size();
}

SourcePlan planSources(Context& context, const QJsonObject& params) {
  SourcePlan plan;
  plan.directory = context.resolvePath(
      requiredString(params, "source_directory"), false);
  const QVector<EntryInfo> entries = listSources(plan.directory);
  const bool names    = params.contains("file_names");
  const bool sequence = params.contains("sequence_prefix");
  if (names == sequence || (sequence && !params.contains("sequence_extension")) ||
      (names && params.contains("sequence_extension")))
    selectionError("selection",
                   "Give either file_names or sequence_prefix with "
                   "sequence_extension.");
  if (names)
    addNamedFiles(plan, params.value("file_names").toArray());
  else
    addSequenceFiles(plan, params, entries);
  QHash<QString, EntryInfo> listing;
  for (const EntryInfo& entry : entries) listing.insert(entry.fileName(), entry);
  qint64 total = 0;
  for (SourceFile& file : plan.files) {
    describeFile(file, listing);
    // The folder was admitted, but a name in it can still make a path Windows
    // cannot open: refused here, not failed later as a changed source.
    requireOpenableLength(plan.directory + '/' + file.name);
    total += file.bytes;
  }
  if (total > MaxJobBytes)
    throw Error("resource_limit",
                "The private copies of one relink probe hold at most 1 GiB.",
                {{"limit", "job_storage"}, {"maximum", double(MaxJobBytes)}});
  return plan;
}

QJsonObject blocker(const QString& code, const QString& detail) {
  return {{"code", code}, {"detail", detail.left(256)}};
}

QJsonArray drawingIds(const std::set<TFrameId>& frames) {
  QJsonArray ids;
  for (const TFrameId& frame : frames) ids.append(drawingId(frame));
  return ids;
}

// ------------------------------------------------------------- the probe --

class RelinkProbeJob final : public Job,
                             public std::enable_shared_from_this<RelinkProbeJob> {
public:
  enum class State { Running, Completed, Failed, Canceled, DeadlineExceeded };
  enum class Phase { Copy, Decode, Compare };

  Context* context = nullptr;
  JobCommon common;
  QString levelId;
  SourcePlan plan;
  std::shared_ptr<PrivateDirectory> directory;
  State state = State::Running;
  Phase phase = Phase::Copy;
  std::atomic<qint64> interruptMs{-1};

  // The comparison once the probe has completed.
  QJsonObject outcome;
  QJsonArray blockers;
  QString probeDigest;
  QJsonObject palette;

  QString id() const override { return common.id; }
  JobLane lane() const override { return JobLane::Analysis; }
  QString documentId() const override { return common.documentId; }
  bool terminal() const override { return state != State::Running; }
  qint64 reservedBytes() const override { return directory ? copiedBytes : 0; }
  QJsonObject record() const override;
  QJsonValue result(Context& owner, const QJsonObject& params) override;
  qint64 removeOutputs() override {
    const qint64 freed = copiedBytes;
    directory.reset();
    copiedBytes = 0;
    return freed;
  }

  void cancel() override {
    if (common.cancelRequested) return;
    const qint64 asked     = interruptMs.load();
    common.cancelRequested = true;
    common.cancelMs        = asked >= 0 ? asked : now();
    if (!terminal()) finish(State::Canceled);
  }
  void interrupt(qint64 requestedMs) override {
    qint64 unset = -1;
    interruptMs.compare_exchange_strong(unset, requestedMs);
  }
  qint64 now() const { return jobRegistry(*context).elapsedMs(); }
  void schedule(int delayMs) {
    QTimer::singleShot(delayMs, QCoreApplication::instance(),
                       [self = shared_from_this()] {
                         const int delay = self->step();
                         jobRegistry(*self->context).publish();
                         if (delay >= 0) self->schedule(delay);
                       });
  }
  int step();
  bool completed() const { return state == State::Completed; }
  QString statusText() const;
  // The private copy of a source file.
  QString copyPath(const SourceFile& file) const {
    return directory ? directory->filePath(file.name) : QString();
  }
  // Hash every copy again: false when one differs from the probe's hash.
  bool copiesIntact() const;

private:
  void finish(State end) {
    helper.reset();
    in.close();
    out.close();
    if (end != State::Completed) directory.reset();
    state          = end;
    common.endedMs = now();
  }
  void fail(const QString& code, const QString& message) {
    common.failure = QJsonObject{
        {"code", code}, {"phase", "analyze"}, {"message", message.left(2048)}};
    finish(State::Failed);
  }
  void copyChunk();
  void writeManifest();
  void startDecode();
  int pollDecode();
  void acceptLine(const QByteArray& line);
  void decodeEnded(const QString& cause);
  void compare(Document& document);

  qint64 copiedBytes = 0;
  size_t copied      = 0;
  QFile in;
  QFile out;
  qint64 fileBytes = 0;
  QCryptographicHash hash{QCryptographicHash::Sha256};
  std::unique_ptr<ParseHelperRun> helper;
  // By source file index: the closing line, and the drawing lines.
  std::map<int, QJsonObject> closings;
  std::map<int, std::vector<QJsonObject>> drawingLines;
};

QString RelinkProbeJob::statusText() const {
  switch (state) {
  case State::Completed:
    return "completed";
  case State::Failed:
    return "failed";
  case State::Canceled:
    return "canceled";
  case State::DeadlineExceeded:
    return "deadline_exceeded";
  case State::Running:
    break;
  }
  return common.cancelRequested ? "cancellation_requested" : "running";
}

QJsonObject RelinkProbeJob::record() const {
  const QJsonObject limits{{"deadline_ms", ProbeDeadlineMs},
                           {"storage_reserved_bytes", double(reservedBytes())},
                           {"cancel_grace_ms", CancelGraceMs}};
  const size_t total = plan.files.size();
  const QJsonObject progress{
      {"unit", "files"},
      {"done", double(phase == Phase::Copy ? copied : total)},
      {"total", double(total)}};
  const QJsonObject outputs{{"directory", QJsonValue()},
                            {"artifact_count", 0},
                            {"result_rows", 0}};
  return commonRecord(*context, common, statusText(), terminal(), limits,
                      progress, outputs);
}

QJsonValue RelinkProbeJob::result(Context&, const QJsonObject&) {
  if (!completed())
    throw Error("result_unavailable",
                state == State::Running
                    ? "The probe has not finished; poll job.status."
                    : "The probe did not complete and has no result.",
                {{"status", statusText()}, {"failure", common.failure}});
  QJsonObject reply = outcome;
  reply.insert("job_id", common.id);
  reply.insert("kind", common.kind);
  reply.insert("status", statusText());
  reply.insert("source_revision", common.revision);
  return reply;
}

bool RelinkProbeJob::copiesIntact() const {
  if (!directory) return false;
  for (const SourceFile& file : plan.files) {
    QFile copy(copyPath(file));
    if (!copy.open(QIODevice::ReadOnly)) return false;
    QCryptographicHash again(QCryptographicHash::Sha256);
    if (!again.addData(&copy)) return false;
    if (QString::fromLatin1(again.result().toHex()) != file.sha256 ||
        copy.size() != file.bytes)
      return false;
  }
  return true;
}

// One chunk of the current file: copied through a pinned descriptor and
// hashed as it goes, so the hash is of the bytes the copy holds.
void RelinkProbeJob::copyChunk() {
  SourceFile& file = plan.files[copied];
  const QString path = plan.directory + '/' + file.name;
  if (!in.isOpen()) {
    if (openApprovedFile(in, path) != OpenResult::Opened)
      throw Error("source_changed", "A source file can no longer be opened.",
                  {{"name", file.name.left(255)}});
    file.modifiedMs = QFileInfo(path).lastModified().toMSecsSinceEpoch();
    out.setFileName(directory->filePath(file.name));
    if (!out.open(QIODevice::WriteOnly))
      throw Error("io_error", "Cannot write the private copy of a source.",
                  {{"name", file.name.left(255)}});
    hash.reset();
    fileBytes = 0;
  }
  const QByteArray bytes = in.read(CopyChunkBytes);
  if (in.error() != QFileDevice::NoError)
    throw Error("io_error", "Cannot read a source file.",
                {{"name", file.name.left(255)}});
  if (!bytes.isEmpty()) {
    if (out.write(bytes) != bytes.size())
      throw Error("io_error", "Cannot write the private copy of a source.",
                  {{"name", file.name.left(255)}});
    hash.addData(bytes);
    fileBytes += bytes.size();
    copiedBytes += bytes.size();
    if (fileBytes > file.bytes)
      throw Error("source_changed", "A source file grew while it was copied.",
                  {{"name", file.name.left(255)}});
    if (!in.atEnd()) return;
  }
  if (!out.flush())
    throw Error("io_error", "Cannot write the private copy of a source.",
                {{"name", file.name.left(255)}});
  out.close();
  in.close();
  const QFileInfo after(path);
  if (fileBytes != file.bytes || after.size() != file.bytes ||
      after.lastModified().toMSecsSinceEpoch() != file.modifiedMs)
    throw Error("source_changed", "A source file changed while it was copied.",
                {{"name", file.name.left(255)}});
  file.sha256 = QString::fromLatin1(hash.result().toHex());
  hash.reset();
  ++copied;
  if (copied == plan.files.size()) writeManifest();
}

// The decodable files of the copies: a .tlv is read with the .tpl beside it,
// so only the .tlv has an entry.
void RelinkProbeJob::writeManifest() {
  QJsonArray manifest;
  for (size_t index = 0; index < plan.files.size(); ++index) {
    const SourceFile& file = plan.files[index];
    if (file.format == "tpl") continue;
    manifest.append(QJsonObject{
        {"index", int(index)}, {"file", file.name}, {"format", file.format}});
  }
  QFile file(directory->filePath("manifest.json"));
  if (!file.open(QIODevice::WriteOnly) ||
      file.write(QJsonDocument(manifest).toJson()) < 0 || !file.flush())
    throw Error("io_error", "Cannot write the media helper manifest.");
  phase = Phase::Decode;
}

void RelinkProbeJob::startDecode() {
  helper = std::make_unique<ParseHelperRun>(*context, directory->path(),
                                            MediaFullParseKind);
}

void RelinkProbeJob::acceptLine(const QByteArray& line) {
  const QJsonObject reply = QJsonDocument::fromJson(line).object();
  const int index         = reply.value("index").toInt(-1);
  if (index < 0 || index >= int(plan.files.size())) return;
  if (reply.value("file_done").toBool()) {
    closings[index] = reply;
    return;
  }
  std::vector<QJsonObject>& lines = drawingLines[index];
  if (lines.size() < size_t(MediaFullMaxDrawings)) lines.push_back(reply);
}

QString causeLimit(const QString& cause) {
  return cause == "timeout" ? "decode_seconds" : "decode_memory";
}

// The helper ended: a typed failure naming the file it was on, or on to the
// comparison once every file is closed.
void RelinkProbeJob::decodeEnded(const QString& cause) {
  QString unanswered;
  for (size_t index = 0; index < plan.files.size(); ++index) {
    if (plan.files[index].format == "tpl") continue;
    if (!closings.count(int(index))) {
      unanswered = plan.files[index].name;
      break;
    }
  }
  if (cause.isEmpty() && unanswered.isEmpty()) {
    phase = Phase::Compare;
    return;
  }
  const QString where =
      unanswered.isEmpty() ? QString() : " on " + unanswered.left(255);
  if (cause == "timeout" || cause == "memory")
    fail("resource_limit", QString("The decoder reached its %1 bound%2 (limit %3).")
                               .arg(QString(cause == "timeout" ? "60 second"
                                                               : "1 GiB"))
                               .arg(where)
                               .arg(causeLimit(cause)));
  else if (cause == SandboxFailedCause)
    fail("native_error", "The decoder could not start under its sandbox.");
  else
    fail("invalid_asset",
         QString("The decoder %1%2.")
             .arg(QString(cause.isEmpty() ? "gave no answer" : "crashed"))
             .arg(where));
}

int RelinkProbeJob::pollDecode() {
  const bool running = helper->poll();
  for (const QByteArray& line : helper->takeLines()) acceptLine(line);
  if (running) return HelperPollMs;
  const QString cause = helper->cause();
  helper.reset();
  decodeEnded(cause);
  return terminal() ? -1 : 0;
}

// The exposed drawings of a level: every drawing a column of the top sheet or
// of a sub-xsheet shows.
std::set<TFrameId> exposedDrawings(const LevelUsage& usage) {
  std::set<TFrameId> exposed;
  for (const LevelUsageColumn& column : usage.columns)
    for (int row : column.rows)
      exposed.insert(column.column->getCell(row).m_frameId);
  return exposed;
}

QJsonValue sizeJson(int width, int height) {
  if (width <= 0 || height <= 0) return QJsonValue();
  return QJsonObject{{"width", width}, {"height", height}};
}

QJsonValue dpiJson(double x, double y) {
  if (x <= 0 || y <= 0) return QJsonValue();
  return QJsonObject{{"x", x}, {"y", y}};
}

// The digest relink binds to: everything the comparison says and the hash of
// every copy.
QString digestOf(const QJsonObject& outcome, const QString& revision,
                 const QString& levelId) {
  const QJsonObject state{{"revision", revision},
                          {"level_id", levelId},
                          {"outcome", outcome}};
  return QString::fromLatin1(
      QCryptographicHash::hash(QJsonDocument(state).toJson(
                                   QJsonDocument::Compact),
                               QCryptographicHash::Sha256)
          .toHex());
}

void RelinkProbeJob::compare(Document& document) {
  TXshLevel* level        = document.level(levelId);
  TXshSimpleLevel* simple = level->getSimpleLevel();
  const LevelUsage usage  = scanLevelUsage(document, level);
  const std::set<TFrameId> exposed = exposedDrawings(usage);
  QJsonArray found;
  QStringList corrupt;
  bool mixedSizes = false, limit = false;
  palette = QJsonObject{{"present", false},
                        {"styles", 0},
                        {"pages", 0},
                        {"admitted", true},
                        {"detail", QString()}};
  std::set<TFrameId> source;
  int width = 0, height = 0;
  double dpiX = 0, dpiY = 0;
  for (size_t index = 0; index < plan.files.size(); ++index) {
    const SourceFile& file = plan.files[index];
    if (file.format == "tpl") continue;
    const QJsonObject closing = closings[int(index)];
    const QString result      = closing.value("result").toString();
    if (result == "too_many_drawings") {
      limit = true;
      continue;
    }
    if (result != "decoded") corrupt.append(file.name);
    if (file.format == "png") {
      const TFrameId frame(file.number);
      if (result == "decoded") {
        const int w = closing.value("width").toInt();
        const int h = closing.value("height").toInt();
        if (width > 0 && (w != width || h != height)) mixedSizes = true;
        if (width == 0) {
          width = w;
          height = h;
          dpiX   = closing.value("dpi_x").toDouble();
          dpiY   = closing.value("dpi_y").toDouble();
        }
        try {
          DrawingCommon::rasterDimensions(w, h);
        } catch (const Error&) {
          limit = true;
        }
      }
      source.insert(frame);
      continue;
    }
    if (closing.value("palette").isObject())
      palette = closing.value("palette").toObject();
    for (const QJsonObject& line : drawingLines[int(index)]) {
      const QJsonObject id = line.value("drawing").toObject();
      const TFrameId frame(id.value("number").toInt(),
                           id.value("suffix").toString());
      const int w = line.value("width").toInt();
      const int h = line.value("height").toInt();
      if (line.value("result").toString() == "decoded" &&
          file.format == "tlv") {
        if (width > 0 && (w != width || h != height)) mixedSizes = true;
        if (width == 0) {
          width = w;
          height = h;
          dpiX   = line.value("dpi_x").toDouble();
          dpiY   = line.value("dpi_y").toDouble();
        }
      }
      if (file.format == "pli" && frame.getNumber() > DrawingCommon::kMaxVectorFrame)
        limit = true;
      source.insert(frame);
    }
  }
  const int sourceType = plan.kind == SourceKind::Vector
                             ? PLI_XSHLEVEL
                             : plan.kind == SourceKind::ToonzRaster
                                   ? TZP_XSHLEVEL
                                   : OVL_XSHLEVEL;
  const bool typeMatch = sourceType == simple->getType();
  std::set<TFrameId> covered, exposedMissing, unexposedMissing, added;
  for (const TFrameId& frame : simple->getFids()) {
    if (source.count(frame))
      covered.insert(frame);
    else if (exposed.count(frame))
      exposedMissing.insert(frame);
    else
      unexposedMissing.insert(frame);
  }
  for (const TFrameId& frame : source)
    if (!covered.count(frame)) added.insert(frame);
  if (!typeMatch)
    found.append(blocker("type_change",
                         QString("The level is %1; the source is %2.")
                             .arg(levelTypeName(simple->getType()),
                                  levelTypeName(plan.kind))));
  if (!usage.complete)
    found.append(blocker("inventory_incomplete", usage.reason));
  if (!exposedMissing.empty())
    found.append(blocker("exposed_missing",
                         QString("%1 exposed drawings are not in the source.")
                             .arg(exposedMissing.size())));
  if (!corrupt.isEmpty())
    found.append(blocker("source_corrupt",
                         "Cannot decode: " + corrupt.join(", ")));
  if (plan.kind != SourceKind::Raster && !palette.value("admitted").toBool())
    found.append(blocker("palette_not_admitted",
                         palette.value("detail").toString()));
  if (mixedSizes)
    found.append(blocker("mixed_sizes",
                         "The source drawings differ in size."));
  if (limit)
    found.append(blocker("profile_exceeded",
                         "The source leaves the persistence profile."));
  blockers = found;
  const LevelProperties* properties = simple->getProperties();
  const bool raster                 = simple->getType() != PLI_XSHLEVEL;
  const TDimension levelRes = raster ? properties->getImageRes() : TDimension();
  const TPointD levelDpi =
      !raster ? TPointD()
              : properties->getDpiPolicy() == LevelProperties::DP_CustomDpi
                    ? properties->getDpi()
                    : properties->getImageDpi();
  const QJsonValue levelSize = sizeJson(levelRes.lx, levelRes.ly);
  const QJsonValue sourceSize = sizeJson(width, height);
  const QJsonValue levelDpiJson  = dpiJson(levelDpi.x, levelDpi.y);
  const QJsonValue sourceDpiJson = dpiJson(dpiX, dpiY);
  QJsonArray sources;
  for (const SourceFile& file : plan.files)
    sources.append(QJsonObject{{"name", file.name},
                               {"bytes", double(file.bytes)},
                               {"sha256", file.sha256}});
  outcome = QJsonObject{
      {"level_id", levelId},
      {"type_match", typeMatch},
      {"source_type", levelTypeName(plan.kind)},
      {"covered", drawingIds(covered)},
      {"exposed_missing", drawingIds(exposedMissing)},
      {"unexposed_missing", drawingIds(unexposedMissing)},
      {"added", drawingIds(added)},
      {"palette", palette},
      {"size", QJsonObject{{"level", levelSize},
                           {"source", sourceSize},
                           {"same", levelSize == sourceSize}}},
      {"dpi", QJsonObject{{"level", levelDpiJson},
                          {"source", sourceDpiJson},
                          {"same", levelDpiJson == sourceDpiJson}}},
      {"blockers", blockers},
      {"sources", sources}};
  probeDigest = digestOf(outcome, common.revision, levelId);
  outcome.insert("probe_digest", probeDigest);
}

int RelinkProbeJob::step() {
  if (terminal()) return -1;
  try {
    if (common.startedMs < 0) common.startedMs = now();
    if (common.cancelRequested) return -1;
#ifdef BUILD_UI_PORT_TESTS
    // Test-only (--test-write-fault cast:relink_hold): the probe waits before
    // its first copy until it is canceled.
    if (context->writeFaultArmed("cast:relink_hold")) return HelperPollMs;
#endif
    if (now() - common.startedMs > ProbeDeadlineMs) {
      finish(State::DeadlineExceeded);
      return -1;
    }
    Document& document = context->document(common.documentId);
    if (document.revisionText() != common.revision)
      throw Error("revision_changed",
                  "The document changed after the relink probe began.",
                  {{"revision", document.revisionText()}});
    if (phase == Phase::Copy) {
      copyChunk();
      return 0;
    }
    if (phase == Phase::Decode) {
      if (!helper) {
        startDecode();
        return HelperPollMs;
      }
      return pollDecode();
    }
    compare(document);
    finish(State::Completed);
  } catch (const Error& error) {
    fail(error.code, error.message);
  } catch (const std::exception& error) {
    fail("native_error", QString::fromUtf8(error.what()));
  }
  return -1;
}

TXshSimpleLevel* drawingLevel(Document& document, const QString& id) {
  TXshLevel* level        = document.level(id);
  TXshSimpleLevel* simple = level->getSimpleLevel();
  if (!simple || !drawingLevelType(simple->getType()))
    throw Error("unsupported_level",
                "Only vector, Toonz raster and raster levels are relinked.",
                {{"level_id", id}});
  return simple;
}

QJsonValue submitProbe(Context& context, const QJsonObject& params) {
  Document& document        = context.document(requiredString(params, "document_id"));
  const QString levelId     = requiredString(params, "level_id");
  drawingLevel(document, levelId);
  SourcePlan plan           = planSources(context, params);
  JobRegistry& registry     = jobRegistry(context);
  registry.admitAnalysis({}, 0);
  auto job       = std::make_shared<RelinkProbeJob>();
  job->context   = &context;
  job->levelId   = levelId;
  job->plan      = std::move(plan);
  job->directory = std::make_shared<PrivateDirectory>(
      context.scratchDirectory() + "/relink-probe-XXXXXX");
  if (!job->directory->isValid())
    throw Error("io_error", "Cannot create the relink probe's private folder.");
  job->common.id          = registry.newJobId();
  job->common.kind        = "relink_probe";
  job->common.lane        = JobLane::Analysis;
  job->common.documentId  = document.id;
  job->common.revision    = document.revisionText();
  job->common.request     = params;
  job->common.request.remove("operation_id");
  job->common.request.remove("expected_revision");
  job->common.submittedMs = registry.elapsedMs();
  context.markMutationStarted();
  registry.add(job);
  job->schedule(0);
  return job->record();
}

// ------------------------------------------------------------ the relink --

TFrameId frameOf(const QJsonObject& id) {
  return TFrameId(id.value("number").toInt(), id.value("suffix").toString());
}

// The completed, unchanged probe a relink applies.
std::shared_ptr<RelinkProbeJob> probeFor(Context& context, Document& document,
                                         const QString& levelId,
                                         const QJsonObject& params) {
  const QString id = requiredString(params, "probe_job_id");
  const auto job   = std::dynamic_pointer_cast<RelinkProbeJob>(
      retainedJobForResult(context, id));
  if (!job)
    throw Error("invalid_params", "The job is not a relink_probe job.",
                {{"job_id", id}, {"reason", "not_relink_probe"}});
  if (job->common.documentId != document.id)
    throw Error("invalid_params", "The probe read another document.",
                {{"job_id", id}, {"reason", "other_document"}});
  if (job->levelId != levelId)
    throw Error("invalid_params", "The probe was made for another level.",
                {{"job_id", id}, {"reason", "other_level"}});
  if (!job->completed())
    throw Error("result_unavailable", "The relink probe has not completed.",
                {{"job_id", id}, {"status", job->statusText()}});
  if (job->common.revision != document.revisionText())
    throw Error("revision_conflict",
                "The document changed after the relink probe; probe again.",
                {{"scope", "plan"},
                 {"job_revision", job->common.revision},
                 {"revision", document.revisionText()}});
  if (job->probeDigest != requiredString(params, "probe_digest"))
    throw Error("invalid_params", "probe_digest is not the probe's digest.",
                {{"job_id", id}, {"reason", "probe_digest"}});
  return job;
}

// A probe that lists a blocker applies nothing; the first blocker names the
// refusal.
void refuseBlockers(const RelinkProbeJob& job) {
  if (job.blockers.isEmpty()) return;
  static const std::map<QString, QString> codes{
      {"type_change", "incompatible_level"},
      {"exposed_missing", "missing_drawing"},
      {"source_corrupt", "invalid_asset"},
      {"inventory_incomplete", "resource_limit"}};
  const QString first =
      job.blockers.first().toObject().value("code").toString();
  const auto found = codes.find(first);
  throw Error(found == codes.end() ? QString("unsupported_level")
                                   : found->second,
              "The relink probe lists blockers; read its job.result.",
              {{"blockers", job.blockers}});
}

// What the probe's private copies become: the drawings with their images, the
// palette, the raster size and, for PNG files, the files to place.
struct Replacement final {
  TPaletteP palette;
  std::vector<std::pair<TFrameId, TImageP>> images;
  int width     = 0;
  int height    = 0;
  double dpi    = 0;
  QJsonArray sourceRows;
  QJsonArray copies;
  QStringList stagedCopies;
};

[[noreturn]] void copyChanged() {
  throw Error("artifacts_unavailable",
              "The probe's private copies changed; probe again.",
              {{"reason", "copy_changed"}});
}

// A .pli or .tlv copy decoded in this process, which the probe's helper has
// already decoded in full.
void loadLevelCopy(const RelinkProbeJob& job, Replacement& replacement) {
  const SourceFile* level = nullptr;
  for (const SourceFile& file : job.plan.files)
    if (file.format == "pli" || file.format == "tlv") level = &file;
  if (!level) copyChanged();
  TLevelReaderP reader(TFilePath(job.copyPath(*level).toStdWString()));
  const TLevelP info = reader ? reader->loadInfo() : TLevelP();
  if (!info || info->getFrameCount() == 0) copyChanged();
  if (info->getPalette())
    replacement.palette = TPaletteP(info->getPalette()->clone());
  for (auto entry = info->begin(); entry != info->end(); ++entry) {
    const TFrameId frame            = entry->first;
    const TImageReaderP frameReader = reader->getFrameReader(frame);
    const TImageP image = frameReader ? frameReader->load() : TImageP();
    if (!image)
      throw Error("invalid_asset", "A probed drawing cannot be decoded.",
                  {{"drawing", drawingId(frame)}});
    if (replacement.palette) image->setPalette(replacement.palette.getPointer());
    replacement.images.emplace_back(frame, image);
  }
  if (job.plan.kind != SourceKind::ToonzRaster) return;
  const TToonzImageP first = replacement.images.front().second;
  if (!first) copyChanged();
  replacement.width  = first->getSize().lx;
  replacement.height = first->getSize().ly;
  double dpiX = 0, dpiY = 0;
  first->getDpi(dpiX, dpiY);
  replacement.dpi = dpiX;
}

// The drawings of the probe's PNG copies, read, hashed and decoded once more
// as intake does, then compared with the probe's hashes.
void loadRasterCopies(Context& context, const RelinkProbeJob& job,
                      TXshSimpleLevel* level, const QString& staging,
                      Replacement& replacement) {
  IntakeSource source;
  source.selection     = job.plan.selection;
  source.directory     = job.plan.directory;
  source.readDirectory = job.directory->path();
  const LevelProperties* properties = level->getProperties();
  const TPointD levelDpi =
      properties->getDpiPolicy() == LevelProperties::DP_CustomDpi
          ? properties->getDpi()
          : properties->getImageDpi();
  replacement.dpi = levelDpi.x > 0 ? levelDpi.x : 120;
  std::vector<IntakeMember> members;
  for (const SourceFile& file : job.plan.files) {
    IntakeMember member;
    member.name       = file.name;
    member.number     = file.number;
    member.digits     = file.digits;
    member.bytes      = file.bytes;
    member.modifiedMs = file.modifiedMs;
    QFile copy(job.copyPath(file));
    if (!copy.open(QIODevice::ReadOnly)) copyChanged();
    member.header = readImageHeader(copy, file.name);
    member.status = "supported";
    members.push_back(member);
    source.members.push_back(member);
  }
  const std::vector<TFrameId> existing = level->getFids();
  for (size_t index = 0; index < members.size(); ++index) {
    IntakeCopy copy;
    try {
      copy = stageIntakeMember(context, source, members[index],
                               replacement.dpi, staging);
    } catch (const Error& error) {
      if (error.code == "source_changed") copyChanged();
      throw;
    }
    if (copy.sha256 != job.plan.files[index].sha256) copyChanged();
    TFrameId frame(members[index].number);
    const auto same = std::find(existing.begin(), existing.end(), frame);
    if (same != existing.end()) frame = *same;
    replacement.images.emplace_back(frame, copy.raster);
    replacement.sourceRows.append(
        intakeSourceRecord(source, members[index], copy));
    replacement.stagedCopies.append(copy.stagedCopy);
    replacement.copies.append(QJsonObject{
        {"drawing_id", drawingId(frame)},
        {"source_name", members[index].name},
        {"bytes", double(copy.bytes)},
        {"sha256", copy.sha256}});
  }
  replacement.width  = members.front().header.width;
  replacement.height = members.front().header.height;
}

void setToonzProperties(TXshSimpleLevel& level, const Replacement& replacement) {
  LevelProperties* properties = level.getProperties();
  properties->setImageRes(TDimension(replacement.width, replacement.height));
  if (level.getType() != TZP_XSHLEVEL || replacement.dpi <= 0) return;
  properties->setDpiPolicy(LevelProperties::DP_CustomDpi);
  properties->setDpi(replacement.dpi);
  properties->setImageDpi(TPointD(replacement.dpi, replacement.dpi));
}

// The new level as the persistence profile sees it, built aside from the
// document: its refusal changes nothing. Returns its asset estimate.
qint64 checkProfile(Context& context, Document& document, int type,
                    const Replacement& replacement) {
  auto staged = std::make_unique<TXshSimpleLevel>(L"relink");
  staged->setScene(document.scene.get());
  staged->setType(type);
  staged->setPath(newLevelPath(context, type == PLI_XSHLEVEL ? "pli" : "tlv"),
                  true);
  if (replacement.palette) staged->setPalette(replacement.palette.getPointer());
  for (const auto& entry : replacement.images)
    staged->setFrame(entry.first, entry.second);
  if (type == TZP_XSHLEVEL) setToonzProperties(*staged, replacement);
  try {
    validateDrawingProfile(staged.get());
  } catch (const Error& error) {
    throw Error("unsupported_level", error.message,
                {{"reason", "profile"}, {"profile_code", error.code}});
  }
  return automationLevelBytes(*staged);
}

QJsonObject previousSources(const QJsonObject& record) {
  QJsonArray sources;
  const QJsonArray recorded = record.value("sources").toArray();
  for (const QJsonValue& value : recorded) {
    if (sources.size() == MaxSourceFiles) break;
    const QJsonObject row = value.toObject();
    sources.append(QJsonObject{{"name", row.value("name")},
                               {"sha256", row.value("sha256")}});
  }
  const auto text = [&record](const char* key) {
    return record.value(key).isString() ? record.value(key) : QJsonValue();
  };
  return {{"recorded", !record.isEmpty()},
          {"storage", text("storage")},
          {"source_directory", text("source_directory")},
          {"sources", sources},
          {"sources_total", int(recorded.size())}};
}

// The intake record of a raster level after a relink: it describes the new
// copies, so intake.refresh and intake.provenance read what the level holds.
QJsonObject relinkedRecord(const RelinkProbeJob& job, const QJsonObject& record,
                           const Replacement& replacement,
                           const QString& revision) {
  QJsonArray from;
  for (const SourceFile& file : job.plan.files)
    from.append(QJsonObject{{"name", file.name},
                            {"bytes", double(file.bytes)},
                            {"sha256", file.sha256}});
  const bool sequence = job.plan.selection == "sequence";
  QJsonObject next    = record;
  next.insert("storage", "copy");
  next.insert("source_directory", job.plan.directory);
  next.insert("source_kind", "files");
  next.insert("snapshot", QJsonValue());
  next.insert("selection", job.plan.selection);
  next.insert("sequence_prefix",
              sequence ? QJsonValue(job.plan.prefix) : QJsonValue());
  next.insert("sequence_extension",
              sequence ? QJsonValue(job.plan.extension) : QJsonValue());
  next.insert("sources", replacement.sourceRows);
  next.insert("copies", replacement.copies);
  next.insert("relinked_from", QJsonObject{{"source_directory",
                                            job.plan.directory},
                                           {"sources", from},
                                           {"at_revision", revision}});
  next.remove("made_local");
  return next;
}

// Place each staged PNG under the new level path, never replacing; on a
// failure the files already placed are removed.
void placeCopies(const TFilePath& path, const Replacement& replacement,
                 QStringList& placed) {
  for (size_t index = 0; index < replacement.images.size(); ++index) {
    const QString target =
        path.withFrame(replacement.images[index].first).getQString();
    if (publishApproved(replacement.stagedCopies[int(index)], target) !=
        PublishResult::Published) {
      for (const QString& name : placed) QFile::remove(name);
      throw Error("io_error", "Cannot place a private copy in the level store.",
                  {{"drawing_id",
                    drawingId(replacement.images[index].first)}});
    }
    placed.append(target);
  }
}

void requireRoom(Document& document, TXshSimpleLevel* level,
                 const Replacement& replacement, qint64 stagedBytes) {
  const bool raster = level->getType() == OVL_XSHLEVEL;
  const qint64 added =
      raster ? qint64(replacement.images.size()) *
                   automationRasterBytes(replacement.width, replacement.height)
             : stagedBytes;
  requireAssetGrowth(
      *document.scene, added - automationLevelBytes(*level),
      int(replacement.images.size()) - int(level->getFrameCount()), 0);
}

QJsonValue relinkLevel(Context& context, const QJsonObject& params) {
  Document& document       = context.document(requiredString(params, "document_id"));
  const QString levelId    = requiredString(params, "level_id");
  TXshLevel* level         = document.level(levelId);
  TXshSimpleLevel* simple  = drawingLevel(document, levelId);
  const auto job           = probeFor(context, document, levelId, params);
  refuseBlockers(*job);
  const LevelUsage usage = scanLevelUsage(document, level);
  requireEditableUsage(document, usage);
  if (!job->copiesIntact()) copyChanged();
  std::vector<TFrameId> dropped;
  for (const QJsonValue& id : job->outcome.value("unexposed_missing").toArray())
    dropped.push_back(frameOf(id.toObject()));
  for (const TFrameId& frame : dropped)
    requireAutomationHookRemoval(document, *simple, frame);
  PrivateDirectory staging(context.scratchDirectory() + "/relink-XXXXXX");
  if (!staging.isValid())
    throw Error("io_error", "Cannot create a private staging directory.");
  Replacement replacement;
  qint64 stagedBytes = 0;
  if (simple->getType() == OVL_XSHLEVEL) {
    loadRasterCopies(context, *job, simple, staging.path(), replacement);
  } else {
    loadLevelCopy(*job, replacement);
    stagedBytes = checkProfile(context, document, simple->getType(), replacement);
  }
  requireRoom(document, simple, replacement, stagedBytes);
  const bool raster = simple->getType() == OVL_XSHLEVEL;
  const TFilePath path =
      newLevelPath(context, raster ? "png" : simple->getType() == PLI_XSHLEVEL
                                                ? "pli"
                                                : "tlv");
  QStringList placed;
  if (raster) placeCopies(path, replacement, placed);
  const QJsonObject record = document.intake.value(levelId);
  const QJsonObject previous = previousSources(record);
  context.markMutationStarted();
  try {
    simple->setPath(path, true);
    if (!raster && replacement.palette)
      simple->setPalette(replacement.palette.getPointer());
    for (const TFrameId& frame : dropped) simple->eraseFrame(frame);
    for (const auto& entry : replacement.images)
      simple->setFrame(entry.first, entry.second);
    if (raster || simple->getType() == TZP_XSHLEVEL)
      setToonzProperties(*simple, replacement);
    simple->setDirtyFlag(true);
    if (simple->getFrameCount() != int(replacement.images.size()))
      throw Error("native_error",
                  "The native level holds other drawings than the source.");
    if (raster && !record.isEmpty())
      document.intake.insert(
          levelId,
          relinkedRecord(*job, record, replacement, document.revisionText()));
  } catch (const std::exception& error) {
    for (const QString& name : placed) QFile::remove(name);
    throw Error("partially_applied",
                "The relink stopped part way: " + QString::fromUtf8(error.what()),
                {{"level_id", levelId},
                 {"drawings_replaced", job->outcome.value("covered")},
                 {"drawings_dropped", job->outcome.value("unexposed_missing")}});
  }
  return QJsonObject{
      {"changed", true},
      {"level_id", levelId},
      {"drawings_replaced", job->outcome.value("covered")},
      {"drawings_dropped", job->outcome.value("unexposed_missing")},
      {"drawings_added", job->outcome.value("added")},
      {"previous_sources", previous},
      {"consumers", CastShared::consumers(document)}};
}

// ------------------------------------------------------------- the catalog --

QJsonObject handleSchema(int maximum) {
  return {{"type", "string"},
          {"minLength", 1},
          {"maxLength", maximum},
          {"pattern", "^[A-Za-z0-9_-]+$"}};
}

}  // namespace

QJsonObject castWriteTool(const QString& name, const QString& description,
                          QJsonObject fields, QJsonArray required) {
  fields.insert("document_id", handleSchema(128));
  fields.insert("expected_revision",
                QJsonObject{{"type", "string"},
                            {"minLength", 1},
                            {"maxLength", 20},
                            {"pattern", "^(0|[1-9][0-9]*)$"}});
  fields.insert("operation_id", QJsonObject{{"type", "string"},
                                            {"minLength", 1},
                                            {"maxLength", 128}});
  required.prepend("document_id");
  required.append("expected_revision");
  required.append("operation_id");
  return operation(name, description, fields, required, true);
}

QJsonArray castRelinkOperations() {
  const QJsonObject text{{"type", "string"}, {"minLength", 1}, {"maxLength", 4096}};
  const QJsonObject names{{"type", "array"},
                          {"minItems", 1},
                          {"maxItems", MaxSourceFiles},
                          {"items", QJsonObject{{"type", "string"},
                                                {"minLength", 1},
                                                {"maxLength", 255}}}};
  return {
      castWriteTool(
          "cast.relink.probe",
          "Start a job that copies a replacement for a drawing level from an "
          "input root and decodes every drawing in a helper: covered, "
          "missing and added drawings, palette, size, DPI, blockers and a "
          "probe_digest. The level and the document are not changed.",
          {{"level_id", handleSchema(128)},
           {"source_directory", text},
           {"file_names", names},
           {"sequence_prefix", QJsonObject{{"type", "string"},
                                           {"minLength", 1},
                                           {"maxLength", 128}}},
           {"sequence_extension", QJsonObject{{"type", "string"},
                                              {"minLength", 1},
                                              {"maxLength", 8},
                                              {"pattern", "^[A-Za-z0-9]{1,8}$"}}}},
          {"level_id", "source_directory"}),
      castWriteTool(
          "cast.level.relink",
          "Replace a level's drawings and palette with the private copy of a "
          "completed probe. The level keeps its identity, name, tags, folder, "
          "collections and exposures; the input root is not read again.",
          {{"level_id", handleSchema(128)},
           {"probe_job_id", handleSchema(JobIdMaximumSize)},
           {"probe_digest", QJsonObject{{"type", "string"},
                                        {"minLength", 64},
                                        {"maxLength", 64},
                                        {"pattern", "^[0-9a-f]{64}$"}}}},
          {"level_id", "probe_job_id", "probe_digest"})};
}

QJsonValue executeCastRelink(Context& context, const QString& method,
                             const QJsonObject& params) {
  if (method == "cast.relink.probe") return submitProbe(context, params);
  if (method == "cast.level.relink") return relinkLevel(context, params);
  throw Error("unknown_method", "Unknown cast operation: " + method);
}

}  // namespace GroundzeroAutomation
