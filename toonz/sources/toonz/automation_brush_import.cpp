#include "automation_brush_preset.h"
#include "automation_drawing_common.h"
#include "automation_files.h"
#include "automation_journal.h"
#include "automation_shared.h"
#include "automation_shared_parse.h"

#include "toonz/abrparser.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QUuid>

namespace GroundzeroAutomation {
using namespace DrawingCommon;

namespace {

constexpr qint64 kMaxImportBytes = 16 * 1024 * 1024;
constexpr int kMaxTips           = 256;

const QMap<QString, QString>& kindFolders() {
  static const QMap<QString, QString> folders{
      {"mypaint_brush", "mypaint brushes"},
      {"texture", "textures"},
      {"vector_brush", "vector brushes"},
      {"tip", "brushtips"}};
  return folders;
}

const QMap<QString, QStringList>& kindSuffixes() {
  static const QMap<QString, QStringList> suffixes{
      {"mypaint_brush", {"myb"}},
      {"texture", {"png", "jpg", "jpeg", "bmp", "tif", "tiff"}},
      {"vector_brush", {"pli"}},
      {"tip", {"png", "jpg", "jpeg", "bmp", "tif", "tiff"}}};
  return suffixes;
}

void requireLibraryWritable(const Context& context) {
  const auto grant = context.sharedRoots.constFind("library");
  if (grant == context.sharedRoots.constEnd() || !grant->writable)
    throw Error("root_unavailable",
                "Resource imports need --shared-write library.",
                {{"reason", "not_writable"}});
}

QByteArray readInput(Context& context, const QString& relative) {
  QFile source;
  const QString path = context.resolvePath(relative, false);
  if (openApprovedFile(source, path) != OpenResult::Opened)
    throw Error("asset_unavailable", "The import source cannot be read.");
  if (source.size() > kMaxImportBytes)
    throw Error("resource_limit", "The import source passes 16 MiB.");
  return source.readAll();
}

// R-DUR: before the first resource is published, the intent naming every
// new file {folder/name, bytes} of the import.
void recordResourceIntent(Context& context, const QString& root,
                          const QList<QPair<QString, QByteArray>>& files) {
  QJsonArray rows;
  for (const auto& file : files)
    rows.append(sharedIntentFile(file.first, QJsonValue(),
                                 sha256Revision(file.second)));
  recordSharedIntent(context, "library", root, rows, QString());
}

// Refuses a resource name that is not a safe file name or is taken in its
// folder, before anything is recorded or written.
void requireNewResource(const QString& root, const QString& folder,
                        const QString& name) {
  if (!safeSharedName(name))
    throw Error("invalid_path", "The resource name is not a safe file name.",
                {{"name", name}});
  if (QFileInfo::exists(QDir(root).filePath(folder + "/" + name)))
    throw Error("already_exists", "A resource of this name exists.",
                {{"path", folder + "/" + name}});
}

// Creates the folder of a kind under the root when it is missing, then
// publishes `bytes` there under `name`, never replacing.
QString publishResource(Context& context, const QString& root,
                        const QString& folder, const QString& name,
                        const QByteArray& bytes) {
  requireNewResource(root, folder, name);
  QDir(root).mkpath(folder);
  const QString directory = resolveSharedPath(root, {folder});
  const QString target    = QDir(directory).filePath(name);
  if (QFileInfo::exists(target))
    throw Error("already_exists", "A resource of this name exists.",
                {{"path", folder + "/" + name}});
  const QString staged = QDir(directory).filePath(
      ".groundzero-stage-" +
      QUuid::createUuid().toString(QUuid::WithoutBraces));
  recordSharedStage(context, "library", root, staged);
  // The staged file goes on every exit, a failed staging included.
  struct Cleanup final {
    QString staged;
    ~Cleanup() { QFile::remove(staged); }
  } cleanup{staged};
  QFile stage(staged);
  if (!stage.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
      writeFaultFires(context, "brush:stage") ||
      stage.write(bytes) != bytes.size() || !stage.flush())
    throw Error("io_error", "Cannot stage the resource.");
  stage.close();
  context.markMutationStarted();
  const PublishResult published = publishApproved(staged, target);
  if (published == PublishResult::Exists)
    throw Error("already_exists", "A resource of this name appeared.",
                {{"path", folder + "/" + name}});
  if (published != PublishResult::Published)
    throw Error("io_error", "The resource could not be published.");
  return folder + "/" + name;
}

QJsonObject importResource(Context& context, const QJsonObject& params) {
  requireLibraryWritable(context);
  const QString root = sharedRootPath(context, "library");
  const QString kind = requiredString(params, "kind");
  const QString path = requiredString(params, "path");
  const QString name = params.contains("name") ? requiredString(params, "name")
                                               : QFileInfo(path).fileName();
  if (!kindSuffixes().value(kind).contains(QFileInfo(name).suffix().toLower()))
    throw Error("invalid_path",
                "The name does not carry an extension of its kind.",
                {{"kind", kind}});
  const QByteArray bytes = readInput(context, path);
  QJsonObject summary{{"bytes", bytes.size()}};
  if (kind == "mypaint_brush")
    summary = parseSharedFile(context, "brush_resource:mypaint", bytes,
                              "unsupported_preset");
  const QString folder = kindFolders().value(kind);
  requireNewResource(root, folder, name);
  recordResourceIntent(context, root, {{folder + "/" + name, bytes}});
  const QString published = publishResource(context, root, folder, name, bytes);
  return {{"root", "library"},
          {"kind", kind},
          {"path", published},
          {"file_revision", sha256Revision(bytes)},
          {"summary", summary}};
}

QJsonObject importAbr(Context& context, const QJsonObject& params) {
  requireLibraryWritable(context);
  const QString root     = sharedRootPath(context, "library");
  const QByteArray bytes = readInput(context, requiredString(params, "path"));
  const QJsonObject tips =
      parseSharedFile(context, "abr_tips", bytes, "unsupported_preset");
  const QString prefix = params.value("prefix").toString();
  QJsonArray decoded   = tips.value("tips").toArray();
  // Every name is checked before the first tip is published.
  QStringList names;
  for (const QJsonValue& value : decoded) {
    const QString name =
        prefix + value.toObject().value("name").toString() + ".png";
    if (!safeSharedName(name) || names.contains(name))
      throw Error("invalid_path", "A tip name is not a safe, unique file name.",
                  {{"name", name}});
    if (QFileInfo::exists(QDir(root).filePath("brushtips/" + name)))
      throw Error("already_exists", "A tip of this name exists.",
                  {{"path", "brushtips/" + name}});
    names.append(name);
  }
  QList<QPair<QString, QByteArray>> files;
  for (int i = 0; i < decoded.size(); ++i)
    files.append(
        {"brushtips/" + names.at(i),
         QByteArray::fromBase64(
             decoded.at(i).toObject().value("png").toString().toLatin1())});
  recordResourceIntent(context, root, files);
  QJsonArray imported;
  for (int i = 0; i < decoded.size(); ++i) {
    const QJsonObject tip = decoded.at(i).toObject();
    imported.append(
        QJsonObject{{"path", publishResource(context, root, "brushtips",
                                             names.at(i), files.at(i).second)},
                    {"width", tip.value("width")},
                    {"height", tip.value("height")},
                    {"spacing", tip.value("spacing")}});
  }
  return {{"root", "library"},
          {"abr_version", tips.value("version")},
          {"imported", imported},
          {"computed_brushes_skipped", tips.value("computed_brushes")},
          {"samples_skipped", tips.value("skipped_samples")},
          {"warnings", tips.value("warnings")}};
}

QJsonObject pathSchema() {
  return {{"type", "string"}, {"minLength", 1}, {"maxLength", 4096}};
}

}  // namespace

QJsonObject abrTipsSummary(Context& context) {
  QFile file(QDir(context.workspace()).filePath("input.abr"));
  if (!file.open(QIODevice::ReadOnly))
    throw Error("rejected", "The ABR file cannot be read.");
  const QByteArray bytes = file.readAll();
  AbrParser::Result result;
  std::string error;
  if (!AbrParser::parseAbr(reinterpret_cast<const unsigned char*>(bytes.data()),
                           size_t(bytes.size()), result, error))
    throw Error("rejected", QString::fromStdString(error));
  if (int(result.tips.size()) > kMaxTips)
    throw Error("resource_limit", "The ABR file holds more than 256 tips.");
  QJsonArray tips;
  for (const AbrParser::Tip& tip : result.tips) {
    // The editor reads a tip without transparency as the inverse of its
    // luminance: coverage becomes dark on white.
    QImage image(tip.width, tip.height, QImage::Format_Grayscale8);
    for (int y = 0; y < tip.height; ++y)
      for (int x = 0; x < tip.width; ++x)
        image.scanLine(y)[x] =
            uchar(255 - tip.pixels[size_t(y) * tip.width + x]);
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    tips.append(QJsonObject{{"name", QString::fromStdString(tip.name)},
                            {"width", tip.width},
                            {"height", tip.height},
                            {"spacing", tip.spacing},
                            {"png", QString::fromLatin1(png.toBase64())}});
  }
  QJsonArray warnings;
  for (const std::string& warning : result.warnings)
    warnings.append(QString::fromStdString(warning).left(256));
  return {{"version", result.version},
          {"tips", tips},
          {"computed_brushes", result.computedBrushes},
          {"skipped_samples", result.skippedSamples},
          {"warnings", warnings}};
}

QJsonArray brushImportOperations() {
  QJsonArray tools;
  tools.append(operation(
      "brush.resource.import",
      "Copy a brush resource from an input root into the writable library "
      "root, in the folder where the editor looks for its kind (mypaint "
      "brushes, textures, vector brushes, brushtips), never replacing a "
      "file; a MyPaint brush is parsed in the helper first.",
      {{"root", choice({"library"})},
       {"kind", choice({"mypaint_brush", "texture", "vector_brush", "tip"})},
       {"path", pathSchema()},
       {"name", boundedNameSchema(120, true)}},
      {"root", "kind", "path", "operation_id"}, true));
  tools.append(operation(
      "brush.tip.import_abr",
      "Import the sampled brush tips of a Photoshop .abr file from an input "
      "root into the library's brushtips folder as PNG images, each named "
      "after its tip, never replacing a file. Computed brushes and samples "
      "that cannot be decoded are counted, not imported.",
      {{"root", choice({"library"})},
       {"path", pathSchema()},
       {"prefix",
        QJsonObject{{"type", "string"}, {"minLength", 0}, {"maxLength", 32}}}},
      {"root", "path", "operation_id"}, true));
  return tools;
}

QJsonValue executeBrushImport(Context& context, const QString& method,
                              const QJsonObject& params) {
  if (method == "brush.resource.import") return importResource(context, params);
  if (method == "brush.tip.import_abr") return importAbr(context, params);
  throw Error("method_not_found", "Unknown brush import operation: " + method);
}

}  // namespace GroundzeroAutomation
