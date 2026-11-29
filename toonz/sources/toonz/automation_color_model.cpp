#include "automation_color_model.h"

#include "automation_drawing.h"
#include "automation_drawing_common.h"
#include "automation_intake.h"
#include "automation_shared.h"

#include "tcolorstyles.h"
#include "timage.h"
#include "tlevel.h"
#include "tlevel_io.h"
#include "tpalette.h"
#include "trasterimage.h"
#include "tundo.h"
#include "toonz/palettecmd.h"
#include "toonz/toonzscene.h"
#include "toonz/tpalettehandle.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>

#include <functional>
#include <vector>

namespace GroundzeroAutomation {
using namespace DrawingCommon;
namespace {

constexpr qint64 ImageBytes = 16 * 1024 * 1024;
constexpr int ImageSide     = 8192;
const QString PrivateFolder = "color-models";

QString sha256Of(const QByteArray& bytes) {
  return "sha256:" + QString::fromLatin1(QCryptographicHash::hash(
                                             bytes, QCryptographicHash::Sha256)
                                             .toHex());
}

[[noreturn]] void unavailable(const QString& message, const QString& reason) {
  throw Error("asset_unavailable", message, {{"reason", reason}});
}

// The bytes of the colour model image a palette names, through the scene.
QByteArray modelBytes(ToonzScene* scene, TPalette& palette) {
  const TFilePath path = palette.getRefImgPath();
  const QString file =
      (scene ? scene->decodeFilePath(path) : path).getQString();
  QFile image(file);
  if (!QFileInfo(file).isFile() || !image.open(QIODevice::ReadOnly))
    unavailable("The colour model image cannot be read.", "missing_image");
  if (image.size() > ImageBytes)
    unavailable("The colour model image exceeds 16 MiB.", "too_large");
  return image.readAll();
}

struct Target final {
  Document& document;
  TXshSimpleLevel* level;
  TPalette* palette;
  QString levelId;
};

Target levelTarget(Context& context, const QJsonObject& params, bool write) {
  Document& document = context.document(requiredString(params, "document_id"));
  auto* level        = simpleLevel(document, params);
  TPalette* palette  = paletteFor(level, write);
  if (!palette->getGlobalName().empty())
    throw Error("unsupported_palette",
                "Studio palettes are not given colour models here.",
                {{"reason", "studio_palette"}});
  return {document, level, palette, requiredString(params, "level_id")};
}

QJsonArray pickedStyles(TPalette& palette) {
  QJsonArray ids;
  for (int id = 1; id < palette.getStyleCount(); ++id)
    if (palette.getStyle(id)->getPickedPosition().pos != TPoint())
      ids.append(id);
  return ids;
}

QJsonObject modelState(ToonzScene* scene, TPalette& palette) {
  QJsonObject state{{"present", !palette.getRefImgPath().isEmpty()},
                    {"asset_revision", QJsonValue()},
                    {"width", QJsonValue()},
                    {"height", QJsonValue()},
                    {"frames", QJsonArray()},
                    {"picked_style_ids", pickedStyles(palette)}};
  if (palette.getRefImgPath().isEmpty()) return state;
  try {
    const QByteArray bytes   = modelBytes(scene, palette);
    const ImageHeader header = readImageHeader(bytes, "color-model.png");
    state.insert("asset_revision", sha256Of(bytes));
    if (header.valid && header.width <= ImageSide &&
        header.height <= ImageSide) {
      state.insert("width", header.width);
      state.insert("height", header.height);
    }
  } catch (const Error&) {
    // A missing image is reported by its null revision.
  }
  return state;
}

QJsonObject effects(const Target& target, bool changed, const QString& change) {
  const QJsonValue document =
      changed ? QJsonValue(QJsonObject{
                    {"level_ids", QJsonArray{target.levelId}},
                    {"change", change},
                    {"exposures", "all_exposures_of_listed_levels"}})
              : QJsonValue();
  return {{"document", document},
          {"shared_files", QJsonArray()},
          {"recovery", QJsonArray()},
          {"native_undo", "none"}};
}

// Runs a native palette command on a private handle, then removes from this
// worker's own undo history every step the command added: worker documents
// have no editor history (amendment AM-LP-S5-1).
void withPrivateHandle(TPalette* palette,
                       const std::function<void(TPaletteHandle&)>& command) {
  TUndoManager* history = TUndoManager::manager();
  const int before      = history->getHistoryCount();
  TPaletteHandle handle;
  handle.setPalette(palette);
  command(handle);
  const int added = history->getHistoryCount() - before;
  if (added > 0) history->popUndo(added);
  if (history->getHistoryCount() != before)
    throw Error("internal_error",
                "A native palette command left steps in the worker history.");
}

QJsonObject styleState(TPalette& palette, int id) {
  const TColorStyle& style = *palette.getStyle(id);
  return {{"name", QString::fromStdWString(style.getName())},
          {"tag", style.getTagId()},
          {"color", style.hasMainColor()
                        ? QJsonValue(colorJson(style.getMainColor()))
                        : QJsonValue()},
          {"picked", QJsonArray{style.getPickedPosition().pos.x,
                                style.getPickedPosition().pos.y,
                                style.getPickedPosition().frame}},
          {"page", palette.getStylePage(id)
                       ? QJsonValue(palette.getStylePage(id)->getIndex())
                       : QJsonValue()}};
}

void compareStyles(TPalette& before, TPalette& after, QJsonArray& added,
                   QJsonArray& changed) {
  for (int id = 0; id < after.getStyleCount(); ++id) {
    if (id >= before.getStyleCount())
      added.append(id);
    else if (styleState(before, id) != styleState(after, id))
      changed.append(id);
  }
}

bool samePages(TPalette& before, TPalette& after) {
  if (before.getPageCount() != after.getPageCount()) return false;
  for (int index = 0; index < before.getPageCount(); ++index)
    if (before.getPage(index)->getName() != after.getPage(index)->getName())
      return false;
  return true;
}

void publishLevelPalette(Context& context, TXshSimpleLevel* level,
                         const TPaletteP& palette) {
  std::vector<TImageP> drawings;
  for (const auto& frame : level->getFids())
    drawings.push_back(imageFor(level, frame));
  context.markMutationStarted();
  level->setPalette(palette.getPointer());
  for (const auto& drawing : drawings)
    drawing->setPalette(palette.getPointer());
  palette->setDirtyFlag(true);
  level->setDirtyFlag(true);
}

int maximumFrame(const TXshSimpleLevel* level) {
  return level->getType() == PLI_XSHLEVEL ? kMaxVectorFrame : 999999;
}

void requireBounds(Target& target, TPalette& result) {
  if (result.getStyleCount() > kMaxStyles || result.getPageCount() > kMaxPages)
    throw Error("resource_limit",
                "The palette would exceed 4096 styles or 128 pages.");
  validatePaletteProfile(&result, maximumFrame(target.level));
  requireAssetGrowth(
      *target.document.scene,
      qint64(result.getStyleCount() - target.palette->getStyleCount()) *
              AutomationStyleBytes +
          qint64(result.getPageCount() - target.palette->getPageCount()) *
              AutomationPageBytes);
}

// ---------------------------------------------------------------------------
// palette.color_model.inspect

QJsonObject inspect(Context& context, const QJsonObject& params) {
  Target target = levelTarget(context, params, false);
  if (requiredString(params, "expected_revision") !=
      target.document.revisionText())
    throw Error("revision_conflict", "The document changed.",
                {{"document_id", target.document.id},
                 {"revision", target.document.revisionText()}});
  return {{"document_id", target.document.id},
          {"revision", target.document.revisionText()},
          {"level_id", target.levelId},
          {"color_model",
           modelState(target.document.scene.get(), *target.palette)}};
}

// ---------------------------------------------------------------------------
// palette.color_model.set

QString sourceImage(Context& context, const QJsonObject& params) {
  QString path;
  try {
    path = context.resolvePath(requiredString(params, "image_path"), false);
  } catch (const Error& error) {
    if (error.code != "not_found") throw;
    unavailable("The colour model image does not exist.", "missing_image");
  }
  if (!QFileInfo(path).isFile())
    unavailable("The colour model image does not exist.", "missing_image");
  return path;
}

// Copies the image into the worker's private folder under its content hash.
QString privateCopy(Context& context, const QString& source) {
  const SharedFile file    = readSharedFile(source, ImageBytes);
  const ImageHeader header = readImageHeader(file.bytes, "color-model.png");
  if (header.format != "png" || !header.valid)
    unavailable("The colour model must be a valid PNG image.", "not_png");
  if (header.width > ImageSide || header.height > ImageSide)
    throw Error("resource_limit", "The image exceeds 8192 pixels per side.",
                {{"width", header.width}, {"height", header.height}});
  const QString folder = context.privateDirectory(PrivateFolder);
  if (!QDir().mkpath(folder))
    throw Error("io_error", "Cannot create the private colour model folder.");
  const QString name = QDir(folder).filePath(file.revision.mid(7) + ".png");
  QFile copy(name);
  if (QFileInfo(name).isFile()) return name;
  if (!copy.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
      copy.write(file.bytes) != file.bytes.size() || !copy.flush())
    throw Error("io_error", "Cannot keep a private copy of the image.");
  return name;
}

PaletteCmd::ColorModelLoadingConfiguration configuration(
    const QJsonObject& params) {
  PaletteCmd::ColorModelLoadingConfiguration config;
  const QString behavior = requiredString(params, "behavior");
  // Native names: Replace keeps the destination palette, Keep keeps the
  // colour model's palette (palettecmd.cpp loadRefImage).
  config.behavior =
      behavior == "keep_palette"      ? PaletteCmd::ReplaceColorModelPlt
      : behavior == "replace_palette" ? PaletteCmd::KeepColorModelPlt
                                      : PaletteCmd::AddColorModelPlt;
  const QString pick    = requiredString(params, "pick");
  config.rasterPickType = pick == "every_color" ? PaletteCmd::PickEveryColors
                          : pick == "integrate_similar"
                              ? PaletteCmd::IntegrateSimilarColors
                              : PaletteCmd::PickColorChipGrid;
  if (pick != "chip_grid") {
    if (params.contains("chip_grid"))
      throw Error("invalid_params", "chip_grid goes with pick chip_grid.");
    return config;
  }
  const QJsonObject grid = params.value("chip_grid").toObject();
  if (grid.isEmpty())
    throw Error("invalid_params", "pick chip_grid needs chip_grid.");
  config.gridColor      = color(grid.value("grid_color").toObject(), false);
  config.gridLineWidth  = grid.value("line_width").toInt(1);
  const QString order   = grid.value("order").toString();
  config.colorChipOrder = order == "upper_left"   ? PaletteCmd::UpperLeft
                          : order == "lower_left" ? PaletteCmd::LowerLeft
                                                  : PaletteCmd::LeftUpper;
  return config;
}

QJsonObject setModel(Context& context, const QJsonObject& params) {
  Target target = levelTarget(context, params, true);
  const PaletteCmd::ColorModelLoadingConfiguration config =
      configuration(params);
  if (config.behavior == PaletteCmd::KeepColorModelPlt &&
      target.palette->isAnimated())
    throw Error("unsupported_palette",
                "replace_palette would drop the palette's animation.",
                {{"reason", "animated"}});
  const QString copy = privateCopy(context, sourceImage(context, params));
  TPaletteP palette(target.palette->clone());
  int status = 0;
  withPrivateHandle(palette.getPointer(), [&](TPaletteHandle& handle) {
    status = PaletteCmd::loadReferenceImage(&handle, config,
                                            TFilePath(copy.toStdWString()),
                                            target.document.scene.get());
  });
  if (status != 0)
    unavailable("The native reader could not load the colour model image.",
                "decode_failed");
  requireBounds(target, *palette);
  QJsonArray added, changed;
  compareStyles(*target.palette, *palette, added, changed);
  const bool differs =
      !added.isEmpty() || !changed.isEmpty() ||
      !samePages(*target.palette, *palette) ||
      palette->getRefImgPath() != target.palette->getRefImgPath();
  if (differs) publishLevelPalette(context, target.level, palette);
  TPalette* current = target.level->getPalette();
  return {{"level_id", target.levelId},
          {"color_model", modelState(target.document.scene.get(), *current)},
          {"added_style_ids", added},
          {"changed_style_ids", changed},
          {"changed", differs},
          {"effects", effects(target, differs, "color_model")}};
}

// ---------------------------------------------------------------------------
// palette.color_model.repick

TImageP modelImage(ToonzScene* scene, TPalette& palette) {
  modelBytes(scene, palette);
  try {
    TLevelReaderP reader(scene->decodeFilePath(palette.getRefImgPath()));
    TLevelP level = reader ? reader->loadInfo() : TLevelP();
    if (level && level->getFrameCount() > 0) {
      const TImageP image =
          reader->getFrameReader(level->begin()->first)->load();
      if (TRasterImageP(image)) return image;
    }
  } catch (...) {
    // Reported below as an unreadable image.
  }
  unavailable("The colour model image cannot be decoded.", "decode_failed");
}

QJsonObject repick(Context& context, const QJsonObject& params) {
  Target target = levelTarget(context, params, true);
  if (target.palette->getRefImgPath().isEmpty())
    unavailable("The level palette has no colour model.", "no_color_model");
  const int frame = integer(params, "frame", 0, 999999);
  for (int id = 1; id < target.palette->getStyleCount(); ++id) {
    const TColorStyle* style = target.palette->getStyle(id);
    if (style->getPickedPosition().pos != TPoint() &&
        style->getPickedPosition().frame == frame &&
        target.palette->getKeyframeCount(id) > 0)
      throw Error("unsupported_style",
                  "An animated style cannot be re-picked: its keys would "
                  "disagree with its colour.",
                  {{"style_id", id}, {"reason", "animated"}});
  }
  const TImageP image =
      modelImage(target.document.scene.get(), *target.palette);
  TPaletteP palette(target.palette->clone());
  withPrivateHandle(palette.getPointer(), [&](TPaletteHandle& handle) {
    PaletteCmd::pickColorByUsingPickedPosition(&handle, image, frame);
  });
  QJsonArray added, changed;
  compareStyles(*target.palette, *palette, added, changed);
  const bool differs = !changed.isEmpty();
  if (differs) {
    requireAssetGrowth(*target.document.scene, 0);
    publishLevelPalette(context, target.level, palette);
  }
  return {{"level_id", target.levelId},
          {"changed_style_ids", changed},
          {"changed", differs},
          {"effects", effects(target, differs, "palette_styles")}};
}

// ---------------------------------------------------------------------------
// palette.color_model.remove

QJsonObject removeModel(Context& context, const QJsonObject& params) {
  Target target      = levelTarget(context, params, true);
  const bool present = !target.palette->getRefImgPath().isEmpty();
  if (present) {
    TPaletteP palette(target.palette->clone());
    withPrivateHandle(palette.getPointer(), [](TPaletteHandle& handle) {
      PaletteCmd::removeReferenceImage(&handle);
    });
    requireAssetGrowth(*target.document.scene, 0);
    publishLevelPalette(context, target.level, palette);
  }
  return {{"level_id", target.levelId},
          {"changed", present},
          {"effects", effects(target, present, "color_model")}};
}

// ---------------------------------------------------------------------------
// Descriptors

QJsonObject identifier() {
  return {{"type", "string"}, {"minLength", 1}, {"maxLength", 128}};
}

QJsonObject levelTargetSchema() {
  return {{"document_id", identifier()},
          {"expected_revision", identifier()},
          {"level_id", identifier()}};
}

QJsonObject chipGridSchema() {
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties",
           QJsonObject{
               {"grid_color", rgbaSchema()},
               {"line_width", range(1, 16)},
               {"order", choice({"upper_left", "lower_left", "left_upper"})}}},
          {"required", QJsonArray{"grid_color", "line_width", "order"}}};
}

}  // namespace

QJsonArray colorModelOperations() {
  const QJsonArray target{"document_id", "expected_revision", "level_id"};
  QJsonObject set = levelTargetSchema();
  set.insert(
      "image_path",
      QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 4096}});
  set.insert("behavior",
             choice({"keep_palette", "replace_palette", "add_colors"}));
  set.insert("pick", choice({"every_color", "integrate_similar", "chip_grid"}));
  set.insert("chip_grid", chipGridSchema());
  QJsonObject repick = levelTargetSchema();
  repick.insert("frame", range(0, 999999));
  QJsonArray setRequired = target;
  for (const char* key : {"image_path", "behavior", "pick"})
    setRequired.append(key);
  QJsonArray repickRequired = target;
  repickRequired.append("frame");
  return {
      operation("palette.color_model.inspect",
                "Read a level palette's colour model and picked styles.",
                levelTargetSchema(), target),
      operation("palette.color_model.set",
                "Attach a PNG colour model to a level palette and pick its "
                "colours. The image is copied into the document; behavior "
                "keep_palette only attaches it, replace_palette makes the "
                "palette from its colours and add_colors adds a colour model "
                "page, as the editor's Load Color Model does.",
                set, setRequired, true),
      operation("palette.color_model.repick",
                "Re-pick styles with picked positions from the colour model. "
                "Styles whose picked frame is `frame` take the colour under "
                "their position, as the editor's repick does.",
                repick, repickRequired, true),
      operation("palette.color_model.remove",
                "Detach a level palette's colour model. Styles and picked "
                "positions are unchanged.",
                levelTargetSchema(), target, true)};
}

QJsonValue executeColorModel(Context& context, const QString& method,
                             const QJsonObject& params) {
  if (method == "palette.color_model.inspect") return inspect(context, params);
  if (method == "palette.color_model.set") return setModel(context, params);
  if (method == "palette.color_model.repick") return repick(context, params);
  if (method == "palette.color_model.remove")
    return removeModel(context, params);
  throw Error("method_not_found",
              "The colour model operation is not available.");
}

bool colorModelAdmitted(TPalette& palette) {
  static const QRegularExpression privateName(
      QRegularExpression::anchoredPattern("[0-9a-f]{64}\\.png"));
  static const QRegularExpression packageName(
      QRegularExpression::anchoredPattern(
          "\\$scenefolder/assets/level-[0-9]{1,4}-color-model\\.png"));
  const TFilePath path = palette.getRefImgPath();
  if (path.isEmpty()) return true;
  if (!palette.getRefLevelFids().empty() &&
      palette.getRefLevelFids().front().getNumber() >= 0)
    return false;
  // TFilePath spells the path with the platform's separator
  const QString text = QDir::fromNativeSeparators(path.getQString());
  if (packageName.match(text).hasMatch()) return true;
  const QFileInfo info(text);
  return info.isAbsolute() && info.dir().dirName() == PrivateFolder &&
         privateName.match(info.fileName()).hasMatch();
}

QJsonValue colorModelManifest(TXshSimpleLevel& level) {
  TPalette* palette = level.getPalette();
  if (!palette || palette->getRefImgPath().isEmpty()) return QJsonValue();
  return QJsonObject{
      {"sha256", sha256Of(modelBytes(level.getScene(), *palette))}};
}

ColorModelPackageCopy::ColorModelPackageCopy(TXshSimpleLevel& level,
                                             const QString& directory,
                                             int index) {
  TPalette* palette = level.getPalette();
  if (!palette || palette->getRefImgPath().isEmpty()) return;
  const QByteArray bytes = modelBytes(level.getScene(), *palette);
  const QString relative =
      "assets/level-" + QString::number(index) + "-color-model.png";
  QFile copy(QDir(directory).filePath(relative));
  if (!copy.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
      copy.write(bytes) != bytes.size() || !copy.flush())
    throw Error("package_write_failed",
                "Cannot copy a colour model image into the package.");
  m_palette = palette;
  m_path    = palette->getRefImgPath();
  palette->setRefImgPath(
      TFilePath(("$scenefolder/" + relative).toStdWString()));
}

ColorModelPackageCopy::~ColorModelPackageCopy() {
  if (m_palette) m_palette->setRefImgPath(m_path);
}

}  // namespace GroundzeroAutomation
