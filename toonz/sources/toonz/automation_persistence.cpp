#include "automation_curve_data.h"
#include "automation_cast.h"
#include "automation_resources.h"
#include "automation_hook.h"
#include "automation_intake.h"
#include "automation_path.h"
#include "automation_morph_hints.h"
#include "automation_plastic.h"
#include "automation_pose.h"
#include "automation_rig.h"
#include "automation.h"
#include "automation_files.h"
#include "automation_jobs.h"
#include "automation_journal.h"
#include "automation_annotations.h"
#include "automation_audio.h"
#include "automation_drawing.h"
#include "automation_drawing_digest.h"
#include "automation_expression.h"
#include "automation_fx.h"
#include "automation_macro.h"
#include "automation_meta_model.h"
#include "automation_sheet_record.h"
#include "automation_color_model.h"
#include "automation_package.h"
#include "automation_kept_opaque.h"
#include "automation_palette_links.h"
#include "automation_palette_types.h"
#include "automation_projects.h"
#include "automation_root_publish.h"
#include "automation_scene_host.h"
#include "automation_storyboard.h"
#include "automation_remap.h"
#include "automation_subxsheet.h"

#include "timage.h"
#include "tcolorstyles.h"
#include "tlevel_io.h"
#include "tmeshimage.h"
#include "tpalette.h"
#include "trasterimage.h"
#include "ttoonzimage.h"
#include "toonz/levelset.h"
#include "toonz/levelproperties.h"
#include "toonz/sceneproperties.h"
#include "toonz/toonzscene.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txshcell.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"
#include "texception.h"
#include "toutputproperties.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSet>
#include <QTemporaryDir>

#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <vector>

namespace GroundzeroAutomation {
namespace {

// The persistence profile of a level: META levels have their own (no
// palette, objects instead of artwork); every other level the drawing one.
void validateLevelProfile(TXshSimpleLevel* level) {
  if (Meta::isMetaLevel(level))
    Meta::validateLevel(level);
  else if (level->getType() == MESH_XSHLEVEL)
    validateAutomationMeshLevel(level);
  else
    validateDrawingProfile(level);
}

constexpr int MaxLevels   = 256;
constexpr int MaxDrawings = 4096;

struct Package final {
  QJsonObject manifest;
  QByteArray manifestHash;
  QByteArray macroFingerprint;
  // The exact manifest.json bytes, and for a publication the registration
  // its intent carries (empty without a journal).
  QByteArray manifestBytes;
  QJsonObject registration;
  // In an output root: where it was published, below the root, as stored.
  QString storedRelative;
};

constexpr qint64 MaxManifestBytes = 2 * 1024 * 1024;
// The version of the manifest layout this build writes and reads.
constexpr int ManifestVersion = 1;
// The largest user scene file a read-only document opens, and so the largest
// attached source scene.
constexpr qint64 SourceSceneMaxBytes = 64 * 1024 * 1024;

QByteArray digest(const QByteArray& bytes) {
  return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
}

bool isPackageRelativePath(const QString& relative) {
  return !relative.isEmpty() && !QDir::isAbsolutePath(relative) &&
         QDir::cleanPath(relative) == relative && !relative.startsWith("../");
}

bool isOwnedPackageFile(const QFileInfo& info, const QString& path) {
  return info.canonicalFilePath() == QDir::cleanPath(path) && info.isFile() &&
         !info.isSymLink() && info.size() <= PackageMaxBytes;
}

QByteArray readRegularFile(const QString& directory, const QString& relative) {
  const QString path = QDir(directory).absoluteFilePath(relative);
#ifdef _WIN32
  // A package moved deeper than its files can be opened says so.
  if (isPackageRelativePath(relative) && QDir::cleanPath(path).size() > 259)
    throw Error("path_denied",
                "The path is longer than Windows opens (259 characters).",
                {{"reason", "length"}, {"file", relative}});
#endif
  const QFileInfo info(path);
  if (!isPackageRelativePath(relative) || !isOwnedPackageFile(info, path))
    throw Error("invalid_package",
                "A package file is missing or outside its directory.",
                {{"file", relative}});
  QFile file;
  if (openApprovedFile(file, path) != OpenResult::Opened)
    throw Error("package_read_failed", "Cannot open a package file.",
                {{"file", relative}});
  const QByteArray bytes = file.read(PackageMaxBytes + 1);
  if (file.error() != QFileDevice::NoError || bytes.size() != info.size())
    throw Error("package_read_failed", "Cannot read a complete package file.",
                {{"file", relative}});
  return bytes;
}

// Writes one file of a private copy, creating its folders.
void writePrivateFile(const QString& path, const QByteArray& bytes) {
  QFile file(path);
  if (!QDir().mkpath(QFileInfo(path).absolutePath()) ||
      !file.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
      file.write(bytes) != bytes.size())
    throw Error("package_read_failed", "Cannot copy a package file privately.");
}

QJsonArray fileManifest(const QString& directory) {
  QJsonArray result;
  qint64 totalBytes = 0;
  QDirIterator iterator(directory, QDir::Files | QDir::Hidden | QDir::System,
                        QDirIterator::Subdirectories);
  while (iterator.hasNext()) {
    const QString path     = iterator.next();
    const QString relative = QDir(directory).relativeFilePath(path);
    if (result.size() >= PackageMaxFiles)
      throw Error("package_limit", "The package contains too many files.");
    const QByteArray bytes = readRegularFile(directory, relative);
    totalBytes += bytes.size();
    if (totalBytes > PackageMaxBytes)
      throw Error("package_limit", "The package exceeds 256 MiB.");
    result.append(QJsonObject{{"path", relative},
                              {"size_bytes", double(bytes.size())},
                              {"sha256", QString::fromLatin1(digest(bytes))}});
  }
  return result;
}

void verifyFiles(const QString& directory, const Package& package) {
  if (digest(readRegularFile(directory, "manifest.json")) !=
      package.manifestHash)
    throw Error("invalid_package",
                "The package manifest changed after publication.");
  QSet<QString> expected;
  for (const QJsonValue& value : package.manifest.value("files").toArray()) {
    const QJsonObject entry = value.toObject();
    const QString relative  = entry.value("path").toString();
    const QByteArray bytes  = readRegularFile(directory, relative);
    if (bytes.size() != entry.value("size_bytes").toDouble() ||
        QString::fromLatin1(digest(bytes)) != entry.value("sha256").toString())
      throw Error("invalid_package",
                  "A package file changed after publication.",
                  {{"file", relative}});
    expected.insert(relative);
  }
  expected.insert("manifest.json");
  QDirIterator iterator(directory, QDir::Files | QDir::Hidden | QDir::System,
                        QDirIterator::Subdirectories);
  while (iterator.hasNext())
    if (!expected.remove(QDir(directory).relativeFilePath(iterator.next())))
      throw Error("invalid_package",
                  "The package contains an unrecorded file.");
  if (!expected.isEmpty())
    throw Error("invalid_package", "The package is missing a recorded file.");
}

// Each drawing's identity and canonical content digest (C0); reopen
// recomputes the digest from the decoded drawing.
QJsonArray frameManifest(TXshSimpleLevel& level) {
  QJsonArray result;
  for (const TFrameId& frame : level.getFids()) {
    const TImageP image = level.getFrame(frame, false);
    if (!image)
      throw Error("missing_drawing", "A drawing cannot be read while saving.",
                  {{"drawing", QString::fromStdString(frame.expand())}});
    // Mesh drawings have no C0 digest; theirs is checked by reopenLevel.
    const bool mesh = level.getType() == MESH_XSHLEVEL;
    result.append(QJsonObject{
        {"number", frame.getNumber()},
        {"suffix", frame.getLetter()},
        {mesh ? "mesh_digest" : "content_digest",
         mesh ? automationMeshDigest(image) : drawingContentDigest(image)}});
  }
  return result;
}

// The styles lane's palette record with each style's palette-link fields
// (keys included) and the level's colour model.
QJsonValue paletteManifest(TXshSimpleLevel& level) {
  TPalette* palette = level.getPalette();
  if (level.getType() == OVL_XSHLEVEL || !palette) return QJsonValue();
  QJsonObject manifest = PaletteTypes::paletteRecord(palette);
  QJsonArray styles    = manifest.value("styles").toArray();
  for (int index = 0; index < styles.size(); ++index) {
    QJsonObject style =
        withStyleLinkManifest(*palette->getStyle(index), styles[index].toObject());
    QJsonArray keys = style.value("keys").toArray();
    int key         = 0;
    for (const auto& frame : palette->getStyleAnimation(index)) {
      keys[key] =
          withStyleLinkManifest(*frame.second.style, keys[key].toObject());
      ++key;
    }
    style.insert("keys", keys);
    styles[index] = style;
  }
  manifest.insert("styles", styles);
  const QJsonValue model = colorModelManifest(level);
  if (!model.isNull()) manifest.insert("color_model", model);
  return manifest;
}

TPointD frameDpi(TXshSimpleLevel& level) {
  TPointD dpi;
  const TImageP image = level.getFrame(level.getFirstFid(), false);
  if (const TRasterImageP fullcolor = image) fullcolor->getDpi(dpi.x, dpi.y);
  if (const TToonzImageP indexed = image) indexed->getDpi(dpi.x, dpi.y);
  return dpi;
}

QJsonObject rasterManifest(TXshSimpleLevel& level) {
  if (level.getType() == PLI_XSHLEVEL || level.getType() == MESH_XSHLEVEL ||
      Meta::isMetaLevel(&level))
    return {};
  const LevelProperties* properties = level.getProperties();
  const TPointD imageDpi            = properties->getImageDpi();
  const TPointD effectiveDpi =
      properties->getDpiPolicy() == LevelProperties::DP_CustomDpi
          ? properties->getDpi()
          : imageDpi;
  const TDimension size    = properties->getImageRes();
  const TPointD drawingDpi = frameDpi(level);
  return {{"width", size.lx},
          {"height", size.ly},
          {"image_dpi_x", imageDpi.x},
          {"image_dpi_y", imageDpi.y},
          {"frame_dpi_x", drawingDpi.x},
          {"frame_dpi_y", drawingDpi.y},
          {"effective_dpi_x", effectiveDpi.x},
          {"effective_dpi_y", effectiveDpi.y}};
}

void writeLevel(TXshSimpleLevel& level, const QString& path, double frameRate,
                const std::function<void()>& drawn) {
  TLevelWriterP writer(TFilePath(path.toStdWString()));
  if (!writer)
    throw Error("writer_unavailable",
                "The native level writer is unavailable.");
  TPaletteP palette;
  if (level.getPalette()) {
    palette = level.getPalette()->clone();
    writer->setPalette(palette.getPointer());
  }
  writer->setFrameRate(frameRate);
  for (const TFrameId& frame : level.getFids()) {
    const TImageP source = level.getFrame(frame, false);
    if (!source)
      throw Error("missing_drawing", "A drawing cannot be read while saving.",
                  {{"drawing", QString::fromStdString(frame.expand())}});
    const TImageP image(source->cloneImage());
    if (palette) image->setPalette(palette.getPointer());
    const TImageWriterP frameWriter = writer->getFrameWriter(frame);
    if (!frameWriter)
      throw Error("writer_unavailable",
                  "A native frame writer is unavailable.");
    frameWriter->save(image);
    drawn();
  }
  writer->finalize();
}

// The step of a package write in progress and the package-relative file it
// writes, named by any error that step raises.
struct SaveStep final {
  QString stage = "stage";
  QString file;
};

// A test write fault at `point` (package:level, ...): the step fails as a
// native writer would, with an error that does not name its step.
void packageFault(const Context& context, const char* point,
                  const SaveStep& step) {
  if (writeFaultFires(context, point))
    throw Error("package_write_failed", "Cannot write the package at its " +
                                            step.stage +
                                            " step; nothing was published.");
}

QJsonArray writeLevels(const Context& context, ToonzScene& scene,
                       const QString& directory, SaveStep& step,
                       const PackageExtras& extras) {
  QJsonArray entries;
  int written      = 0;
  const auto drawn = [&extras, &written]() {
    ++written;
    if (extras.progress) extras.progress(written);
  };
  TLevelSet* levels = scene.getLevelSet();
  const double frameRate =
      scene.getProperties()->getOutputProperties()->getFrameRate();
  for (int index = 0; index < levels->getLevelCount(); ++index) {
    TXshSimpleLevel* level = levels->getLevel(index)->getSimpleLevel();
    if (!level) continue;  // Sound sources are copied by writeAutomationSounds.
    const QString relative = packageLevelPath(index, level->getType());
    const QString file     = QDir(directory).absoluteFilePath(relative);
    step                   = {"level", relative};
    PaletteTypes::requireTombstonesUnused(*level);
    {
      ColorModelPackageCopy model(*level, directory, index);
      writeLevel(*level, file, frameRate, drawn);
    }
    packageFault(context, "package:level", step);
    const QJsonValue hooks = writeAutomationHooks(*level, file);
    if (level->getType() == TZP_XSHLEVEL)
      readRegularFile(directory, relative.left(relative.size() - 3) + "tpl");
    entries.append(
        QJsonObject{{"name", QString::fromStdWString(level->getName())},
                    {"type", level->getType()},
                    {"path", relative},
                    {"palette", paletteManifest(*level)},
                    {"raster", rasterManifest(*level)},
                    {"hooks_sha256", hooks},
                    {"drawings", frameManifest(*level)}});
  }
  return entries;
}

class PathRestore final {
  struct Entry final {
    TXshSimpleLevel* level;
    int index;
    TFilePath path;
    LevelProperties properties;
  };

public:
  explicit PathRestore(ToonzScene& scene) {
    TLevelSet* levels = scene.getLevelSet();
    for (int index = 0; index < levels->getLevelCount(); ++index) {
      TXshSimpleLevel* level = levels->getLevel(index)->getSimpleLevel();
      if (level)
        m_paths.push_back(
            {level, index, level->getPath(), *level->getProperties()});
    }
  }
  ~PathRestore() {
    for (const Entry& entry : m_paths) {
      entry.level->setPath(entry.path, true);
      *entry.level->getProperties() = entry.properties;
    }
  }
  void rebase() {
    for (const Entry& entry : m_paths) {
      TXshSimpleLevel* level = entry.level;
      const QString path =
          "$scenefolder/" + packageLevelPath(entry.index, level->getType());
      level->setPath(TFilePath(path.toStdWString()), true);
      *level->getProperties() = entry.properties;
      if (level->getType() != PLI_XSHLEVEL &&
          level->getType() != META_XSHLEVEL &&
          level->getType() != MESH_XSHLEVEL) {
        const TPointD dpi =
            entry.properties.getDpiPolicy() == LevelProperties::DP_CustomDpi
                ? entry.properties.getDpi()
                : entry.properties.getImageDpi();
        level->getProperties()->setDpi(dpi);
        level->getProperties()->setDpiPolicy(LevelProperties::DP_CustomDpi);
      }
    }
  }

private:
  std::vector<Entry> m_paths;
};

// Level settings by name, read after the package paths and DPI are applied:
// what the saver writes, which differs from the document in DPI policy.
QJsonObject levelSettings(ToonzScene& scene) {
  QJsonObject settings;
  TLevelSet* cast = scene.getLevelSet();
  for (int index = 0; index < cast->getLevelCount(); ++index)
    if (TXshSimpleLevel* level = cast->getLevel(index)->getSimpleLevel())
      settings.insert(QString::fromStdWString(level->getName()),
                      automationLevelSettings(*level));
  return settings;
}

QJsonObject writeScene(ToonzScene& scene, const QString& directory) {
  PathRestore restore(scene);
  restore.rebase();
  const QJsonObject settings = levelSettings(scene);
  AutomationSoundPaths sounds(scene);
  const AutomationCurvePaths curves(scene);
  const AutomationSavedPoses poses(scene);
  scene.saveCopy(
      TFilePath(QDir(directory).absoluteFilePath("scene.tnz").toStdWString()));
  return settings;
}

QJsonArray withLevelSettings(const QJsonArray& levels,
                             const QJsonObject& settings) {
  QJsonArray result;
  for (const QJsonValue& value : levels) {
    QJsonObject entry = value.toObject();
    entry.insert("settings", settings.value(entry.value("name").toString()));
    result.append(entry);
  }
  return result;
}

// Copies the imported source scene into the package, byte for byte, once its
// bytes match the revision the provenance records.
void attachSourceScene(const PackageExtras& extras, const QString& directory) {
  const QString expected = extras.provenance.value("source")
                               .toObject()
                               .value("scene_file_revision")
                               .toString();
  QFile source;
  if (openApprovedFile(source, extras.sourceScene) != OpenResult::Opened)
    throw Error("package_write_failed",
                "Cannot read the attached source scene copy.");
  const QByteArray bytes = source.read(SourceSceneMaxBytes + 1);
  if (bytes.size() > SourceSceneMaxBytes ||
      "sha256:" + QString::fromLatin1(digest(bytes)) != expected)
    throw Error("package_write_failed",
                "The attached source scene copy differs from the revision "
                "its provenance records.");
  const QString path = QDir(directory).filePath(packageSourceScenePath());
  if (!QDir(directory).mkdir("provenance"))
    throw Error("package_write_failed",
                "Cannot create the package provenance directory.");
  writePrivateFile(path, bytes);
}

Package writePackage(const Context& context, ToonzScene& scene,
                     const QString& revision, const QString& directory,
                     SaveStep& step, const PackageExtras& extras) {
  if (!QDir(directory).mkdir("assets"))
    throw Error("package_write_failed",
                "Cannot create the package assets directory.");
  const QByteArray macroFingerprint =
      automationMacroFingerprint(scene, directory);
  const QJsonObject record     = automationSheetRecord(scene);
  const QJsonArray definitions = automationDefinitionsRecord(scene);
  const QJsonArray levels =
      writeLevels(context, scene, directory, step, extras);
  step = {"textures", "assets/textures"};
  PaletteTypes::writeTextureFiles(scene, directory);
  step                     = {"sounds", QString()};
  const QJsonObject sounds =
      writeAutomationSounds(scene, directory, extras.soundOrigins);
  packageFault(context, "package:sounds", step);
  step = {"curves", "assets/curves"};
  writeAutomationCurves(scene, extras.curveData, directory);
  step = {"resources", ResourcePackageFolder};
  writeAutomationResources(context, scene, extras.resources, directory);
  step = {"scene", "scene.tnz"};
  const AutomationResourcePaths resourcePaths(context, scene);
  const QJsonObject settings = writeScene(scene, directory);
  packageFault(context, "package:scene", step);
  if (!extras.sourceScene.isEmpty()) {
    step = {"scene", packageSourceScenePath()};
    attachSourceScene(extras, directory);
  }
  step = {"manifest", "manifest.json"};
  Package package;
  package.macroFingerprint = macroFingerprint;
  package.manifest         = {{"version", ManifestVersion},
                              {"profile", "worker-generated-v1"},
                              {"scene_file", "scene.tnz"},
                              {"source_revision", revision},
                              {"levels", withLevelSettings(levels, settings)}};
  for (auto entry = record.begin(); entry != record.end(); ++entry)
    package.manifest.insert(entry.key(), entry.value());
  for (auto entry = sounds.begin(); entry != sounds.end(); ++entry)
    package.manifest.insert(entry.key(), entry.value());
  const QString tags = automationTagsDigest(scene);
  if (!tags.isEmpty()) package.manifest.insert("tags_sha256", tags);
  const QString opaque = opaqueSceneDigest(scene);
  if (!opaque.isEmpty()) package.manifest.insert("opaque_sha256", opaque);
  const QJsonObject cast = automationCastOrganizationRecord(scene);
  if (!cast.isEmpty()) package.manifest.insert("cast_organization", cast);
  if (!definitions.isEmpty())
    package.manifest.insert("definitions", definitions);
  if (!extras.curveData.isEmpty())
    package.manifest.insert("curves", extras.curveData);
  if (!extras.resources.isEmpty())
    package.manifest.insert("resources", extras.resources);
  if (!extras.intake.isEmpty())
    package.manifest.insert("intake", extras.intake);
  if (!extras.project.isEmpty())
    package.manifest.insert("project", extras.project);
  if (!extras.provenance.isEmpty())
    package.manifest.insert("provenance", extras.provenance);
  package.manifest.insert("save_mode", "self_contained");
  package.manifest.insert("not_contained", packageNotContained());
  package.manifest.insert("files", fileManifest(directory));
  const QByteArray bytes =
      QJsonDocument(package.manifest).toJson(QJsonDocument::Indented);
  QSaveFile file(QDir(directory).absoluteFilePath("manifest.json"));
  if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() ||
      !file.commit())
    throw Error("package_write_failed", "Cannot publish the package manifest.");
  package.manifestHash  = digest(bytes);
  package.manifestBytes = bytes;
  packageFault(context, "package:manifest", step);
  return package;
}

// An error raised while a package is staged, with the step that raised it.
Error stepError(const QString& code, const QString& message,
                QJsonObject details, const SaveStep& step) {
  if (details.contains("stage")) return Error(code, message, details);
  details.insert("stage", step.stage);
  details.insert("file", step.file.isEmpty() ? QJsonValue() : step.file);
  details.insert("published", false);
  return Error(code, message, details);
}

std::vector<TFrameId> expectedFrames(const QJsonObject& entry) {
  std::vector<TFrameId> frames;
  for (const QJsonValue& value : entry.value("drawings").toArray()) {
    const QJsonObject drawing = value.toObject();
    frames.emplace_back(drawing.value("number").toInt(),
                        drawing.value("suffix").toString());
  }
  return frames;
}

void restoreRasterProperties(TXshSimpleLevel& level, const TImageInfo& info,
                             const QJsonObject& entry) {
  const QJsonObject raster = entry.value("raster").toObject();
  if (info.m_lx != raster.value("width").toInt() ||
      info.m_ly != raster.value("height").toInt())
    throw Error("invalid_package",
                "The saved raster dimensions differ from their source.");
  LevelProperties* properties = level.getProperties();
  properties->setImageRes(TDimension(info.m_lx, info.m_ly));
  properties->setImageDpi(TPointD(raster.value("image_dpi_x").toDouble(),
                                  raster.value("image_dpi_y").toDouble()));
  properties->setDpi(TPointD(raster.value("effective_dpi_x").toDouble(),
                             raster.value("effective_dpi_y").toDouble()));
  properties->setDpiPolicy(LevelProperties::DP_CustomDpi);
  properties->setBpp(info.m_bitsPerSample * info.m_samplePerPixel);
}

void restoreImageDpi(const TImageP& image, const QJsonObject& entry) {
  const QJsonObject raster = entry.value("raster").toObject();
  const double x           = raster.value("frame_dpi_x").toDouble();
  const double y           = raster.value("frame_dpi_y").toDouble();
  if (const TRasterImageP fullcolor = image) fullcolor->setDpi(x, y);
  if (const TToonzImageP indexed = image) indexed->setDpi(x, y);
}

// The saved level is found by its package path, which is unique, since user
// scenes an import converts may repeat a level name.
TXshSimpleLevel* findSavedLevel(ToonzScene& scene, const QJsonObject& entry) {
  const TFilePath coded(
      ("$scenefolder/" + entry.value("path").toString()).toStdWString());
  TXshSimpleLevel* level = nullptr;
  TLevelSet* levels      = scene.getLevelSet();
  for (int index = 0; index < levels->getLevelCount() && !level; ++index) {
    TXshSimpleLevel* candidate = levels->getLevel(index)->getSimpleLevel();
    if (candidate && candidate->getPath() == coded) level = candidate;
  }
  if (!level || level->getType() != entry.value("type").toInt() ||
      QString::fromStdWString(level->getName()) !=
          entry.value("name").toString())
    throw Error("invalid_package",
                "The native level does not match the package manifest.");
  return level;
}

void restoreSavedRaster(TXshSimpleLevel& level, TLevelReaderP& reader,
                        const std::vector<TFrameId>& frames,
                        const QJsonObject& entry) {
  if (level.getType() == PLI_XSHLEVEL || level.getType() == MESH_XSHLEVEL ||
      Meta::isMetaLevel(&level) || frames.empty())
    return;
  const TImageInfo* imageInfo = reader->getImageInfo(frames.front());
  if (!imageInfo)
    throw Error("invalid_package",
                "The saved raster level has no image metadata.");
  restoreRasterProperties(level, *imageInfo, entry);
}

// `drawn`, when given, is called after each drawing is decoded, between
// drawings; it may throw to stop the reopen.
void restoreSavedFrames(TXshSimpleLevel& level, TLevelReaderP& reader,
                        const TLevelP& info, const QJsonObject& entry,
                        const std::function<void()>& drawn) {
  for (const TFrameId& frame : expectedFrames(entry)) {
    if (info->getTable()->find(frame) == info->getTable()->end())
      throw Error("missing_drawing",
                  "A saved drawing ID is missing from its level.");
    const TImageReaderP frameReader = reader->getFrameReader(frame);
    if (!frameReader)
      throw Error("missing_drawing", "A saved drawing reader is unavailable.");
    const TImageP image = frameReader->load();
    if (!image)
      throw Error("missing_drawing",
                  "A saved drawing cannot be independently decoded.");
    restoreImageDpi(image, entry);
    level.setFrame(frame, image);
    if (drawn) drawn();
  }
}

#ifdef BUILD_UI_PORT_TESTS
// The test fault reopen:mesh: the first vertex of each reopened mesh drawing
// moves, as it would with a writer that dropped digits, so the digest check
// has a difference to refuse.
void corruptReopenedMeshes(TXshSimpleLevel& level, const QJsonObject& entry) {
  for (const QJsonValue& value : entry.value("drawings").toArray()) {
    const QJsonObject drawing = value.toObject();
    const TFrameId frame(drawing.value("number").toInt(),
                         drawing.value("suffix").toString());
    const TMeshImageP image = level.getFrame(frame, false);
    if (!image) continue;
    TMeshImageP moved(new TMeshImage(*image));
    if (moved->meshes().empty() || moved->meshes().front()->verticesCount() < 1)
      continue;
    moved->meshes().front()->vertex(0).P().x += 1;
    level.setFrame(frame, moved);
  }
}
#endif

// The mesh digests a package recorded, recomputed from the decoded meshes.
void requireReopenedMeshes(const Context& context, TXshSimpleLevel& level,
                           const QJsonObject& entry) {
  if (level.getType() != MESH_XSHLEVEL) return;
#ifdef BUILD_UI_PORT_TESTS
  if (writeFaultFires(context, "reopen:mesh"))
    corruptReopenedMeshes(level, entry);
#else
  Q_UNUSED(context);
#endif
  for (const QJsonValue& value : entry.value("drawings").toArray()) {
    const QJsonObject drawing = value.toObject();
    const TFrameId frame(drawing.value("number").toInt(),
                         drawing.value("suffix").toString());
    if (automationMeshDigest(level.getFrame(frame, false)) !=
        drawing.value("mesh_digest").toString())
      throw Error("invalid_package",
                  "A reopened mesh differs from the mesh that was saved.",
                  {{"section", "drawings"},
                   {"level", entry.value("name")},
                   {"drawing", QJsonObject{{"number", frame.getNumber()},
                                           {"suffix", frame.getLetter()}}}});
  }
}

void reopenLevel(const Context& context, ToonzScene& scene,
                 const QJsonObject& entry,
                 const std::function<void()>& drawn = {}) {
  TXshSimpleLevel* level             = findSavedLevel(scene, entry);
  const std::vector<TFrameId> frames = expectedFrames(entry);
  TLevelReaderP reader(scene.decodeFilePath(level->getPath()));
  if (!reader)
    throw Error("reader_unavailable", "A saved level reader is unavailable.");
  const TLevelP info = reader->loadInfo();
  if (!info || info->isPartialLoad() ||
      info->getFrameCount() != int(frames.size()))
    throw Error("invalid_package",
                "Saved drawing count differs from the source level.");
  level->setPalette(info->getPalette());
  restoreSavedRaster(*level, reader, frames, entry);
  restoreSavedFrames(*level, reader, info, entry, drawn);
  if (level->getFids() != frames)
    throw Error("invalid_package",
                "The reopened drawing IDs differ from their source.");
  readAutomationHooks(scene, *level, entry.value("hooks_sha256"));
  validateLevelProfile(level);
  PaletteTypes::requireTombstonesUnused(*level);
  requireReopenedDrawings(*level, entry);
  requireReopenedMeshes(context, *level, entry);
  if (paletteManifest(*level) != entry.value("palette"))
    throw Error("invalid_package",
                "The reopened palette differs from the source palette.");
}

void requireLevelSettings(const QJsonArray& entries, ToonzScene& scene) {
  QJsonObject saved;
  for (const QJsonValue& entry : entries)
    saved.insert(entry.toObject().value("name").toString(),
                 entry.toObject().value("settings"));
  requireEqualRecord("level_settings", saved, levelSettings(scene));
}

// Reopens a package from `directory` and checks it against its manifest.
// The macro graph is compared with the fingerprint taken when it was written,
// which an imported package's adoption does not have: its host made that
// comparison on the same bytes.
std::unique_ptr<ToonzScene> reopenPackage(
    Context& context, const QString& directory, const Package& package,
    bool checkMacros = true, const std::function<void(int)>& progress = {}) {
  verifyFiles(directory, package);
  auto scene = std::make_unique<ToonzScene>();
  scene->setProject(context.project());
  scene->loadTnzFile(
      TFilePath(QDir(directory).absoluteFilePath("scene.tnz").toStdWString()));
  const PaletteTypes::SceneScope textures(scene.get());
  const QJsonArray entries = package.manifest.value("levels").toArray();
  const int sounds         = package.manifest.value("sounds").toArray().size();
  const int definitions =
      package.manifest.value("definitions").toArray().size();
  // An editor scene lists its annotation text levels in the cast; the
  // manifest does not name them, their columns carry their text.
  int annotations = 0;
  for (int index = 0; index < scene->getLevelSet()->getLevelCount(); ++index)
    if (scene->getLevelSet()->getLevel(index)->getSoundTextLevel())
      ++annotations;
  if (scene->hasUnrecognizedSceneData() ||
      scene->getLevelSet()->getLevelCount() !=
          entries.size() + sounds + definitions + annotations)
    throw Error("invalid_package",
                "The reopened scene differs from the published scene.");
  int verified = 0;
  for (const QJsonValue& entry : entries) {
    const int before = verified;
    int decoded      = 0;
    reopenLevel(context, *scene, entry.toObject(),
                [&progress, before, &decoded]() {
                  if (progress) progress(before + ++decoded);
                });
    verified += entry.toObject().value("drawings").toArray().size();
    if (progress) progress(verified);
  }
  PaletteTypes::requireTextureFiles(*scene);
  reopenAutomationSounds(*scene, package.manifest);
  reopenAutomationCurves(*scene, package.manifest, directory);
  reopenAutomationResources(context, *scene, package.manifest, directory);
  if (automationTagsDigest(*scene) !=
      package.manifest.value("tags_sha256").toString())
    throw Error("invalid_package",
                "Reopened storyboard panels differ from the published scene.");
  if (opaqueSceneDigest(*scene) !=
      package.manifest.value("opaque_sha256").toString())
    throw Error("invalid_package",
                "Reopened scene data this version does not interpret differs "
                "from the published scene.");
  validateAutomationScene(*scene);
  requireAutomationCastOrganization(package.manifest, *scene);
  requireAutomationSheetRecord(package.manifest, *scene);
  requireAutomationDefinitions(package.manifest, *scene);
  requireLevelSettings(entries, *scene);
  indexAutomationMacroMembers(*scene);
  if (checkMacros &&
      automationMacroFingerprint(*scene, context.scratchDirectory()) !=
          package.macroFingerprint)
    throw Error("invalid_package",
                "The reopened FX graph (macros, linked parameters, port "
                "groups, schematic groups or placement) differs from its "
                "published source.");
  verifyFiles(directory, package);
  return scene;
}

// What the journal registers for a published package: its id (the SHA-256 of
// the exact manifest bytes), the manifest as a blob and the macro fingerprint
// the manifest lacks. Empty outside a journalled publication.
QJsonObject registrationFields(Context& context, const Package& package) {
  Journal* journal = workspaceJournal(context);
  if (!journal || !journal->available() || context.writeClass != "publication")
    return {};
  const QString blob = journal->storeBlob(package.manifestBytes);
  if (blob.isEmpty()) return {};
  return {
      {"package_id", "package:" + QString::fromLatin1(package.manifestHash)},
      {"manifest_blob", blob},
      {"manifest_bytes", double(package.manifestBytes.size())},
      {"macro_fingerprint",
       QString::fromLatin1(package.macroFingerprint.toHex())}};
}

void requireWorkspaceTarget(const QString& path) {
  const QFileInfo target(path);
  if (target.exists() || target.isSymLink())
    throw Error(
        "already_exists",
        "Choose a new package directory; existing paths are not overwritten.");
  if (!QDir(target.absolutePath()).exists())
    throw Error("missing_parent", "Create the package parent directory first.");
  if (!QFileInfo(target.absolutePath()).isWritable())
    throw Error("package_write_failed",
                "The package parent directory is not writable.");
}

RootTarget rootTarget(const PackageTarget& target) {
  return {target.root, target.rootPath, target.parent, target.name};
}

// Every file of a verified package with its manifest, as the copy into an
// output root proves them.
QVector<StagedEntry> stagedEntries(const Package& package) {
  QVector<StagedEntry> entries;
  for (const QJsonValue& value : package.manifest.value("files").toArray()) {
    const QJsonObject entry = value.toObject();
    entries.append({entry.value("path").toString(),
                    qint64(entry.value("size_bytes").toDouble()),
                    entry.value("sha256").toString().toLatin1()});
  }
  entries.append(
      {"manifest.json", package.manifestBytes.size(), package.manifestHash});
  return entries;
}

// Writes and verifies a package of an editable-profile scene into an existing
// empty private directory.
Package writeVerified(Context& context, ToonzScene& scene,
                      const QString& revision, const QString& directory,
                      const PackageExtras& extras) {
  SaveStep step;
  Package package;
  try {
    packageFault(context, "package:staged", step);
    package = writePackage(context, scene, revision, directory, step, extras);
    step    = {"verify", QString()};
    int drawings = 0;
    for (const QJsonValue& level : package.manifest.value("levels").toArray())
      drawings += level.toObject().value("drawings").toArray().size();
    const auto verified = [&extras, drawings](int count) {
      if (extras.progress) extras.progress(drawings + count);
    };
    reopenPackage(context, directory, package, true, verified);
    packageFault(context, "package:verify", step);
  } catch (const Error& error) {
    throw stepError(error.code, error.message, error.details, step);
  } catch (const TException& error) {
    throw stepError("native_error", QString::fromStdWString(error.getMessage()),
                    {}, step);
  } catch (const std::exception& error) {
    throw stepError("native_error", QString::fromUtf8(error.what()), {}, step);
  }
  return package;
}

QString projectRootDigest(Context& context, const QString& projectId) {
  return QString::fromLatin1(
      digest(grantedProjectFolder(context, projectId).toUtf8()));
}

// A bound draft's project as its package records it.
QJsonObject projectManifest(Context& context, const Document& document) {
  if (document.project.isEmpty()) return {};
  const QString id = document.project.value("project_id").toString();
  return {{"project_id", id}, {"root_sha256", projectRootDigest(context, id)}};
}

// The binding of the project a package's draft was created in. A project
// this worker has not listed, cannot read or finds in another folder refuses
// the open: a binding is never dropped silently.
QJsonObject boundProject(Context& context, const QJsonValue& recorded) {
  if (!recorded.isObject()) return {};
  const QString id = recorded.toObject().value("project_id").toString();
  QString reason   = "folder_changed";
  try {
    if (projectRootDigest(context, id) ==
        recorded.toObject().value("root_sha256").toString())
      return draftProject(context, id).binding;
  } catch (const Error& error) {
    reason = error.code == "not_found" ? "not_listed" : "unreadable";
  }
  throw Error(
      "project_unavailable",
      "The package's draft is bound to a project this worker cannot "
      "use; list the project's folder with project.list, then open "
      "the package again.",
      {{"project_id", id}, {"reason", reason}, {"hint", "project.list"}});
}

// A package written and verified in private staging, with the intent its
// publication records.
struct StagedPackage final {
  std::shared_ptr<PrivateDirectory> staging;
  std::shared_ptr<Package> package;
  QJsonObject intent;
};

// Validates `scene` and writes and verifies its package in private staging,
// after the checks of a target that does not exist yet.
StagedPackage stagePackage(Context& context, ToonzScene& scene,
                           const QString& revision, const PackageTarget& target,
                           const PackageExtras& extras) {
  if (target.root == "workspace")
    requireWorkspaceTarget(target.absolute);
  else
    requireRootTarget(rootTarget(target));
  validateAutomationScene(scene);
  StagedPackage staged;
  staged.staging = std::make_shared<PrivateDirectory>(context.runtimeDirectory +
                                                      "/package-XXXXXX");
  if (!staged.staging->isValid())
    throw stagedWriteError("package_write_failed",
                           "Cannot create a private package staging directory.",
                           "stage", QString(), false);
  staged.package = std::make_shared<Package>(
      writeVerified(context, scene, revision, staged.staging->path(), extras));
  staged.package->registration = registrationFields(context, *staged.package);
  if (!staged.package->registration.isEmpty())
    staged.intent = {{"package", staged.package->registration}};
  return staged;
}

// Validates `scene`, writes and verifies it in private staging and publishes
// it at `target`, never replacing.
Package publishScene(Context& context, ToonzScene& scene,
                     const QString& revision, const PackageTarget& target,
                     const PackageExtras& extras) {
  StagedPackage staged = stagePackage(context, scene, revision, target, extras);
  Package& package     = *staged.package;
  if (target.root != "workspace") {
    // The private staging stays private: its files are copied, never moved.
    package.storedRelative =
        publishToRoot(context, staged.staging->path(), rootTarget(target),
                      stagedEntries(package), staged.intent,
                      "package_write_failed");
    return package;
  }
#ifdef _WIN32
  // resolvePath admitted the package folder; each file in it must open there
  // too, or the package is published but cannot be read back. Refused before
  // the publication starts, so nothing changes.
  constexpr int MaxWindowsPathUnits = 259;  // MAX_PATH less its terminator
  for (const StagedEntry& entry : stagedEntries(package))
    if (QDir::cleanPath(target.absolute + '/' + entry.path).size() >
        MaxWindowsPathUnits)
      throw Error("path_denied",
                  "The path is longer than Windows opens (259 characters).",
                  {{"reason", "length"}, {"file", entry.path}});
#endif
  publishStaged(context, staged.staging->path(), target.absolute,
                "package_write_failed",
                "Cannot publish the verified package directory.",
                staged.intent);
  staged.staging->setAutoRemove(false);
  return package;
}

// publishScene into an output root with the copy deferred: the package is
// written and verified here, and the context holds the publication, whose
// copy runs on a thread of its own, as the write's deferred work. `result`
// builds the write's result once the package is published.
void deferScenePublication(
    Context& context, ToonzScene& scene, const QString& revision,
    const PackageTarget& target, const PackageExtras& extras,
    std::function<QJsonValue(const Package&)> result) {
  context.requireDeferredCapacity();
  const StagedPackage staged =
      stagePackage(context, scene, revision, target, extras);
  DeferredPublication::Plan plan;
  plan.publication = RootPublication::begin(
      context, staged.staging->path(), rootTarget(target),
      stagedEntries(*staged.package), staged.intent, "package_write_failed");
  plan.held   = staged.staging;
  plan.result = [package = staged.package,
                 result  = std::move(result)](const QString& stored) {
    package->storedRelative = stored;
    return result(*package);
  };
  context.deferred = std::make_unique<DeferredPublication>(context, std::move(plan));
}

// What publishPackage writes beside the scene: the document's own records.
PackageExtras documentExtras(Context& context, Document& document,
                             const PackageExtras& extras) {
  PackageExtras written = extras;
  written.intake        = intakeManifest(document);
  written.project       = projectManifest(context, document);
  written.curveData     = automationCurveManifest(document);
  written.soundOrigins  = automationSoundOrigins(document);
  written.resources =
      automationResourceManifest(document, extras.resourcesInStore);
  return written;
}

Package publishPackage(Context& context, Document& document,
                       const PackageTarget& target,
                       const PackageExtras& extras) {
  return publishScene(context, *document.scene, document.revisionText(), target,
                      documentExtras(context, document, extras));
}

// A package admitted for scene.open or scene.package_info.
struct Admission final {
  QString directory;
  Package package;
  QString kind;
  QString packageId;
  QJsonObject location;
  bool relocated = false;
  QJsonValue publishedBy;
};

[[noreturn]] void refuseUnregistered(const QString& reason) {
  throw Error("unregistered_package",
              "Open only a scene package a worker of this workspace published "
              "and registered; open other native scenes with "
              "scene.open_read_only and import them with "
              "scene.import_editable.",
              {{"reason", reason},
               {"next", "scene.import_editable"},
               {"hint", "scene.open_read_only"}});
}

// Why a manifest this registry does not hold is refused: registered once and
// expired, another manifest registered at this place, or never registered.
QString unregisteredReason(const Journal& journal, const QString& id,
                           const QJsonObject& location) {
  if (const QJsonObject* record = journal.package(id))
    if (record->value("expired").toBool()) return "registry_expired";
  for (const QString& other : journal.packageIds()) {
    const QJsonObject* record = journal.package(other);
    if (!record->value("expired").toBool() &&
        sameLocation(record->value("location").toObject(), location))
      return "manifest_changed";
  }
  return "not_registered";
}

// Registrations of a process without a journal (native domain tests): kept
// in memory with the manifest bytes, under the same admission rule. A worker
// always has a journal.
std::map<QString, QJsonObject>& unjournaledPackages() {
  static std::map<QString, QJsonObject> packages;
  return packages;
}

// The registration of a manifest and its registered bytes, or refusal.
QJsonObject registeredRecord(Context& context, const QString& id,
                             const QByteArray& bytes,
                             const QJsonObject& location) {
  Journal* journal = workspaceJournal(context);
  if (!journal || !journal->readable()) {
    const auto found = unjournaledPackages().find(id);
    if (found == unjournaledPackages().end())
      refuseUnregistered("not_registered");
    return found->second;
  }
  journal->refresh();
  const QJsonObject* record = journal->package(id);
  if (!record || record->value("expired").toBool())
    refuseUnregistered(unregisteredReason(*journal, id, location));
  if (journal->readBlob(record->value("manifest_blob").toString(),
                        bytes.size()) != bytes)
    throw Error("invalid_package",
                "The registered manifest of this package is missing from the "
                "workspace journal.",
                {{"package_id", id}});
  return *record;
}

// A manifest that names a version this build does not read is refused before
// the registry is asked: the registry would call it unregistered, which hides
// that the format is the unknown part. A manifest with no version is left to
// the registry, which a package this build wrote always passes.
void requireManifestVersion(const QByteArray& bytes) {
  const QJsonValue version =
      QJsonDocument::fromJson(bytes).object().value("version");
  if (version.isUndefined() ||
      (version.isDouble() && version.toDouble() == ManifestVersion))
    return;
  const QString shown =
      version.isDouble() ? QString::number(version.toDouble()) : "not a number";
  throw Error("invalid_package",
              QString("The package manifest is version %1; this build reads "
                      "version %2 only. Open the package with the build that "
                      "saved it.")
                  .arg(shown)
                  .arg(ManifestVersion),
              {{"reason", "manifest_version"},
               {"manifest_version", version.isDouble() ? version : QJsonValue()},
               {"supported_version", ManifestVersion}});
}

Admission registryAdmission(Context& context, const QString& directory) {
  const QFileInfo manifest(directory + "/manifest.json");
  if (!manifest.isFile() || manifest.size() > MaxManifestBytes)
    refuseUnregistered("not_registered");
  const QByteArray bytes     = readRegularFile(directory, "manifest.json");
  requireManifestVersion(bytes);
  const QString id           = "package:" + QString::fromLatin1(digest(bytes));
  const QJsonObject location = packageLocation(context, directory);
  const QJsonObject record   = registeredRecord(context, id, bytes, location);
  Admission admission;
  admission.directory        = directory;
  admission.location         = location;
  admission.packageId        = id;
  admission.package.manifest = QJsonDocument::fromJson(bytes).object();
  // A package registered before save modes existed is self-contained.
  if (admission.package.manifest.value("save_mode")
          .toString("self_contained") != "self_contained")
    throw Error("invalid_package",
                "This worker opens only self-contained packages.",
                {{"package_id", id}});
  admission.package.manifestHash     = digest(bytes);
  admission.package.manifestBytes    = bytes;
  admission.package.macroFingerprint = QByteArray::fromHex(
      record.value("macro_fingerprint").toString().toLatin1());
  admission.relocated =
      !sameLocation(record.value("location").toObject(), location);
  const QString writer =
      record.value("published_by").toString(record.value("w").toString());
  const bool current = writer == jobRegistry(context).instance();
  admission.kind     = current ? "this_worker" : "workspace_registry";
  admission.publishedBy =
      QJsonObject{{"worker_instance_id", writer}, {"current", current}};
  return admission;
}

// The workspace registry is the only admission: by registered content,
// wherever the package now lies inside a read root, whoever published it.
Admission admitPackage(Context& context, const QJsonObject& params) {
  if (params.contains("root")) {
    const PackageTarget target = packageTarget(context, params, "path", false);
    // The stored spelling, which the registry recorded at publication.
    const QString stored = storedPathBelow(target.rootPath, target.relative);
    if (stored.isEmpty()) refuseUnregistered("not_registered");
    return registryAdmission(context, QDir(target.rootPath).filePath(stored));
  }
  QString path = context.resolvePath(requiredString(params, "path"), false);
  if (QFileInfo(path).fileName() == "manifest.json")
    path = QFileInfo(path).absolutePath();
  const QString directory = QFileInfo(path).canonicalFilePath();
  if (directory.isEmpty() || !QFileInfo(directory).isDir())
    refuseUnregistered("not_registered");
  return registryAdmission(context, directory);
}

// Copies every file the registered manifest lists into private storage,
// checking each size and SHA-256 while copying, and refuses a package with
// a changed, missing or unlisted file. The native load reads only the copy.
QString copyIn(Context& context, const Admission& admission) {
  PrivateDirectory copy(context.runtimeDirectory + "/opened-XXXXXX");
  if (!copy.isValid())
    throw Error("package_read_failed", "Cannot create a private package copy.");
  QSet<QString> listed{"manifest.json"};
  for (const QJsonValue& value :
       admission.package.manifest.value("files").toArray()) {
    const QJsonObject entry = value.toObject();
    const QString relative  = entry.value("path").toString();
    QByteArray bytes;
    try {
      bytes = readRegularFile(admission.directory, relative);
    } catch (const Error& error) {
      throw Error(error.code, error.message,
                  automationResourceFileDetails(admission.package.manifest,
                                                relative, "missing"));
    }
    if (bytes.size() != entry.value("size_bytes").toDouble() ||
        QString::fromLatin1(digest(bytes)) != entry.value("sha256").toString())
      throw Error("invalid_package",
                  "A package file changed after publication.",
                  automationResourceFileDetails(admission.package.manifest,
                                                relative, "changed"));
    writePrivateFile(copy.filePath(relative), bytes);
    listed.insert(relative);
    writeFaultFires(context, "reopen:copy");
  }
  writePrivateFile(copy.filePath("manifest.json"),
                   admission.package.manifestBytes);
  QDirIterator files(admission.directory,
                     QDir::Files | QDir::Hidden | QDir::System,
                     QDirIterator::Subdirectories);
  while (files.hasNext())
    if (!listed.contains(
            QDir(admission.directory).relativeFilePath(files.next())))
      throw Error("invalid_package",
                  "The package contains an unrecorded file.");
  copy.setAutoRemove(false);
  return copy.path();
}

// Removes a private copy that no document took.
struct CopyGuard final {
  QString path;
  bool keep = false;
  ~CopyGuard() {
    if (!keep && !path.isEmpty()) removeApprovedTree(path);
  }
};

QJsonObject admissionReport(const Admission& admission) {
  return {
      {"admission", admission.kind},
      {"location", admission.location.isEmpty()
                       ? QJsonValue()
                       : QJsonValue(admission.location)},
      {"package_id", admission.packageId},
      {"relocated", admission.relocated},
      {"published_by", admission.publishedBy},
      {"provenance", admission.package.manifest.value("provenance").isObject()
                         ? admission.package.manifest.value("provenance")
                         : QJsonValue()}};
}

// Handles of the empty columns after the last used one: the native saver
// writes no column, object or effect for them.
QJsonArray droppedColumns(Document& document) {
  TXsheet* sheet = document.scene->getXsheet();
  QJsonArray handles;
  for (int index = sheet->getFirstFreeColumnIndex();
       index < sheet->getColumnCount(); ++index)
    if (TXshColumn* column = sheet->getColumn(index))
      handles.append(document.idForColumn(column));
  return handles;
}

QJsonObject packageSummary(const Package& package) {
  qint64 bytes           = package.manifestBytes.size();
  const QJsonArray files = package.manifest.value("files").toArray();
  for (const QJsonValue& entry : files)
    bytes += qint64(entry.toObject().value("size_bytes").toDouble());
  return {{"manifest_sha256", QString::fromLatin1(package.manifestHash)},
          {"files", files.size() + 1},
          {"bytes", double(bytes)},
          {"save_mode", "self_contained"}};
}

// Registers a published package in the workspace registry and returns what
// scene.save_copy and subxsheet.export_package report about it.
QJsonObject publishedRecord(Context& context, const Package& package,
                            const PackageTarget& target) {
  const bool workspace = target.root == "workspace";
  const QString directory =
      workspace ? target.absolute
                : QDir(target.rootPath).filePath(package.storedRelative);
  const QJsonObject location = packageLocation(context, directory);
  Journal* journal           = workspaceJournal(context);
  const bool registered      = journal && !package.registration.isEmpty();
  if (registered) {
    QJsonObject fields = package.registration;
    fields.insert("operation_id", context.writeOperation);
    fields.insert("location", location);
    fields.insert("published_by", journal->instance());
    journal->registerPackage(fields);
  } else if (!journal) {
    unjournaledPackages()["package:" +
                          QString::fromLatin1(package.manifestHash)] = {
        {"location", location},
        {"published_by", jobRegistry(context).instance()},
        {"macro_fingerprint",
         QString::fromLatin1(package.macroFingerprint.toHex())}};
  }
  int drawings = 0;
  for (const QJsonValue& entry : package.manifest.value("levels").toArray())
    drawings += entry.toObject().value("drawings").toArray().size();
  // No absolute path of an output root appears in a result.
  const auto absolute = [&](const QString& path) {
    return workspace ? QJsonValue(path) : QJsonValue();
  };
  QJsonObject result = packageSummary(package);
  for (const auto& field : std::initializer_list<QPair<QString, QJsonValue>>{
           {"package_directory", absolute(directory)},
           {"scene_path", absolute(directory + "/scene.tnz")},
           {"manifest_path", absolute(directory + "/manifest.json")},
           {"verified_drawings", drawings},
           {"package_id",
            "package:" + QString::fromLatin1(package.manifestHash)},
           {"registered", registered},
           {"location", location},
           {"staging", workspace ? "private_rename" : "private_then_copy"}})
    result.insert(field.first, field.second);
  return result;
}

// What scene.save_copy reports beyond the published package's record.
QJsonObject savedCopyRecord(Context& context, const Package& package,
                            const PackageTarget& target,
                            const QJsonArray& dropped,
                            const QJsonObject& provenance,
                            const QString& documentId,
                            const QString& revision) {
  QJsonObject result = publishedRecord(context, package, target);
  result.insert("trailing_empty_columns_dropped", dropped);
  result.insert("provenance",
                provenance.isEmpty() ? QJsonValue() : QJsonValue(provenance));
  result.insert("document_id", documentId);
  result.insert("revision", revision);
  return result;
}

// Into an output root the copy is deferred (DeferredWrite): the package is
// written and verified here, on the application thread, which is the
// snapshot; the copy of its files, which can be gigabytes, runs on a thread of
// its own; the rename, the registration and the answer come back here. What
// the result reports of the document is read once the package is staged and
// kept, since the document may change or go before the copy ends.
void deferSaveCopy(Context& context, Document& document,
                   const PackageTarget& target) {
  const auto dropped = std::make_shared<QJsonArray>();
  const QString id   = document.id;
  const QString revision   = document.revisionText();
  const QJsonObject provenance = document.provenance;
  deferScenePublication(
      context, *document.scene, revision, target,
      documentExtras(context, document,
                     {document.provenance, document.sourceScene, {}}),
      [&context, target, dropped, id, revision,
       provenance](const Package& package) -> QJsonValue {
        return savedCopyRecord(context, package, target, *dropped, provenance,
                               id, revision);
      });
  *dropped = droppedColumns(document);
}

QJsonObject saveCopy(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  const PackageTarget target =
      packageTarget(context, params, "directory", true);
  if (target.root != "workspace") {
    deferSaveCopy(context, document, target);
    return {};
  }
  const Package package =
      publishPackage(context, document, target,
                     {document.provenance, document.sourceScene, {}});
  return savedCopyRecord(context, package, target, droppedColumns(document),
                         document.provenance, document.id,
                         document.revisionText());
}

// Durably names the package a write reads, so package.remove refuses to
// remove it meanwhile.
void pinPackage(Context& context, const QJsonObject& location) {
  Journal* journal = workspaceJournal(context);
  if (!journal || context.writeOperation.isEmpty()) return;
  journal->pin(
      {{"operation_id", context.writeOperation}, {"location", location}});
}

// Loads an admitted package from a private copy checked while copied, so no
// change after the check can reach the native loader, as a new document. An
// imported package's document keeps its provenance and source scene copy.
Document& openAdmitted(Context& context, const Admission& admission,
                       bool checkMacros) {
  // The package's resources are held from the moment they are admitted to the
  // store until the document lists them.
  const ResourceAdmission resources(context);
  const QString copy = copyIn(context, admission);
  CopyGuard guard{copy};
  auto scene = reopenPackage(context, copy, admission.package, checkMacros);
  const QJsonObject project =
      boundProject(context, admission.package.manifest.value("project"));
  const auto sounds =
      adoptAutomationSounds(context, *scene, admission.package.manifest);
  context.markMutationStarted();
  Document& document    = context.addDocument(std::move(scene));
  document.soundSources = sounds;
  adoptAutomationCurves(document, admission.package.manifest, copy);
  adoptAutomationResources(context, document, admission.package.manifest);
  document.project      = project;
  document.privateCopies.append(copy);
  guard.keep = true;
  adoptIntakeManifest(document,
                      admission.package.manifest.value("intake").toObject());
  const QJsonValue provenance = admission.package.manifest.value("provenance");
  const QString source        = QDir(copy).filePath(packageSourceScenePath());
  if (provenance.isObject() && QFileInfo(source).isFile()) {
    document.provenance  = provenance.toObject();
    document.sourceScene = source;
  }
  initializeAutomationRig(document);
  return document;
}

// The package a completed import job of this worker wrote, admitted by the
// manifest digest the job reported; it registers when the document is saved.
Admission importAdmission(Context& context, const QString& jobId) {
  const ImportedPackage imported = importedPackage(context, jobId);
  const QFileInfo manifest(imported.directory + "/manifest.json");
  if (!manifest.isFile() || manifest.size() > MaxManifestBytes)
    throw Error("invalid_package", "The import job's package is missing.",
                {{"job_id", jobId}});
  const QByteArray bytes = readRegularFile(imported.directory, "manifest.json");
  const QString id       = "package:" + QString::fromLatin1(digest(bytes));
  if (id != imported.packageId)
    throw Error("invalid_package",
                "The import job's package differs from the one it reported.",
                {{"job_id", jobId}, {"package_id", imported.packageId}});
  Admission admission;
  admission.directory             = imported.directory;
  admission.kind                  = "import_job";
  admission.packageId             = id;
  admission.package.manifest      = QJsonDocument::fromJson(bytes).object();
  admission.package.manifestHash  = digest(bytes);
  admission.package.manifestBytes = bytes;
  return admission;
}

QJsonObject openPackage(Context& context, const QJsonObject& params) {
  const bool imported = params.contains("import_job_id");
  if (imported == params.contains("path") ||
      (imported && params.contains("root")))
    throw Error("invalid_params",
                "Name exactly one of path (with optional root) and "
                "import_job_id.");
  context.requireDocumentCapacity();
  if (imported) {
    const QString job         = requiredString(params, "import_job_id");
    const Admission admission = importAdmission(context, job);
    Document& document        = openAdmitted(context, admission, false);
    noteAdoption(context, job);
    QJsonObject result = admissionReport(admission);
    result.insert("document_id", document.id);
    result.insert("revision", document.revisionText());
    result.insert("package_directory", QJsonValue());
    return result;
  }
  const Admission admission = admitPackage(context, params);
  pinPackage(context, admission.location);
  Document& document = openAdmitted(context, admission, true);
  QJsonObject result = admissionReport(admission);
  result.insert("document_id", document.id);
  result.insert("revision", document.revisionText());
  result.insert("package_directory", params.contains("root")
                                         ? QJsonValue()
                                         : QJsonValue(admission.directory));
  return result;
}

// The package package.remove may remove: registered under the expected id
// and exactly its registered manifest's files.
struct Removal final {
  PackageTarget target;
  QString rootPath;
  QString packageId;
  QJsonObject location;
  QJsonObject identities;
};

Removal admitRemoval(Context& context, const QJsonObject& params) {
  Removal removal;
  removal.target       = packageTarget(context, params, "directory", true);
  const bool workspace = removal.target.root == "workspace";
  if (!workspace && !context.outputRoots.value(removal.target.root).modify)
    throw Error("modify_not_granted",
                "Removing from this output root needs --output-modify.",
                {{"root", removal.target.root}});
  removal.rootPath = workspace ? context.workspace() : removal.target.rootPath;
  if (!rootDirectoryExists(removal.rootPath, removal.target.relative))
    throw Error("not_found", "No package directory is at this path.");
  if (!workspace) {
    removal.target.relative =
        storedPathBelow(removal.rootPath, removal.target.relative);
    removal.target.absolute =
        QDir(removal.rootPath).filePath(removal.target.relative);
  }
  const QString directory = removal.target.absolute;
  const QByteArray bytes  = readRegularFile(directory, "manifest.json");
  removal.packageId       = "package:" + QString::fromLatin1(digest(bytes));
  removal.location        = packageLocation(context, directory);
  if (removal.packageId != requiredString(params, "expected_package_id"))
    refuseUnregistered("manifest_changed");
  registeredRecord(context, removal.packageId, bytes, removal.location);
  Package package;
  package.manifest      = QJsonDocument::fromJson(bytes).object();
  package.manifestBytes = bytes;
  package.manifestHash  = digest(bytes);
  removal.identities    = verifyPackageFiles(
      removal.rootPath, removal.target.relative, stagedEntries(package));
  return removal;
}

void requireUnpinned(Context& context, const QJsonObject& location) {
  Journal* journal = workspaceJournal(context);
  if (!journal) return;
  journal->refresh();
  if (const JournalOperation* other =
          journal->pinning(location, context.writeOperation))
    throw Error("in_use",
                "A running worker is saving, opening or removing this "
                "package; nothing was removed.",
                {{"operation_id", other->operationId},
                 {"worker_instance_id", other->writer}});
}

QJsonObject removePackage(Context& context, const QJsonObject& params) {
  const Removal removal = admitRemoval(context, params);
  requireUnpinned(context, removal.location);
  const QString trash =
      trashName(context.writeOperation.isEmpty() ? removal.packageId
                                                 : context.writeOperation);
  context.markMutationStarted();
  if (Journal* journal = workspaceJournal(context)) {
    const QByteArray identities =
        QJsonDocument(removal.identities).toJson(QJsonDocument::Compact);
    journal->intent({{"operation_id", context.writeOperation},
                     {"location", removal.location},
                     {"trash", trash},
                     {"package_id", removal.packageId},
                     {"identities_blob", journal->storeBlob(identities)},
                     {"identities_bytes", double(identities.size())}});
  }
  if (writeFaultFires(context, "remove:verified"))
    throw Error("package_write_failed", "The removal failed before any change.",
                {{"stage", "verify"}, {"published", false}});
  try {
    trashPackage(removal.rootPath, removal.target.relative, trash);
  } catch (const Error&) {
    context.resetMutationStarted();
    throw;
  }
  writeFaultFires(context, "remove:trashed");
  const QString& relative    = removal.target.relative;
  const int slash            = relative.lastIndexOf('/');
  const QString parent       = slash < 0 ? QString() : relative.left(slash);
  const TrashCleanup cleanup = finishTrash(removal.rootPath, parent, trash,
                                           removal.identities, &context);
  QJsonObject trashPlace     = removal.location;
  trashPlace.insert("path", parent.isEmpty() ? trash : parent + '/' + trash);
  return {{"removed", true},
          {"package_id", removal.packageId},
          {"location", removal.location},
          {"files_removed", cleanup.filesRemoved},
          {"bytes_freed", double(cleanup.bytesFreed)},
          {"residue", QJsonArray::fromStringList(cleanup.residue)},
          {"residue_count", cleanup.residueCount},
          {"trash", cleanup.removed ? QJsonValue() : QJsonValue(trashPlace)}};
}

using DrawingIndex = std::map<TXshSimpleLevel*, std::set<TFrameId>>;

// Sound columns are admitted by clip enumeration in validateAutomationAudio,
// annotation columns by validateAutomationAnnotations; their getCell()
// allocates a cell per call or holds no drawing.
std::pair<int, int> drawingColumnRange(TXshColumn* column) {
  if (!column || column->isEmpty() || column->getZeraryFxColumn() ||
      column->getSoundColumn() || column->getSoundTextColumn())
    return {0, -1};
  if (!column->getLevelColumn() && !column->getMeshColumn())
    throw Error("unsupported_column",
                "This package profile supports drawing and generator columns.");
  int first = 0;
  int last  = 0;
  column->getRange(first, last);
  // Rows 0 to 999999, as TXsheet::maxRowCount admits on load.
  if (first < 0 || last > 999999)
    throw Error("scene_limit",
                "The scene exceeds the supported exposure limit.");
  return {first, last};
}

void validateExposure(ToonzScene& scene, const TXshCell& cell,
                      DrawingIndex& drawings) {
  if (cell.isEmpty()) return;
  if (TXshChildLevel* child = cell.m_level->getChildLevel()) {
    if (!scene.getLevelSet()->hasLevel(child->getName()) ||
        cell.m_frameId.getNumber() < 1 || !cell.m_frameId.getLetter().isEmpty())
      throw Error("missing_level",
                  "An instance cell names a missing sub-xsheet or frame.");
    return;
  }
  TXshSimpleLevel* level = cell.getSimpleLevel();
  if (!level || !scene.getLevelSet()->hasLevel(level->getName()))
    throw Error("missing_level",
                "An exposure references an unsupported or missing level.");
  if (!drawings.count(level)) {
    const std::vector<TFrameId> frames = level->getFids();
    drawings.emplace(level, std::set<TFrameId>(frames.begin(), frames.end()));
  }
  if (!drawings.at(level).count(cell.m_frameId))
    throw Error("missing_drawing", "An exposure references a missing drawing.");
}

// Every sheet's cells: the top sheet and each sub-xsheet's sheet once; the
// exposure limit counts the cells of all of them.
void validateCells(ToonzScene& scene) {
  qint64 cells = 0;
  DrawingIndex drawings;
  for (TXsheet* sheet : nestGraph(scene).sheets) {
    if (sheet->getColumnCount() > 4096)
      throw Error("scene_limit",
                  "The scene exceeds the supported column limit.");
    for (int index = 0; index < sheet->getColumnCount(); ++index) {
      const auto range = drawingColumnRange(sheet->getColumn(index));
      cells += range.second - range.first + 1;
      if (cells > 1000000)
        throw Error("scene_limit",
                    "The scene exceeds the supported exposure limit.");
      for (int row = range.first; row <= range.second; ++row)
        validateExposure(scene, sheet->getCell(row, index), drawings);
    }
  }
}

QJsonObject textSchema() { return {{"type", "string"}, {"minLength", 1}}; }

// The admission of a level that is neither a simple level nor a sound level
// (W6 base step B2). A W6 lane that admits a kind adds one case here and
// returns for it: child levels (subxsheet X1), sound-text levels (notes N1),
// mesh levels (deform R6). Every other kind is refused.
void admitOtherLevel(TXshLevel& level) {
  // Sub-xsheets: validateAutomationSubxsheets checks their sheets.
  if (level.getChildLevel()) return;
  // Annotation columns: the text levels their cells hold.
  if (level.getSoundTextLevel()) return;
  throw Error("unsupported_level",
              "The scene contains an unsupported level type.");
}

}  // namespace

PackageTarget packageTarget(Context& context, const QJsonObject& params,
                            const QString& field, bool write) {
  const QString path = requiredString(params, field);
  PackageTarget result;
  if (!params.contains("root")) {
    result.root     = "workspace";
    result.absolute = context.resolvePath(path, write);
    result.relative =
        QDir(context.workspace()).relativeFilePath(result.absolute);
    result.name = QFileInfo(result.absolute).fileName();
    return result;
  }
  result.root = requiredString(params, "root");
  if (!context.outputRoots.contains(result.root))
    throw Error("root_unavailable", "Name an output root granted at launch.",
                {{"root", result.root}});
  const QString problem = rootPathProblem(path, write ? 1 : 0);
  if (!problem.isEmpty())
    throw Error("invalid_path",
                "Name the package directory relative to the root with forward "
                "slashes, no . or .., and a new last component of letters, "
                "digits, . _ or - that does not start with .groundzero-.",
                {{"reason", problem == "reserved" ? "reserved" : "grammar"},
                 {"field", field}});
  result.rootPath = context.outputRoots.value(result.root).path;
  result.relative = path;
  result.absolute = QDir(result.rootPath).filePath(path);
  const int slash = path.lastIndexOf('/');
  result.parent   = slash < 0 ? QString() : path.left(slash);
  result.name     = path.mid(slash + 1);
  return result;
}

QString packageLevelPath(int index, int type) {
  const QString prefix = "assets/level-" + QString::number(index);
  if (type == PLI_XSHLEVEL) return prefix + ".pli";
  if (type == TZP_XSHLEVEL) return prefix + ".tlv";
  if (type == OVL_XSHLEVEL) return prefix + "..png";
  if (type == META_XSHLEVEL) return prefix + ".tzm";
  if (type == MESH_XSHLEVEL) return prefix + "..mesh";
  throw Error(
      "unsupported_level",
      "Only vector, Toonz raster, RGBA, META and mesh drawings can be saved.");
}

void validateAutomationScene(ToonzScene& scene) {
  validateAutomationFxGraph(scene);
  validateAutomationPaths(scene);
  validateAutomationRig(scene);
  validateAutomationPoses(scene);
  validateAutomationMorphHints(scene);
  validateAutomationStoryboard(scene);
  validateAutomationAnnotations(scene);
  validateAutomationExpressions(scene);
  TLevelSet* levels = scene.getLevelSet();
  if (levels->getLevelCount() > MaxLevels)
    throw Error("scene_limit", "The scene exceeds 256 levels.");
  int drawings = 0;
  for (int index = 0; index < levels->getLevelCount(); ++index) {
    TXshLevel* listed = levels->getLevel(index);
    if (listed->getSoundLevel()) continue;
    TXshSimpleLevel* level = listed->getSimpleLevel();
    if (!level) {
      admitOtherLevel(*listed);
      continue;
    }
    validateLevelProfile(level);
    if (level->getFrameCount() == 0)
      throw Error("empty_level",
                  "Create a drawing in each level before saving or rendering.");
    drawings += level->getFrameCount();
    if (drawings > MaxDrawings)
      throw Error("scene_limit", "The scene exceeds 4096 drawings.");
  }
  validateAutomationAudio(scene);
  requireAssetGrowth(scene, 0);
  validateCells(scene);
  validateAutomationHooks(scene);
  validateAutomationSubxsheets(scene);
  validateAutomationRemaps(scene);
  validateAutomationPlastic(scene);
}

std::unique_ptr<ToonzScene> createRenderSnapshot(Context& context,
                                                 Document& document,
                                                 const QString& directory,
                                                 QString* manifestSha256) {
  PackageTarget target;
  target.root           = "workspace";
  target.absolute       = context.resolvePath(directory, true);
  PackageExtras extras;
  extras.resourcesInStore = true;
  const Package package   = publishPackage(context, document, target, extras);
  if (manifestSha256)
    *manifestSha256 = QString::fromLatin1(package.manifestHash);
  return reopenPackage(context, directory, package);
}

QString writeAutomationSnapshot(Context& context, Document& document,
                                const QString& directory) {
  validateAutomationScene(*document.scene);
  PackageExtras written;
  written.intake       = intakeManifest(document);
  written.project      = projectManifest(context, document);
  written.curveData    = automationCurveManifest(document);
  written.soundOrigins = automationSoundOrigins(document);
  // A helper process cannot reach the worker's resource store.
  written.resources =
      automationResourceManifest(document, /*resourcesInStore=*/false);
  const Package package = writeVerified(context, *document.scene,
                                        document.revisionText(), directory,
                                        written);
  return QString::fromLatin1(package.manifestHash);
}

std::unique_ptr<ToonzScene> reopenAutomationSnapshot(Context& context,
                                                     const QString& directory) {
  const QByteArray bytes = readRegularFile(directory, "manifest.json");
  Package package;
  package.manifest      = QJsonDocument::fromJson(bytes).object();
  package.manifestBytes = bytes;
  package.manifestHash  = digest(bytes);
  // The macro fingerprint is a property of the worker that wrote the package.
  return reopenPackage(context, directory, package, false);
}

VerifiedPackage writeVerifiedPackage(Context& context, ToonzScene& scene,
                                     const QString& revision,
                                     const QString& directory,
                                     const PackageExtras& extras) {
  validateAutomationScene(scene);
  const Package package =
      writeVerified(context, scene, revision, directory, extras);
  VerifiedPackage result;
  result.manifest       = package.manifest;
  result.manifestBytes  = package.manifestBytes;
  result.manifestSha256 = QString::fromLatin1(package.manifestHash);
  result.bytes          = package.manifestBytes.size();
  for (const QJsonValue& entry : package.manifest.value("files").toArray())
    result.bytes += qint64(entry.toObject().value("size_bytes").toDouble());
  for (const QJsonValue& level : package.manifest.value("levels").toArray())
    result.drawings += level.toObject().value("drawings").toArray().size();
  return result;
}

std::unique_ptr<ToonzScene> automationSceneCopy(Context& context,
                                                Document& document,
                                                const QString& directory) {
  validateAutomationScene(*document.scene);
  PackageExtras extras;
  extras.curveData    = automationCurveManifest(document);
  const Package whole = writeVerified(
      context, *document.scene, document.revisionText(), directory, extras);
  return reopenPackage(context, directory, whole);
}

DefinitionScene automationDefinitionScene(Context& context, Document& document,
                                          const QString& name) {
  PrivateDirectory work(context.runtimeDirectory + "/subxsheet-export-XXXXXX");
  if (!work.isValid())
    throw Error("package_write_failed",
                "Cannot create a private export directory.",
                {{"stage", "stage"}, {"published", false}});
  validateAutomationScene(*document.scene);
  PackageExtras extras;
  extras.curveData    = automationCurveManifest(document);
  const Package whole = writeVerified(
      context, *document.scene, document.revisionText(), work.path(), extras);
  const TFilePath sub(work.filePath("definition.tnz").toStdWString());
  {
    // The native sub-xsheet save runs on a private reopened copy, never on
    // the document (probe P-7: it changes the saving scene's version).
    std::unique_ptr<ToonzScene> copy =
        reopenPackage(context, work.path(), whole);
    TXshLevel* level = copy->getLevelSet()->getLevel(name.toStdWString());
    if (!level || !level->getChildLevel())
      throw Error("internal_error",
                  "The reopened copy lacks the exported sub-xsheet.");
    // The same folder, and the same path before and after, so the save looks
    // up no project above the private directory.
    copy->setScenePath(sub);
    TFilePath target = sub;
    copy->save(target, level->getChildLevel()->getXsheet(), false);
  }
  if (writeFaultFires(context, "export:definition"))
    throw Error("package_write_failed",
                "Cannot write the exported sheet; nothing was published.",
                {{"stage", "definition"}, {"published", false}});
  DefinitionScene result;
  result.scene = std::make_unique<ToonzScene>();
  result.scene->setProject(context.project());
  result.scene->loadTnzFile(sub);
  const PaletteTypes::SceneScope textures(result.scene.get());
  TLevelSet* cast = result.scene->getLevelSet();
  int simple      = 0;
  for (int index = 0; index < cast->getLevelCount(); ++index)
    if (cast->getLevel(index)->getSimpleLevel()) ++simple;
  for (const QJsonValue& value : whole.manifest.value("levels").toArray()) {
    const QJsonObject entry = value.toObject();
    if (!cast->getLevel(entry.value("name").toString().toStdWString()))
      continue;
    reopenLevel(context, *result.scene, entry);
    result.drawings += entry.value("drawings").toArray().size();
    --simple;
  }
  if (result.scene->hasUnrecognizedSceneData() || simple != 0)
    throw Error("invalid_package",
                "The exported sheet's cast differs from the sub-xsheet's.",
                {{"section", "levels"}});
  PaletteTypes::requireTextureFiles(*result.scene);
  return result;
}

QJsonObject publishAutomationScene(Context& context, ToonzScene& scene,
                                   const QString& revision,
                                   const PackageTarget& target,
                                   const QJsonArray& curveData) {
  PackageExtras extras;
  extras.curveData = curveData;
  const Package package =
      publishScene(context, scene, revision, target, extras);
  return publishedRecord(context, package, target);
}

OpenedPackage openAutomationPackage(Context& context,
                                    const QJsonObject& params) {
  const Admission admission = admitPackage(context, params);
  pinPackage(context, admission.location);
  OpenedPackage opened;
  opened.copy = copyIn(context, admission);
  CopyGuard guard{opened.copy};
  opened.scene = reopenPackage(context, opened.copy, admission.package);
  guard.keep   = true;
  return opened;
}

QJsonArray persistenceOperations() {
  const QJsonObject root{{"type", "string"},
                         {"minLength", 1},
                         {"maxLength", 32},
                         {"pattern", "^[a-z][a-z0-9_-]{0,31}$"}};
  const QJsonObject save = operation(
      "scene.save_copy",
      "Save a new self-contained native scene package and independently "
      "decode every drawing. Without root the directory is a workspace path; "
      "with root it is relative to that output root, where the verified "
      "files are copied in and published with one no-replace rename.",
      {{"document_id", textSchema()},
       {"directory", textSchema()},
       {"root", root}},
      {"document_id", "directory"}, true);
  return {
      save, savePreflightOperation(),
      operation("scene.open",
                "Open a package this workspace registered, from a private "
                "copy; with root the path is relative to that output root. "
                "With import_job_id instead of path, open the package a "
                "completed scene_import job wrote; it registers when saved.",
                {{"path", textSchema()},
                 {"root", root},
                 {"import_job_id", QJsonObject{{"type", "string"},
                                               {"minLength", 1},
                                               {"maxLength", 80}}}},
                {}, true),
      operation("package.remove",
                "Remove a package this workspace registered, only if it "
                "matches its registered manifest exactly. The directory "
                "disappears in one rename; only the listed files, unchanged "
                "since verification, are deleted; anything else stays and is "
                "reported as residue. The registration stays, so other "
                "copies of the same bytes remain admissible.",
                {{"directory", textSchema()},
                 {"root", root},
                 {"expected_package_id",
                  QJsonObject{{"type", "string"},
                              {"minLength", 1},
                              {"maxLength", 72},
                              {"pattern", "^package:[0-9a-f]{64}$"}}}},
                {"directory", "expected_package_id"}, true),
      operation("scene.package_info",
                "Inspect a package this workspace registered; with root the "
                "path is relative to that output root.",
                {{"path", textSchema()}, {"root", root}}, {"path"})};
}

QJsonValue executePersistence(Context& context, const QString& method,
                              const QJsonObject& params) {
  if (method == "scene.save_copy") return saveCopy(context, params);
  if (method == "scene.save_preflight") return savePreflight(context, params);
  if (method == "scene.open") return openPackage(context, params);
  if (method == "package.remove") return removePackage(context, params);
  if (method == "scene.package_info") {
    const Admission admission = admitPackage(context, params);
    verifyFiles(admission.directory, admission.package);
    QJsonObject result = admission.package.manifest;
    if (!result.contains("save_mode")) {
      result.insert("save_mode", "self_contained");
      result.insert("not_contained", packageNotContained());
    }
    const QJsonObject report = admissionReport(admission);
    for (auto it = report.begin(); it != report.end(); ++it)
      result.insert(it.key(), it.value());
    return result;
  }
  throw Error("method_not_found",
              "The persistence operation is not available.");
}

}  // namespace GroundzeroAutomation
