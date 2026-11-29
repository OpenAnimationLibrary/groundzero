#include "automation_palette_types.h"

#include "automation_drawing.h"
#include "automation_drawing_common.h"
#include "automation_files.h"

#include "tcolorstyles.h"
#include "tpalette.h"
#include "toonz/imagestyles.h"
#include "toonz/levelset.h"
#include "toonz/toonzscene.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QtEndian>

#include <set>

namespace GroundzeroAutomation {
namespace PaletteTypes {
namespace {

using namespace DrawingCommon;

constexpr qint64 kMaxPngBytes = 64 * 1024 * 1024;
constexpr int kMaxAxis        = 4096;
constexpr int kTextureIndex   = 7;
const char* const kPrefix     = "$scenefolder/assets/textures/";

QByteArray sha256(const QByteArray& bytes) {
  return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
}

// The style's texture path with forward slashes: TFilePath spells it with the
// platform's separator, and the document-owned form is matched and reported
// in one spelling on every platform.
QString codedPathOf(const TColorStyle& style) {
  return QDir::fromNativeSeparators(QString::fromStdWString(
      style.getParamValue(TColorStyle::TFilePath_tag(), kTextureIndex)
          .getWideString()));
}

struct PngFile final {
  QByteArray bytes;
  QByteArray hash;
  int width  = 0;
  int height = 0;
};

// The 33 bytes every PNG starts with: signature and the IHDR chunk.
void checkHeader(const QByteArray& bytes, int& width, int& height) {
  if (bytes.size() < 33 ||
      bytes.left(8) != QByteArray::fromHex("89504e470d0a1a0a") ||
      bytes.mid(12, 4) != "IHDR")
    throw Error("unsupported_format",
                "The texture is not a PNG file: only PNG is accepted",
                {{"format", "unknown"}});
  const auto* header = reinterpret_cast<const uchar*>(bytes.constData());
  const auto w       = qFromBigEndian<quint32>(header + 16);
  const auto h       = qFromBigEndian<quint32>(header + 20);
  if (header[24] > 8)
    throw Error("unsupported_precision",
                "The texture has more than 8 bits per channel",
                {{"format", "png"}, {"bit_depth", int(header[24])}});
  if (w == 0 || h == 0 || w > kMaxAxis || h > kMaxAxis)
    throw Error("resource_limit",
                "A texture is at most 4096 pixels on each axis");
  rasterDimensions(int(w), int(h));
  width  = int(w);
  height = int(h);
}

PngFile readPng(Context& context, const QString& requested) {
  const QString path = context.resolvePath(requested, false);
  const QString suffix = QFileInfo(path).suffix().toLower();
  if (suffix != "png")
    throw Error("unsupported_format",
                "A texture style takes a PNG file; " + suffix +
                    " files are refused, not converted",
                {{"format", suffix}});
  QFile file;
  const auto opened = openApprovedFile(file, path);
  if (opened != OpenResult::Opened)
    throw Error("io_error", "Cannot open the texture: " + file.errorString());
  if (file.size() > kMaxPngBytes)
    throw Error("resource_limit", "A texture file is at most 64 MiB");
  PngFile png;
  png.bytes = file.readAll();
  if (png.bytes.size() != file.size())
    throw Error("io_error", "Cannot read the whole texture file");
  checkHeader(png.bytes, png.width, png.height);
  png.hash = sha256(png.bytes);
  return png;
}

// The file the document owns: `$scenefolder/assets/textures/<sha>.png`, the
// same coded path in a draft, in a saved package and in its reopened copy.
// An existing file of that name must hold exactly these bytes.
void stage(ToonzScene& scene, const PngFile& png) {
  const QString coded = texturePathFor(png.hash);
  const QString path  = QString::fromStdWString(
      scene.decodeFilePath(TFilePath(coded.toStdWString())).getWideString());
  QFile existing;
  if (openApprovedFile(existing, path) == OpenResult::Opened) {
    if (existing.readAll() == png.bytes) return;
    throw Error("io_error",
                "A different file already holds this texture's name");
  }
  if (!QDir().mkpath(QFileInfo(path).absolutePath()))
    throw Error("io_error", "Cannot create the document's texture folder");
  QSaveFile out(path);
  if (!out.open(QIODevice::WriteOnly) || out.write(png.bytes) != png.bytes.size() ||
      !out.commit())
    throw Error("io_error", "Cannot copy the texture into the document");
}

std::unique_ptr<TColorStyle> textureStyle(const PngFile& png,
                                          const QString& name) {
  std::unique_ptr<TColorStyle> style(TColorStyle::create(4));
  style->setName(name.toStdWString());
  style->setParamValue(
      kTextureIndex, TFilePath(texturePathFor(png.hash).toStdWString()));
  return style;
}

QString styleNameOf(const QJsonObject& params) {
  const QString name = requiredString(params, "name");
  if (name.size() > 128 || name.startsWith('|') || name.contains(QChar::Null))
    invalid(
        "Style names must have at most 128 characters, contain no NUL, and "
        "not begin with the native studio-palette marker |");
  return name;
}

// Every texture path the styles and keys of a palette name.
std::set<QString> texturesOf(TPalette* palette) {
  std::set<QString> paths;
  const auto add = [&paths](const TColorStyle* style) {
    if (style && style->getTagId() == 4) paths.insert(codedPathOf(*style));
  };
  for (int id = 0; id < palette->getStyleCount(); ++id) {
    add(palette->getStyle(id));
    for (const auto& key : palette->getStyleAnimation(id))
      add(key.second.style.getPointer());
  }
  return paths;
}

std::set<QString> texturesOf(ToonzScene& scene) {
  std::set<QString> paths;
  TLevelSet* levels = scene.getLevelSet();
  for (int index = 0; index < levels->getLevelCount(); ++index) {
    TXshSimpleLevel* level = levels->getLevel(index)->getSimpleLevel();
    if (!level || level->getType() == OVL_XSHLEVEL || !level->getPalette())
      continue;
    const auto found = texturesOf(level->getPalette());
    paths.insert(found.begin(), found.end());
  }
  return paths;
}

QByteArray readTextureFile(ToonzScene& scene, const QString& coded) {
  const QString path = QString::fromStdWString(
      scene.decodeFilePath(TFilePath(coded.toStdWString())).getWideString());
  QFile file;
  if (openApprovedFile(file, path) != OpenResult::Opened ||
      file.size() > kMaxPngBytes)
    return QByteArray();
  return file.readAll();
}

QJsonObject createTexture(Context& context, Document& document,
                          const QJsonObject& params) {
  SceneScope scope(document.scene.get());
  auto* level       = simpleLevel(document, params);
  auto* original    = paletteFor(level, true);
  const bool vector = level->getType() == PLI_XSHLEVEL;
  const Kind& row   = *kindOfTag(4);
  if (!(row.palettes & (vector ? Vector : Raster)))
    throw Error("unsupported_style",
                "Texture styles are not admitted in this kind of palette",
                {{"kind", "texture"}, {"reason", "palette_kind"}});
  const QString name = styleNameOf(params);
  const int page     = integer(params, "page_index", 0,
                               original->getPageCount() - 1);
  if (original->getStyleCount() >= kMaxStyles)
    throw Error("resource_limit", "Palette already contains 4096 styles");
  const PngFile png = readPng(context, requiredString(params, "path"));
  requireAssetGrowth(*document.scene, AutomationStyleBytes + png.bytes.size());
  std::unique_ptr<TColorStyle> style = textureStyle(png, name);
  style->setColorParamValue(0, color(params.value("color").toObject(), false));
  editStyle(*style, params.value("params").toArray(), QJsonArray(),
            "palette.texture_style.create");
  stage(*document.scene, png);
  style = canonicalCopy(context, *style, vector);
  const TPaletteP palette(original->clone());
  const int id = palette->addStyle(style.release());
  if (id < 0)
    throw Error("resource_limit", "Native palette refused the style");
  palette->getPage(page)->addStyle(id);
  publishPalette(context, level, palette);
  QJsonObject result = describeStyle(palette.getPointer(), id, true);
  result.insert("texture",
                QJsonObject{{"file_sha256", "sha256:" + QString(png.hash)},
                            {"width", png.width},
                            {"height", png.height},
                            {"coded_path", texturePathFor(png.hash)}});
  return result;
}

}  // namespace

SceneScope::SceneScope(ToonzScene* scene) { TImageStyle::setCurrentScene(scene); }

SceneScope::~SceneScope() { TImageStyle::setCurrentScene(nullptr); }

QString texturePathFor(const QByteArray& hexSha256) {
  return QString(kPrefix) + QString::fromLatin1(hexSha256) + ".png";
}

QString textureHash(const QString& codedPath) {
  static const QRegularExpression pattern(
      "^\\$scenefolder/assets/textures/([0-9a-f]{64})\\.png$");
  const auto match = pattern.match(codedPath);
  return match.hasMatch() ? match.captured(1) : QString();
}

QJsonValue textureInfo(ToonzScene* scene, const TColorStyle& style) {
  if (!scene || style.getTagId() != 4) return QJsonValue();
  const QString coded = codedPathOf(style);
  const QString hash  = textureHash(coded);
  if (hash.isEmpty()) return QJsonValue();
  const QByteArray bytes = readTextureFile(*scene, coded);
  int width = 0, height = 0;
  try {
    if (QString::fromLatin1(sha256(bytes)) != hash) return QJsonValue();
    checkHeader(bytes, width, height);
  } catch (const Error&) {
    return QJsonValue();
  }
  return QJsonObject{{"file_sha256", "sha256:" + hash},
                     {"width", width},
                     {"height", height}};
}

void writeTextureFiles(ToonzScene& scene, const QString& directory) {
  for (const QString& coded : texturesOf(scene)) {
    const QString hash = textureHash(coded);
    const QByteArray bytes = hash.isEmpty() ? QByteArray()
                                            : readTextureFile(scene, coded);
    if (bytes.isEmpty() || QString::fromLatin1(sha256(bytes)) != hash)
      throw Error("package_write_failed",
                  "A texture style's file is missing or changed",
                  {{"file", coded}});
    const QString path = QDir(directory).filePath(
        QString(coded).replace("$scenefolder/", ""));
    if (!QDir().mkpath(QFileInfo(path).absolutePath()))
      throw Error("package_write_failed",
                  "Cannot create the package texture folder");
    QFile out(path);
    if (!out.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
        out.write(bytes) != bytes.size())
      throw Error("package_write_failed", "Cannot copy a texture file",
                  {{"file", coded}});
  }
}

void requireTextureFiles(ToonzScene& scene) {
  for (const QString& coded : texturesOf(scene)) {
    const QString hash = textureHash(coded);
    const QByteArray bytes = hash.isEmpty() ? QByteArray()
                                            : readTextureFile(scene, coded);
    if (bytes.isEmpty() || QString::fromLatin1(sha256(bytes)) != hash)
      throw Error("invalid_package",
                  "A texture file is missing or differs from its recorded "
                  "hash",
                  {{"section", "textures"}, {"file", coded}});
  }
}

QJsonObject createTextureStyle(Context& context, Document& document,
                               const QJsonObject& params) {
  return createTexture(context, document, params);
}

}  // namespace PaletteTypes
}  // namespace GroundzeroAutomation
