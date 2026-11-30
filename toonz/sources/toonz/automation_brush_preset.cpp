#include "automation_brush_preset.h"
#include "automation_drawing_common.h"
#include "automation_files.h"
#include "automation_journal.h"
#include "automation_shared.h"
#include "automation_shared_parse.h"
#include "automation_studio_write.h"

#include "tfilepath.h"
#include "tstream.h"
#include "tools/brushpaintmode.h"
#include "tools/brushpresetdata.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QUuid>

#include <map>
#include <memory>

namespace GroundzeroAutomation {
using namespace DrawingCommon;

namespace {

constexpr qint64 kMaxPresetFileBytes = 4 * 1024 * 1024;
constexpr int kMaxPresets            = 4096;

// The three preset files of the editor's configuration folder, by engine.
const std::map<QString, QString>& presetFiles() {
  static const std::map<QString, QString> files{
      {"vector", "brush_vector.txt"},
      {"toonz_raster", "brush_toonzraster.txt"},
      {"fullcolor", "brush_raster.txt"}};
  return files;
}

QString text(const std::wstring& value) {
  return QString::fromStdWString(value);
}

QString utf8(const std::string& value) { return QString::fromStdString(value); }

QString digestOfFile(const QString& path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly))
    throw Error("rejected", "A record could not be written back.");
  return "sha256:" +
         QString::fromLatin1(QCryptographicHash::hash(
                                 file.readAll(), QCryptographicHash::Sha256)
                                 .toHex());
}

// The record as the native serializer writes it alone: what record_digest
// pins.
template <class Data>
QString recordDigest(Data data, const QString& scratch) {
  {
    TOStream os(TFilePath(scratch.toStdWString()));
    os.openChild("brush");
    os << static_cast<TPersist&>(data);
    os.closeChild();
  }
  return digestOfFile(scratch);
}

QJsonObject minMax(double minimum, double maximum) {
  return {{"min", minimum}, {"max", maximum}};
}

QJsonArray resources(const std::vector<std::pair<QString, std::string>>& all) {
  QJsonArray result;
  for (const auto& [kind, path] : all)
    if (!path.empty())
      result.append(QJsonObject{{"kind", kind}, {"path", utf8(path)}});
  return result;
}

QJsonObject styleSnapshot(int version, bool snapshot, int tag,
                          const std::string& brushId,
                          const std::vector<std::pair<int, double>>& params) {
  QJsonArray values;
  for (const auto& [index, value] : params)
    values.append(QJsonObject{{"index", index}, {"value", value}});
  return {{"info_version", version},
          {"present", snapshot},
          {"tag", tag},
          {"brush_id", utf8(brushId)},
          {"parameters", values}};
}

QJsonObject recordJson(const VectorBrushData& data, const QString& scratch) {
  return {{"name", text(data.m_name)},
          {"record_digest", recordDigest(data, scratch)},
          {"parameters", QJsonObject{{"size", minMax(data.m_min, data.m_max)},
                                     {"accuracy", data.m_acc},
                                     {"smooth", data.m_smooth},
                                     {"draw_order", data.m_drawOrder},
                                     {"break_sharp_angles", data.m_breakAngles},
                                     {"pressure_sensitivity", data.m_pressure},
                                     {"cap", data.m_cap},
                                     {"join", data.m_join},
                                     {"miter_limit", data.m_miter},
                                     {"fluid_width", data.m_fluidWidth},
                                     {"paint_mode", data.m_paintMode}}},
          {"style",
           styleSnapshot(data.m_styleInfoVersion, data.m_hasStyleSnapshot,
                         data.m_snapshotStyleTagId, data.m_snapshotBrushIdName,
                         data.m_snapshotParams)},
          {"resources", resources({{"texture", data.m_texturePath},
                                   {"style_file", data.m_snapshotFilePath}})}};
}

QJsonObject recordJson(const BrushData& data, const QString& scratch) {
  return {
      {"name", text(data.m_name)},
      {"record_digest", recordDigest(data, scratch)},
      {"parameters",
       QJsonObject{{"size", minMax(data.m_min, data.m_max)},
                   {"smooth", data.m_smooth},
                   {"hardness", data.m_hardness},
                   {"opacity", minMax(data.m_opacityMin, data.m_opacityMax)},
                   {"pencil", data.m_pencil},
                   {"pressure_sensitivity", data.m_pressure},
                   {"draw_order", data.m_drawOrder},
                   {"modifier_size", data.m_modifierSize},
                   {"modifier_opacity", data.m_modifierOpacity},
                   {"modifier_eraser", data.m_modifierEraser},
                   {"modifier_lock_alpha", data.m_modifierLockAlpha},
                   {"eraser_mode", data.m_eraserMode},
                   {"assistants", data.m_assistants}}},
      {"style",
       styleSnapshot(data.m_styleInfoVersion, data.m_hasStyleSnapshot,
                     data.m_snapshotStyleTagId, data.m_snapshotBrushIdName,
                     data.m_snapshotParams)},
      {"resources", resources({{"mypaint_brush", data.m_myPaintPath},
                               {"texture", data.m_texturePath},
                               {"style_file", data.m_snapshotFilePath}})}};
}

// Whether the editor's manager writes the file back byte for byte: load,
// save into a copy, compare.
template <class Manager>
bool lossless(const QString& input, const QString& copy) {
  QFile::remove(copy);
  if (!QFile::copy(input, copy)) return false;
  Manager manager;
  manager.load(TFilePath(copy.toStdWString()));
  manager.save();
  QFile a(input), b(copy);
  return a.open(QIODevice::ReadOnly) && b.open(QIODevice::ReadOnly) &&
         a.readAll() == b.readAll();
}

template <class Data, class Manager>
QJsonObject summarizeFile(const QString& input, const QString& scratch,
                          PresetRecords<Data> (*read)(const TFilePath&)) {
  const PresetRecords<Data> file = read(TFilePath(input.toStdWString()));
  if (int(file.records.size()) > kMaxPresets)
    throw Error("resource_limit", "The file holds more than 4096 presets.");
  QJsonArray records;
  for (const Data& data : file.records)
    records.append(recordJson(data, scratch + "/record.txt"));
  return {{"records", records},
          {"damaged", file.damaged},
          {"lossless", !file.damaged &&
                           lossless<Manager>(input, scratch + "/resaved.txt")}};
}

[[noreturn]] void refuse(const QString& code, const QString& message,
                         const QJsonObject& details = {}) {
  throw Error(code, message, details);
}

QString requiredEngine(const QJsonObject& params) {
  const QString engine = params.value("engine").toString();
  if (!presetFiles().count(engine))
    refuse("invalid_params",
           "engine must be vector, toonz_raster or fullcolor");
  return engine;
}

// One preset file of the brush_presets root, read once, hashed and parsed
// in the helper.
struct PresetFile final {
  QString engine;
  QString name;
  QString revision;  // empty when absent
  QString parse;     // lossless, normalizable, failed or absent
  QString cause;
  QJsonArray records;
};

PresetFile readPresetFile(Context& context, const QString& root,
                          const QString& engine) {
  PresetFile file;
  file.engine        = engine;
  file.name          = presetFiles().at(engine);
  const QString path = QDir(root).filePath(file.name);
  if (!QFileInfo::exists(path)) {
    file.parse = "absent";
    return file;
  }
  const SharedFile shared =
      readSharedFile(resolveSharedPath(root, {file.name}), kMaxPresetFileBytes);
  file.revision = shared.revision;
  try {
    const QJsonObject summary = parseSharedFile(
        context, "brush_preset:" + engine, shared.bytes, "unsupported_preset");
    file.records = summary.value("records").toArray();
    file.parse   = summary.value("damaged").toBool()    ? "failed"
                   : summary.value("lossless").toBool() ? "lossless"
                                                        : "normalizable";
    if (summary.value("damaged").toBool())
      file.cause = "reading stopped at a damaged record";
  } catch (const Error& error) {
    if (error.code != "unsupported_preset") throw;
    file.parse = "failed";
    file.cause = error.details.value("cause").toString(error.message);
  }
  return file;
}

// A resource reference resolved inside the library root, never outside it.
QString resourceStatus(Context& context, const QString& path) {
  for (const QChar c : path)
    if (c.unicode() > 127) return "non_ascii_lossy";
  if (QDir::isAbsolutePath(path)) return "outside_root";
  QString library;
  try {
    library = sharedRootPath(context, "library");
  } catch (const Error&) {
    return "missing";
  }
  try {
    resolveSharedPath(library, sharedSegments(path, false));
    return "found";
  } catch (const Error& error) {
    if (error.code == "not_found") return "missing";
    if (error.code == "path_denied") return "outside_root";
    return "unreadable";
  }
}

QJsonObject listPresets(Context& context, const QJsonObject& params) {
  const QString root = sharedRootPath(context, "brush_presets");
  const int offset   = integerParam(params, "offset", 0, 3 * kMaxPresets, 0);
  const int limit    = integerParam(params, "limit", 1, 256, 64);
  QJsonArray files, presets;
  int index = 0;
  for (const auto& [engine, name] : presetFiles()) {
    if (params.contains("engine") && params.value("engine") != engine) continue;
    const PresetFile file = readPresetFile(context, root, engine);
    files.append(QJsonObject{
        {"engine", engine},
        {"path", file.name},
        {"file_revision",
         file.revision.isEmpty() ? QJsonValue() : QJsonValue(file.revision)},
        {"parse", file.parse},
        {"cause", file.cause.isEmpty() ? QJsonValue() : QJsonValue(file.cause)},
        {"preset_count", file.records.size()}});
    std::map<QString, int> seen;
    for (const QJsonValue& value : file.records) {
      const QJsonObject record = value.toObject();
      const QString preset     = record.value("name").toString();
      const int occurrence     = ++seen[preset];
      if (index++ < offset || presets.size() >= limit) continue;
      presets.append(
          QJsonObject{{"engine", engine},
                      {"name", preset},
                      {"occurrence", occurrence},
                      {"record_digest", record.value("record_digest")}});
    }
  }
  return {{"root", "brush_presets"},
          {"files", files},
          {"presets", presets},
          {"next_offset", offset + presets.size() < index
                              ? QJsonValue(offset + presets.size())
                              : QJsonValue()}};
}

QJsonObject inspectPreset(Context& context, const QJsonObject& params) {
  const QString root    = sharedRootPath(context, "brush_presets");
  const QString engine  = requiredEngine(params);
  const QString name    = requiredString(params, "name");
  const PresetFile file = readPresetFile(context, root, engine);
  if (file.parse == "absent" || file.parse == "failed")
    refuse(file.parse == "absent" ? "not_found" : "unsupported_preset",
           "The preset file cannot be read: " + file.parse,
           {{"parse", file.parse}, {"cause", file.cause}});
  QJsonArray matches;
  for (const QJsonValue& value : file.records)
    if (value.toObject().value("name").toString() == name)
      matches.append(value);
  if (matches.isEmpty()) refuse("not_found", "No preset has this name.");
  if (matches.size() > 1 && !params.contains("occurrence"))
    refuse("name_conflict",
           "Several presets have this name; give occurrence (1-based)",
           {{"occurrences", matches.size()}});
  const int occurrence = integerParam(params, "occurrence", 1, kMaxPresets, 1);
  if (occurrence > matches.size())
    refuse("not_found", "No preset has this occurrence of the name.");
  QJsonObject record = matches.at(occurrence - 1).toObject();
  QJsonArray resolved;
  for (const QJsonValue& value : record.value("resources").toArray()) {
    QJsonObject resource = value.toObject();
    resource.insert("status",
                    resourceStatus(context, resource.value("path").toString()));
    resolved.append(resource);
  }
  record.insert("resources", resolved);
  record.insert("engine", engine);
  record.insert("occurrence", occurrence);
  record.insert("file_revision", file.revision);
  record.insert("parse", file.parse);
  return record;
}

//-----------------------------------------------------------------------------
// Preset file writes (P2): revision pin, lossless rule, an edit made by the
// editor's own serializer in the helper, a re-parse, then an in-place
// replace with a recovery copy under the root's lock.

void requireWritable(const Context& context) {
  const auto grant = context.sharedRoots.constFind("brush_presets");
  if (grant == context.sharedRoots.constEnd() || !grant->writable)
    refuse("root_unavailable",
           "Preset writes need --shared-write brush_presets.",
           {{"reason", "not_writable"}});
}

void requireFileRevision(const QJsonObject& params, const PresetFile& file) {
  const QString expected = requiredString(params, "expected_file_revision");
  const QString current  = file.revision.isEmpty() ? "absent" : file.revision;
  if (expected != current)
    refuse("revision_conflict", "The preset file changed; list it again.",
           {{"file_revision", current}});
}

void requireLossless(const QJsonObject& params, const PresetFile& file) {
  if (file.parse == "failed")
    refuse("unsupported_preset", "The preset file cannot be read.",
           {{"cause", file.cause}});
  if (file.parse == "normalizable" && !params.value("normalize").toBool())
    refuse("unsupported_preset",
           "The editor would not write this file back as it is; pass "
           "normalize to let it.",
           {{"cause", "not_lossless"}});
}

// The record an update or delete names, pinned by its digest.
void requireRecord(const QJsonObject& params, const PresetFile& file) {
  const QString name   = requiredString(params, "name");
  const int occurrence = integerParam(params, "occurrence", 1, kMaxPresets, 1);
  int seen             = 0;
  for (const QJsonValue& value : file.records) {
    const QJsonObject record = value.toObject();
    if (record.value("name").toString() != name || ++seen != occurrence)
      continue;
    if (record.value("record_digest") != params.value("record_digest"))
      refuse("stale_target", "The preset changed; inspect it again.",
             {{"record_digest", record.value("record_digest")}});
    return;
  }
  refuse("not_found", "No preset has this name and occurrence.");
}

bool holdsName(const PresetFile& file, const QString& name) {
  for (const QJsonValue& value : file.records)
    if (value.toObject().value("name").toString() == name) return true;
  return false;
}

QByteArray editedBytes(Context& context, const PresetFile& file,
                       const QByteArray& current, QJsonObject op,
                       const QByteArray& source = QByteArray()) {
  op.insert("current_bytes", current.size());
  const QByteArray input   = QJsonDocument(op).toJson(QJsonDocument::Compact) +
                             "\n" + current + source;
  const QJsonObject edited = parseSharedFile(
      context, "brush_preset_edit:" + file.engine, input, "unsupported_preset");
  return QByteArray::fromBase64(edited.value("bytes").toString().toLatin1());
}

// The root-relative recovery name of a replaced file.
QString recoveryName(const PresetFile& file) {
  return ".groundzero-recovery/" + QFileInfo(file.name).completeBaseName() +
         "-" + file.revision.mid(7, 16) + ".txt";
}

// The presets root's cross-worker lock, which a later writer reclaims from a
// holder of this host whose process is gone, as for every shared root
// (D-LP-11). A live holder is refused as before: revision_conflict, locked.
std::unique_ptr<SharedRootLock> lockPresets(const Context& context,
                                            const QString& root) {
  try {
    return std::make_unique<SharedRootLock>(context, root, "brush_presets");
  } catch (const Error& error) {
    if (error.code != "locked") throw;
    refuse("revision_conflict", "Another writer holds the presets root.",
           {{"reason", "locked"}});
  }
}

QString commitPreset(Context& context, const QString& root,
                     const PresetFile& file, const QByteArray& bytes) {
  // A replacement needs the in-place replace, which some platforms' builds
  // lack: refuse it before the lock, the staging and the intent, so nothing is
  // left in the root and the refusal is not a failure after mutation.
  if (!file.revision.isEmpty())
    requireArea("io_error", "in_place_replace", {{"stage", "publish"}});
  QDir directory(root);
  const std::unique_ptr<SharedRootLock> lock = lockPresets(context, root);
  const QString staged =
      directory.filePath(".groundzero-stage-" +
                         QUuid::createUuid().toString(QUuid::WithoutBraces));
  // The staged file goes on every exit, a refused journal record included;
  // the lock after it.
  struct Cleanup final {
    QString staged;
    ~Cleanup() { QFile::remove(staged); }
  } cleanup{staged};
  recordSharedStage(context, "brush_presets", root, staged);
  QFile stage(staged);
  const bool written = stage.open(QIODevice::WriteOnly | QIODevice::NewOnly) &&
                       stage.write(bytes) == bytes.size() && stage.flush();
  stage.close();
  // R-DUR: the preset file and, for a replacement, its recovery copy.
  const QString planned = sha256Revision(bytes);
  const QString recovery =
      file.revision.isEmpty() ? QString() : recoveryName(file);
  const QJsonValue expected =
      file.revision.isEmpty() ? QJsonValue() : QJsonValue(file.revision);
  QJsonArray files{sharedIntentFile(file.name, expected, planned)};
  if (!recovery.isEmpty())
    files.append(sharedIntentFile(recovery, QJsonValue(), file.revision));
  recordSharedIntent(context, "brush_presets", root, files,
                     recovery.isEmpty() ? QString() : ".groundzero-recovery");
  context.markMutationStarted();
  bool done = false;
  if (written && file.revision.isEmpty()) {
    done = publishApproved(staged, directory.filePath(file.name)) ==
           PublishResult::Published;
  } else if (written) {
    directory.mkpath(".groundzero-recovery");
    const ReplaceResult replaced =
        replaceApproved(staged, directory.filePath(file.name),
                        directory.filePath(recovery), file.revision);
    if (replaced == ReplaceResult::Unsupported)
      throw areaUnavailable("io_error", "in_place_replace",
                            {{"stage", "publish"}});
    done = replaced == ReplaceResult::Replaced;
  }
  if (!done)
    refuse("io_error", "The preset file could not be replaced.",
           {{"stage", "publish"}});
  return recovery;
}

QJsonObject writePresets(Context& context, const QJsonObject& params,
                         const QJsonObject& op, const QByteArray& source) {
  requireWritable(context);
  const QString root    = sharedRootPath(context, "brush_presets");
  const QString engine  = requiredEngine(params);
  const PresetFile file = readPresetFile(context, root, engine);
  requireFileRevision(params, file);
  if (!file.revision.isEmpty()) requireLossless(params, file);
  const QString action = op.value("action").toString();
  if (action == "update" || action == "delete") requireRecord(params, file);
  const QString created = action == "create" ? op.value("name").toString()
                                             : op.value("rename").toString();
  QJsonArray added      = op.value("names").toArray();
  if (!created.isEmpty()) added.append(created);
  for (const QJsonValue& name : added)
    if (holdsName(file, name.toString()))
      refuse("name_conflict", "A preset of this name exists.",
             {{"name", name}});
  const QByteArray current =
      file.revision.isEmpty()
          ? QByteArray()
          : readSharedFile(resolveSharedPath(root, {file.name}),
                           kMaxPresetFileBytes)
                .bytes;
  const QByteArray bytes = editedBytes(context, file, current, op, source);
  if (bytes.size() > kMaxPresetFileBytes)
    refuse("resource_limit", "The preset file would pass 4 MiB.");
  // The written file must read back as the editor wrote it.
  const QJsonObject reread = parseSharedFile(context, "brush_preset:" + engine,
                                             bytes, "unsupported_preset");
  if (!reread.value("lossless").toBool())
    refuse("native_error", "The edited preset file does not read back.");
  const QString recovery = commitPreset(context, root, file, bytes);
  QJsonArray presets;
  for (const QJsonValue& value : reread.value("records").toArray())
    presets.append(QJsonObject{
        {"name", value.toObject().value("name")},
        {"record_digest", value.toObject().value("record_digest")}});
  return {{"root", "brush_presets"},
          {"engine", engine},
          {"path", file.name},
          {"file_revision_before",
           file.revision.isEmpty() ? QJsonValue() : QJsonValue(file.revision)},
          {"file_revision", sha256Revision(bytes)},
          {"recovery_path",
           recovery.isEmpty() ? QJsonValue() : QJsonValue(recovery)},
          {"normalized", file.parse == "normalizable"},
          {"presets", presets},
          {"warning",
           "A running editor writes this file from its own memory when it next "
           "saves presets; reopen its preset list first."}};
}

QJsonObject createPreset(Context& context, const QJsonObject& params) {
  QJsonObject op{{"action", "create"},
                 {"name", requiredString(params, "name")},
                 {"parameters", params.value("parameters").toObject()}};
  if (params.contains("duplicate_of"))
    op.insert("duplicate_of", params.value("duplicate_of"));
  return writePresets(context, params, op, {});
}

QJsonObject updatePreset(Context& context, const QJsonObject& params) {
  QJsonObject op{{"action", "update"},
                 {"name", requiredString(params, "name")},
                 {"occurrence", params.value("occurrence").toInt(1)},
                 {"parameters", params.value("parameters").toObject()}};
  if (params.contains("rename")) op.insert("rename", params.value("rename"));
  return writePresets(context, params, op, {});
}

QJsonObject deletePreset(Context& context, const QJsonObject& params) {
  return writePresets(context, params,
                      {{"action", "delete"},
                       {"name", requiredString(params, "name")},
                       {"occurrence", params.value("occurrence").toInt(1)}},
                      {});
}

QJsonObject importPresets(Context& context, const QJsonObject& params) {
  QFile source;
  const QString path =
      context.resolvePath(requiredString(params, "path"), false);
  if (openApprovedFile(source, path) != OpenResult::Opened)
    refuse("asset_unavailable", "The import source cannot be read.");
  if (source.size() > kMaxPresetFileBytes)
    refuse("resource_limit", "The import source passes 4 MiB.");
  const QByteArray bytes = source.readAll();
  // Closed before the write: on Windows an open read handle that does not
  // share deletion makes the presets file's replace refuse it as changed.
  source.close();
  const QJsonObject parsed =
      parseSharedFile(context, "brush_preset:" + requiredEngine(params), bytes,
                      "unsupported_preset");
  if (parsed.value("damaged").toBool())
    refuse("unsupported_preset", "The import source has a damaged record.",
           {{"cause", "damaged"}});
  const QJsonArray wanted = params.value("names").toArray();
  QJsonArray names;
  for (const QJsonValue& value : parsed.value("records").toArray()) {
    const QJsonValue name = value.toObject().value("name");
    if ((wanted.isEmpty() || wanted.contains(name)) && !names.contains(name))
      names.append(name);
  }
  for (const QJsonValue& name : wanted)
    if (!names.contains(name))
      refuse("not_found", "The import source has no preset of this name.",
             {{"name", name}});
  return writePresets(context, params, {{"action", "import"}, {"names", names}},
                      bytes);
}

QJsonObject engineSchema() {
  return choice({"vector", "toonz_raster", "fullcolor"});
}

QJsonObject strictPair() {
  const QJsonObject number{{"type", "number"}};
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties", QJsonObject{{"min", number}, {"max", number}}},
          {"required", QJsonArray{"min", "max"}}};
}

//-----------------------------------------------------------------------------
// The helper's side of a preset file edit (P2): fresh records, the editor's
// own manager, its own save.

void setParameters(VectorBrushData& data, const QJsonObject& parameters) {
  const QJsonObject size = parameters.value("size").toObject();
  if (!size.isEmpty())
    data.m_min = size.value("min").toDouble(),
    data.m_max = size.value("max").toDouble();
  auto number = [&parameters](const char* key, double& field) {
    if (parameters.contains(key)) field = parameters.value(key).toDouble();
  };
  auto integer = [&parameters](const char* key, int& field) {
    if (parameters.contains(key)) field = parameters.value(key).toInt();
  };
  auto flag = [&parameters](const char* key, bool& field) {
    if (parameters.contains(key)) field = parameters.value(key).toBool();
  };
  number("accuracy", data.m_acc);
  number("smooth", data.m_smooth);
  integer("draw_order", data.m_drawOrder);
  flag("break_sharp_angles", data.m_breakAngles);
  flag("pressure_sensitivity", data.m_pressure);
  integer("cap", data.m_cap);
  integer("join", data.m_join);
  integer("miter_limit", data.m_miter);
  integer("fluid_width", data.m_fluidWidth);
  integer("paint_mode", data.m_paintMode);
}

void setParameters(BrushData& data, const QJsonObject& parameters) {
  const QJsonObject size = parameters.value("size").toObject();
  if (!size.isEmpty())
    data.m_min = size.value("min").toDouble(),
    data.m_max = size.value("max").toDouble();
  const QJsonObject opacity = parameters.value("opacity").toObject();
  if (!opacity.isEmpty())
    data.m_opacityMin = opacity.value("min").toDouble(),
    data.m_opacityMax = opacity.value("max").toDouble();
  auto number = [&parameters](const char* key, double& field) {
    if (parameters.contains(key)) field = parameters.value(key).toDouble();
  };
  auto flag = [&parameters](const char* key, bool& field) {
    if (parameters.contains(key)) field = parameters.value(key).toBool();
  };
  number("smooth", data.m_smooth);
  number("hardness", data.m_hardness);
  flag("pencil", data.m_pencil);
  flag("pressure_sensitivity", data.m_pressure);
  if (parameters.contains("draw_order"))
    data.m_drawOrder = parameters.value("draw_order").toInt();
}

template <class Data>
int findRecord(const std::vector<Data>& records, const QString& name,
               int occurrence) {
  int seen = 0;
  for (size_t i = 0; i < records.size(); ++i)
    if (text(records[i].m_name) == name && ++seen == occurrence) return int(i);
  throw Error("rejected", "The preset to edit is not in the file.");
}

// Applies one edit to the records and writes them with the editor's manager
// (a set by name, sorted, one record per name).
template <class Data, class Manager>
QJsonObject editFile(const QString& folder, const QJsonObject& op,
                     const QByteArray& current, const QByteArray& source,
                     PresetRecords<Data> (*read)(const TFilePath&)) {
  std::vector<Data> records;
  const QString currentPath = folder + "/current.txt";
  if (!current.isEmpty()) {
    QFile file(currentPath);
    if (!file.open(QIODevice::WriteOnly) ||
        file.write(current) != current.size())
      throw Error("rejected", "Cannot stage the preset file.");
    file.close();
    records = read(TFilePath(currentPath.toStdWString())).records;
  }
  const QString action = op.value("action").toString();
  const QString name   = op.value("name").toString();
  if (action == "create") {
    Data data(name.toStdWString());
    if (op.contains("duplicate_of")) {
      const QJsonObject from = op.value("duplicate_of").toObject();
      data        = records[findRecord(records, from.value("name").toString(),
                                       from.value("occurrence").toInt(1))];
      data.m_name = name.toStdWString();
    }
    setParameters(data, op.value("parameters").toObject());
    records.push_back(data);
  } else if (action == "update" || action == "delete") {
    const int index =
        findRecord(records, name, op.value("occurrence").toInt(1));
    if (action == "delete")
      records.erase(records.begin() + index);
    else {
      if (op.contains("rename"))
        records[index].m_name = op.value("rename").toString().toStdWString();
      setParameters(records[index], op.value("parameters").toObject());
    }
  } else if (action == "import") {
    const QString sourcePath = folder + "/source.txt";
    QFile file(sourcePath);
    if (!file.open(QIODevice::WriteOnly) || file.write(source) != source.size())
      throw Error("rejected", "Cannot stage the import source.");
    file.close();
    const QJsonArray names = op.value("names").toArray();
    for (const Data& data : read(TFilePath(sourcePath.toStdWString())).records)
      if (names.isEmpty() || names.contains(text(data.m_name)))
        records.push_back(data);
  } else {
    throw Error("rejected", "Unknown preset edit.");
  }
  const QString out = folder + "/edited.txt";
  QFile::remove(out);
  Manager manager;
  manager.load(TFilePath(out.toStdWString()));
  for (const Data& data : records) manager.addPreset(data);
  manager.save();
  QFile written(out);
  if (!written.open(QIODevice::ReadOnly))
    throw Error("rejected", "The edited preset file was not written.");
  const QByteArray bytes = written.readAll();
  QJsonArray names;
  for (const Data& data : manager.presets()) names.append(text(data.m_name));
  return {{"bytes", QString::fromLatin1(bytes.toBase64())}, {"presets", names}};
}

}  // namespace

namespace {

QJsonObject writeProperties() {
  return {{"root", choice({"brush_presets"})},
          {"engine", engineSchema()},
          {"expected_file_revision",
           QJsonObject{{"type", "string"},
                       {"minLength", 6},
                       {"maxLength", 71},
                       {"pattern", "^(absent|sha256:[0-9a-f]{64})$"}}},
          {"normalize", typed("boolean")}};
}

// The editor writes preset names as text into its preset files: no control
// characters.
QJsonObject nameSchema() { return boundedNameSchema(256, true); }

QJsonObject parametersSchema() {
  const QJsonObject number{{"type", "number"}};
  const QJsonObject flag{{"type", "boolean"}};
  const QJsonObject pair = strictPair();
  // The indices and limits of the vector brush tool's own properties.
  const QJsonObject choiceOfThree = range(0, 2);
  return {
      {"type", "object"},
      {"additionalProperties", false},
      {"properties",
       QJsonObject{{"size", pair},
                   {"opacity", pair},
                   {"accuracy", number},
                   {"smooth", number},
                   {"hardness", number},
                   {"draw_order", choiceOfThree},
                   {"break_sharp_angles", flag},
                   {"pressure_sensitivity", flag},
                   {"pencil", flag},
                   {"cap", choiceOfThree},
                   {"join", choiceOfThree},
                   {"miter_limit", range(0, 100)},
                   {"fluid_width", range(0, 100)},
                   {"paint_mode", range(0, BrushPaintMode::kModeCount - 1)}}}};
}

void writeCatalog(QJsonArray& tools) {
  const QStringList common{"root", "engine", "expected_file_revision",
                           "operation_id"};
  QJsonObject create = writeProperties();
  create.insert("name", nameSchema());
  create.insert("parameters", parametersSchema());
  create.insert(
      "duplicate_of",
      QJsonObject{
          {"type", "object"},
          {"additionalProperties", false},
          {"properties", QJsonObject{{"name", nameSchema()},
                                     {"occurrence", range(1, kMaxPresets)}}},
          {"required", QJsonArray{"name"}}});
  tools.append(operation(
      "brush.preset.create",
      "Add a brush preset to a preset file of the writable brush_presets "
      "root, from explicit parameters or a duplicate of a preset, written "
      "by the editor's own serializer. The file is pinned by "
      "expected_file_revision (absent for a new file); a file the editor "
      "would not write back as it is needs normalize; an existing name is "
      "name_conflict. The replaced file is kept in .groundzero-recovery.",
      create, QJsonArray::fromStringList(common + QStringList{"name"}), true));
  QJsonObject update = writeProperties();
  update.insert("name", nameSchema());
  update.insert("occurrence", range(1, kMaxPresets));
  update.insert("record_digest",
                QJsonObject{{"type", "string"},
                            {"minLength", 71},
                            {"maxLength", 71},
                            {"pattern", "^sha256:[0-9a-f]{64}$"}});
  QJsonObject remove = update;
  update.insert("rename", nameSchema());
  update.insert("parameters", parametersSchema());
  tools.append(operation(
      "brush.preset.update",
      "Rename a brush preset or change its parameters, pinned by its "
      "record_digest and the file's expected_file_revision; written by the "
      "editor's serializer with a recovery copy of the replaced file.",
      update,
      QJsonArray::fromStringList(common + QStringList{"name", "record_digest"}),
      true));
  tools.append(operation(
      "brush.preset.delete",
      "Delete a brush preset, pinned by its record_digest and the file's "
      "expected_file_revision; the replaced file is kept in "
      ".groundzero-recovery.",
      remove,
      QJsonArray::fromStringList(common + QStringList{"name", "record_digest"}),
      true));
  QJsonObject import = writeProperties();
  import.insert(
      "path",
      QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 4096}});
  import.insert("names", QJsonObject{{"type", "array"},
                                     {"items", nameSchema()},
                                     {"minItems", 0},
                                     {"maxItems", 256}});
  tools.append(operation(
      "brush.preset.import",
      "Copy brush presets from a preset file in an input root into the "
      "writable brush_presets root: every preset, or those named. A name the "
      "root already holds is name_conflict; the replaced file is kept in "
      ".groundzero-recovery.",
      import, QJsonArray::fromStringList(common + QStringList{"path"}), true));
}

}  // namespace

QJsonObject brushPresetSummary(Context& context, const QString& engine) {
  const QString input   = QDir(context.workspace()).filePath("input.txt");
  const QString scratch = context.workspace();
  if (engine == "vector")
    return summarizeFile<VectorBrushData, VectorBrushPresetManager>(
        input, scratch, &readVectorBrushPresets);
  if (engine == "toonz_raster" || engine == "fullcolor")
    return summarizeFile<BrushData, BrushPresetManager>(input, scratch,
                                                        &readBrushPresets);
  throw Error("rejected", "Unknown preset engine.");
}

QJsonArray brushPresetOperations() {
  QJsonArray tools;
  QJsonObject list{{"root", choice({"brush_presets"})},
                   {"engine", engineSchema()},
                   {"offset", range(0, 3 * kMaxPresets)},
                   {"limit", range(1, 256)}};
  tools.append(operation(
      "brush.preset.list",
      "List the brush presets of the granted brush_presets root: the "
      "editor's three preset files (brush_vector.txt, brush_toonzraster.txt, "
      "brush_raster.txt) with each file's revision and parse state "
      "(lossless when the editor would write it back byte for byte, "
      "normalizable, failed, absent), and each preset's engine, name, "
      "occurrence among presets of that name and record_digest. Paged with "
      "offset and limit.",
      list, {"root"}));
  QJsonObject inspect{{"root", choice({"brush_presets"})},
                      {"engine", engineSchema()},
                      {"name", nameSchema()},
                      {"occurrence", range(1, kMaxPresets)}};
  tools.append(operation(
      "brush.preset.inspect",
      "Inspect one brush preset: its typed parameters, the style snapshot it "
      "carries and each resource it names, resolved inside the library root "
      "(found, missing, outside_root, non_ascii_lossy, unreadable). A name "
      "held by several presets needs occurrence.",
      inspect, {"root", "engine", "name"}));
  writeCatalog(tools);
  return tools;
}

QJsonValue executeBrushPreset(Context& context, const QString& method,
                              const QJsonObject& params) {
  if (method == "brush.preset.list") return listPresets(context, params);
  if (method == "brush.preset.inspect") return inspectPreset(context, params);
  if (method == "brush.preset.create") return createPreset(context, params);
  if (method == "brush.preset.update") return updatePreset(context, params);
  if (method == "brush.preset.delete") return deletePreset(context, params);
  if (method == "brush.preset.import") return importPresets(context, params);
  throw Error("method_not_found", "Unknown brush preset operation: " + method);
}

QJsonObject brushPresetEdit(Context& context, const QString& engine) {
  QFile input(QDir(context.workspace()).filePath("input.txt"));
  if (!input.open(QIODevice::ReadOnly))
    throw Error("rejected", "The preset edit cannot be read.");
  const QByteArray all     = input.readAll();
  const int line           = all.indexOf('\n');
  const QJsonObject op     = QJsonDocument::fromJson(all.left(line)).object();
  const int currentSize    = op.value("current_bytes").toInt();
  const QByteArray current = all.mid(line + 1, currentSize);
  const QByteArray source  = all.mid(line + 1 + currentSize);
  const QString folder     = context.workspace();
  if (engine == "vector")
    return editFile<VectorBrushData, VectorBrushPresetManager>(
        folder, op, current, source, &readVectorBrushPresets);
  return editFile<BrushData, BrushPresetManager>(folder, op, current, source,
                                                 &readBrushPresets);
}

}  // namespace GroundzeroAutomation
