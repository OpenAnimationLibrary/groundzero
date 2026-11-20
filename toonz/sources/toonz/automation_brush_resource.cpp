#include "automation_brush_preset.h"
#include "automation_drawing_common.h"
#include "automation_shared.h"
#include "automation_shared_parse.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>

#include <algorithm>

namespace GroundzeroAutomation {
using namespace DrawingCommon;

namespace {

constexpr int kMaxResources        = 4096;
constexpr int kMaxDepth            = 4;
constexpr qint64 kMaxResourceBytes = 16 * 1024 * 1024;

struct ResourceKind final {
  QString kind;
  QString folder;  // below the library root, as the editor looks for it
  QStringList suffixes;
};

// Where the editor finds each kind of brush resource in its library folder
// (mypaintbrushstyle.cpp, imagestyles.cpp, tvectorbrushstyle.cpp,
// fullcolorbrushtool.cpp).
const std::vector<ResourceKind>& resourceKinds() {
  static const std::vector<ResourceKind> kinds{
      {"mypaint_brush", "mypaint brushes", {"myb"}},
      {"texture", "textures", {"png", "jpg", "jpeg", "bmp", "tif", "tiff"}},
      {"vector_brush", "vector brushes", {"pli"}},
      {"tip", "brushtips", {"png", "jpg", "jpeg", "bmp", "tif", "tiff"}}};
  return kinds;
}

const ResourceKind* kindOfPath(const QString& path) {
  const QString suffix = QFileInfo(path).suffix().toLower();
  for (const ResourceKind& kind : resourceKinds())
    if (path.startsWith(kind.folder + "/") && kind.suffixes.contains(suffix))
      return &kind;
  return nullptr;
}

struct Found final {
  QString kind, path;
  qint64 size = 0;
};

void walk(const QString& directory, const QString& relative,
          const ResourceKind& kind, int depth, std::vector<Found>& found) {
  const SharedFolder folder = readSharedFolder(directory);
  for (const EntryInfo& entry : folder.entries) {
    const QString path         = relative + "/" + entry.fileName();
    const SharedEntryKind type = sharedEntryKind(entry);
    if (type == SharedEntryKind::Folder && depth < kMaxDepth)
      walk(entry.absoluteFilePath(), path, kind, depth + 1, found);
    if (type != SharedEntryKind::File ||
        !kind.suffixes.contains(entry.suffix().toLower()))
      continue;
    if (int(found.size()) >= kMaxResources)
      throw Error("resource_limit",
                  "The library holds more than 4096 brush "
                  "resources of these kinds.");
    found.push_back({kind.kind, path, entry.size()});
  }
}

std::vector<Found> listAll(const QString& root, const QString& only) {
  std::vector<Found> found;
  for (const ResourceKind& kind : resourceKinds()) {
    if (!only.isEmpty() && only != kind.kind) continue;
    const QString directory = QDir(root).filePath(kind.folder);
    if (!QFileInfo(directory).isDir()) continue;
    walk(resolveSharedPath(root, {kind.folder}), kind.folder, kind, 1, found);
  }
  std::sort(found.begin(), found.end(),
            [](const Found& a, const Found& b) { return a.path < b.path; });
  return found;
}

QJsonObject listResources(Context& context, const QJsonObject& params) {
  const QString root   = sharedRootPath(context, "library");
  const int offset     = integerParam(params, "offset", 0, kMaxResources, 0);
  const int limit      = integerParam(params, "limit", 1, 256, 64);
  const auto resources = listAll(root, params.value("kind").toString());
  QJsonArray page;
  for (int i = offset; i < int(resources.size()) && page.size() < limit; ++i)
    page.append(QJsonObject{{"kind", resources[i].kind},
                            {"path", resources[i].path},
                            {"size", resources[i].size}});
  const int next = offset + page.size();
  return {{"root", "library"},
          {"resources", page},
          {"total", int(resources.size())},
          {"next_offset",
           next < int(resources.size()) ? QJsonValue(next) : QJsonValue()}};
}

// The presets that name the resource, from the brush_presets root when it is
// granted; complete only when every preset file was read.
QJsonObject usedBy(Context& context, const QString& path) {
  QJsonArray users;
  bool complete = true;
  QJsonObject listing;
  try {
    listing = executeBrushPreset(context, "brush.preset.list",
                                 {{"root", "brush_presets"}, {"limit", 256}})
                  .toObject();
  } catch (const Error&) {
    return {{"used_by", users}, {"used_by_complete", false}};
  }
  for (const QJsonValue& file : listing.value("files").toArray())
    if (file.toObject().value("parse") == "failed") complete = false;
  if (!listing.value("next_offset").isNull()) complete = false;
  const QString name = QFileInfo(path).completeBaseName();
  for (const QJsonValue& value : listing.value("presets").toArray()) {
    const QJsonObject preset = value.toObject();
    const QJsonObject record =
        executeBrushPreset(context, "brush.preset.inspect",
                           {{"root", "brush_presets"},
                            {"engine", preset.value("engine")},
                            {"name", preset.value("name")},
                            {"occurrence", preset.value("occurrence")}})
            .toObject();
    for (const QJsonValue& resource : record.value("resources").toArray()) {
      const QString named = resource.toObject().value("path").toString();
      if (named == path || QFileInfo(named).completeBaseName() == name) {
        users.append(QJsonObject{{"engine", preset.value("engine")},
                                 {"name", preset.value("name")},
                                 {"occurrence", preset.value("occurrence")}});
        break;
      }
    }
  }
  return {{"used_by", users}, {"used_by_complete", complete}};
}

QJsonObject inspectResource(Context& context, const QJsonObject& params) {
  const QString root       = sharedRootPath(context, "library");
  const QString path       = requiredString(params, "path");
  const ResourceKind* kind = kindOfPath(path);
  if (!kind)
    throw Error("invalid_path",
                "A brush resource lies in mypaint brushes, textures, vector "
                "brushes or brushtips and has one of their extensions.");
  const SharedFile file = readSharedFile(
      resolveSharedPath(root, sharedSegments(path, false)), kMaxResourceBytes);
  QJsonObject summary{{"bytes", file.bytes.size()}};
  if (kind->kind == "mypaint_brush")
    summary = parseSharedFile(context, "brush_resource:mypaint", file.bytes,
                              "unsupported_preset");
  QJsonObject result{{"root", "library"},
                     {"kind", kind->kind},
                     {"path", path},
                     {"file_revision", file.revision},
                     {"summary", summary}};
  const QJsonObject users = usedBy(context, path);
  for (auto it = users.begin(); it != users.end(); ++it)
    result.insert(it.key(), it.value());
  return result;
}

QJsonObject kindSchema() {
  return choice({"mypaint_brush", "texture", "vector_brush", "tip"});
}

}  // namespace

QJsonObject brushResourceSummary(Context& context) {
  QFile file(QDir(context.workspace()).filePath("input.myb"));
  if (!file.open(QIODevice::ReadOnly))
    throw Error("rejected", "The MyPaint brush cannot be read.");
  QJsonParseError error{};
  const QJsonDocument document =
      QJsonDocument::fromJson(file.readAll(), &error);
  if (error.error != QJsonParseError::NoError || !document.isObject())
    throw Error("rejected", "The MyPaint brush is not a JSON object.");
  const QJsonObject brush = document.object();
  return {{"version", brush.value("version").toInt()},
          {"settings", brush.value("settings").toObject().size()},
          {"group", brush.value("group").toString().left(256)},
          {"comment", brush.value("comment").toString().left(1024)}};
}

QJsonArray brushResourceOperations() {
  QJsonArray tools;
  tools.append(operation(
      "brush.resource.list",
      "List the brush resources of the granted library root, where the "
      "editor looks for them: MyPaint brushes (mypaint brushes/*.myb), "
      "textures, vector brushes (*.pli) and brush tips, each with its kind, "
      "root-relative path and size, paged with offset and limit.",
      {{"root", choice({"library"})},
       {"kind", kindSchema()},
       {"offset", range(0, kMaxResources)},
       {"limit", range(1, 256)}},
      {"root"}));
  tools.append(operation(
      "brush.resource.inspect",
      "Inspect one brush resource of the library root: its file revision, a "
      "summary parsed in the parse helper for MyPaint brushes, and the "
      "brush presets of the brush_presets root that name it (used_by, "
      "used_by_complete).",
      {{"root", choice({"library"})},
       {"path",
        QJsonObject{
            {"type", "string"}, {"minLength", 1}, {"maxLength", 1024}}}},
      {"root", "path"}));
  return tools;
}

QJsonValue executeBrushResource(Context& context, const QString& method,
                                const QJsonObject& params) {
  if (method == "brush.resource.list") return listResources(context, params);
  if (method == "brush.resource.inspect")
    return inspectResource(context, params);
  throw Error("method_not_found",
              "Unknown brush resource operation: " + method);
}

}  // namespace GroundzeroAutomation
