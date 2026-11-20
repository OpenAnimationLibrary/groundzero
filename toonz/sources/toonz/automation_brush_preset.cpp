#include "automation_brush_preset.h"
#include "automation_drawing_common.h"
#include "automation_shared.h"
#include "automation_shared_parse.h"

#include "tfilepath.h"
#include "tstream.h"
#include "tools/brushpresetdata.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>

#include <map>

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

QJsonObject engineSchema() {
  return choice({"vector", "toonz_raster", "fullcolor"});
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
  QJsonObject inspect{
      {"root", choice({"brush_presets"})},
      {"engine", engineSchema()},
      {"name",
       QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 256}}},
      {"occurrence", range(1, kMaxPresets)}};
  tools.append(operation(
      "brush.preset.inspect",
      "Inspect one brush preset: its typed parameters, the style snapshot it "
      "carries and each resource it names, resolved inside the library root "
      "(found, missing, outside_root, non_ascii_lossy, unreadable). A name "
      "held by several presets needs occurrence.",
      inspect, {"root", "engine", "name"}));
  return tools;
}

QJsonValue executeBrushPreset(Context& context, const QString& method,
                              const QJsonObject& params) {
  if (method == "brush.preset.list") return listPresets(context, params);
  if (method == "brush.preset.inspect") return inspectPreset(context, params);
  throw Error("method_not_found", "Unknown brush preset operation: " + method);
}

}  // namespace GroundzeroAutomation
