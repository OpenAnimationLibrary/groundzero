#include "automation_resources.h"

#include "automation_files.h"
#include "automation_jobs.h"
#include "automation_resource_store.h"
#include "automation_scene_shared.h"
#include "automation_shared_parse.h"

#include "../toonzlib/exrlevelsource.h"
#include "tfx.h"
#include "tmacrofx.h"
#include "tnotanimatableparam.h"
#include "tparamcontainer.h"
#include "toonz/fxdag.h"
#include "toonz/levelset.h"
#include "toonz/lut3d.h"
#include "toonz/particlecache.h"
#include "toonz/tcolumnfx.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/toonzscene.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txshlevel.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImageReader>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QTextStream>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iostream>
#include <set>

#ifndef _WIN32
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace GroundzeroAutomation {
namespace {

// The effect parameters that name a resource, by effect type.
struct FileParameter final {
  const char* type;
  const char* parameter;
  const char* kind;
};

const std::vector<FileParameter>& fileParameters() {
  static const std::vector<FileParameter> table{
      {"STD_lut3DBakeFx", "lutFile", "lut"},
      {"STD_openExrAovFx", "exrFile", "exr_sequence"},
      {"STD_particleCacheFx", "cacheFile", "particle_cache"}};
  return table;
}

const QStringList& resourceKinds() {
  static const QStringList kinds{"lut", "exr_sequence", "particle_cache",
                                 "reference_image"};
  return kinds;
}

QString helperKind(const QString& kind) {
  if (kind == "exr_sequence") return "exr";
  if (kind == "reference_image") return "image";
  return kind;
}

QString hexSha(const QByteArray& bytes) {
  return QString::fromLatin1(
      QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

}  // namespace

QString automationResourceId(const QString& kind, const QString& sha256) {
  return "res_" + hexSha((kind + ':' + sha256).toUtf8()).left(32);
}

namespace {

// ---------------------------------------------------------------------------
// The effects that name resources.

// Every effect of the scene's sheets, a macro's members and a generator
// column's effect included, each with the graph node that holds it.
void forEachEffect(ToonzScene& scene,
                   const std::function<void(TFx* node, TFx* effect)>& visit) {
  std::vector<TXsheet*> sheets{scene.getXsheet()};
  TLevelSet* levels = scene.getLevelSet();
  for (int index = 0; index < levels->getLevelCount(); ++index)
    if (TXshChildLevel* child = levels->getLevel(index)->getChildLevel())
      if (child->getXsheet()) sheets.push_back(child->getXsheet());
  for (TXsheet* sheet : sheets) {
    std::set<TFx*> unique;
    sheet->getFxDag()->getInternalFxs()->getFxs(unique);
    for (int index = 0; index < sheet->getColumnCount(); ++index)
      if (TXshColumn* column = sheet->getColumn(index))
        if (column->getFx()) unique.insert(column->getFx());
    // The uses, the users listed per resource and the first failure follow
    // this order, so it is the scene order, not the address order.
    std::vector<TFx*> nodes(unique.begin(), unique.end());
    sortFxsInSceneOrder(nodes);
    for (TFx* node : nodes) {
      if (!node) continue;
      if (auto* wrapper = dynamic_cast<TZeraryColumnFx*>(node)) {
        if (wrapper->getZeraryFx()) visit(node, wrapper->getZeraryFx());
      } else if (auto* macro = dynamic_cast<TMacroFx*>(node)) {
        for (const TFxP& member : macro->getFxs())
          visit(node, member.getPointer());
      } else {
        visit(node, node);
      }
    }
  }
}

// One effect parameter that names a file a resource could hold.
struct FileUse final {
  TFx* node           = nullptr;
  TFx* effect         = nullptr;
  TStringParam* param = nullptr;
  QString parameter;
  QString kind;
};

std::vector<FileUse> fileUses(ToonzScene& scene) {
  std::vector<FileUse> uses;
  forEachEffect(scene, [&uses](TFx* node, TFx* effect) {
    const std::string type = effect->getFxType();
    for (const FileParameter& row : fileParameters()) {
      if (type != row.type) continue;
      auto* param = dynamic_cast<TStringParam*>(
          effect->getParams()->getParam(row.parameter));
      if (param && !param->getValue().empty())
        uses.push_back({node, effect, param, row.parameter, row.kind});
    }
  });
  return uses;
}

QString useValue(const FileUse& use) {
  return QString::fromStdWString(use.param->getValue());
}

// ---------------------------------------------------------------------------
// The store and what this process verified in it.

QString storeDirectory(const Context& context) {
  return QDir(context.workspace()).filePath(ResourceStoreName);
}

// The path an effect parameter holds for a resource below `base`.
QString resourceTarget(const QString& base, const Resource& resource) {
  const QString entry = QDir(base).filePath(resource.entry);
  return resource.pattern.isEmpty() ? entry
                                    : QDir(entry).filePath(resource.pattern);
}

QString filePathOf(const QString& entry, const ResourceFile& file) {
  return file.path.isEmpty() ? entry : QDir(entry).filePath(file.path);
}

// What a store file is (device, inode, size, modification time, kind).
#ifdef _WIN32
using StoreIdentity = StoreFiles::Identity;
#else
using StoreIdentity = FileIdentity;
#endif

struct VerifiedEntry final {
  std::vector<ResourceFile> files;
  std::vector<StoreIdentity> identities;
  QString kind;
  QJsonObject summary;
};

// Store entries this process wrote or hashed in full, by absolute path, with
// the identity of each file then.
QHash<QString, VerifiedEntry>& verifiedEntries() {
  static QHash<QString, VerifiedEntry> entries;
  return entries;
}

#ifdef _WIN32
// The identity of the regular file at `path`, read without following a link
// at its name and only where the path leads (no folder of it redirected).
bool fileIdentity(const QString& path, StoreIdentity* identity) {
  return StoreFiles::regularIdentity(path, identity);
}

// SHA-256 of the regular file at `path`, read without following a link;
// empty when it cannot be read.
QString fileSha(const QString& path) { return StoreFiles::sha256Of(path); }
#else
bool fileIdentity(const QString& path, StoreIdentity* identity) {
  const QFileInfo info(path);
  const int directory =
      ::open(QFile::encodeName(info.absolutePath()).constData(),
             O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (directory < 0) return false;
  const bool found = identityAt(directory, info.fileName(), identity);
  ::close(directory);
  return found && identity->regular;
}

// SHA-256 of the regular file at `path`, read without following a link;
// empty when it cannot be read.
QString fileSha(const QString& path) {
  const int descriptor = ::open(QFile::encodeName(path).constData(),
                                O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
  if (descriptor < 0) return {};
  QCryptographicHash hash(QCryptographicHash::Sha256);
  std::vector<char> buffer(1 << 20);
  for (;;) {
    const ssize_t read = ::read(descriptor, buffer.data(), buffer.size());
    if (read < 0) {
      ::close(descriptor);
      return {};
    }
    if (read == 0) break;
    hash.addData(buffer.data(), int(read));
  }
  ::close(descriptor);
  return QString::fromLatin1(hash.result().toHex());
}
#endif

bool sameIdentity(const StoreIdentity& a, const StoreIdentity& b) {
  return a.device == b.device && a.inode == b.inode && a.size == b.size &&
         a.modified == b.modified;
}

// ok, changed or missing: the entry against the files it was admitted with.
// `hash` re-reads every file; otherwise a file whose identity is the one this
// process recorded counts as unchanged.
QString entryState(const QString& entry, const std::vector<ResourceFile>& files,
                   bool hash, QString* failedFile) {
  const VerifiedEntry* known = nullptr;
  const auto found           = verifiedEntries().constFind(entry);
  if (found != verifiedEntries().constEnd()) known = &found.value();
  for (size_t index = 0; index < files.size(); ++index) {
    const ResourceFile& file = files[index];
    const QString path       = filePathOf(entry, file);
    StoreIdentity identity;
    if (failedFile) *failedFile = file.path;
    if (!fileIdentity(path, &identity)) return "missing";
    if (identity.size != file.bytes) return "changed";
    const bool recorded = known && index < known->identities.size() &&
                          sameIdentity(known->identities[index], identity);
    if ((hash || !recorded) && fileSha(path) != file.sha256) return "changed";
  }
  if (failedFile) failedFile->clear();
  return "ok";
}

void recordVerified(const QString& entry,
                    const std::vector<ResourceFile>& files, const QString& kind,
                    const QJsonObject& summary) {
  VerifiedEntry verified;
  verified.files   = files;
  verified.kind    = kind;
  verified.summary = summary;
  for (const ResourceFile& file : files) {
    StoreIdentity identity;
    fileIdentity(filePathOf(entry, file), &identity);
    verified.identities.push_back(identity);
  }
  verifiedEntries().insert(entry, verified);
}

// The SHA-256 of a folder entry: of its sorted listing, one line per file
// with its path, size and SHA-256.
QString listingSha(std::vector<ResourceFile>& files) {
  std::sort(files.begin(), files.end(),
            [](const ResourceFile& a, const ResourceFile& b) {
              return a.path < b.path;
            });
  QByteArray listing;
  for (const ResourceFile& file : files)
    listing += file.path.toUtf8() + '\t' + QByteArray::number(file.bytes) +
               '\t' + file.sha256.toLatin1() + '\n';
  return hexSha(listing);
}

// ---------------------------------------------------------------------------
// What this worker holds in the store (BUGS W7CL-66).

struct HoldState final {
  // Admissions alive; the pins go when the last one ends.
  int admissions = 0;
  // Entries admitted and not yet listed by a document, with their pin counts.
  QHash<QString, int> pinned;
  // Whether a pin had to be written to the holds file since the last sweep.
  bool fresh = false;
  // The entries this worker's holds file lists.
  QSet<QString> written;
};

HoldState& holdState() {
  static HoldState state;
  return state;
}

// The entries of the resources every open document of this worker lists, and
// the admissions in flight: what the worker's holds file must list.
QSet<QString> heldEntries(Context& context) {
  QSet<QString> entries;
  for (const QJsonValue& row : context.documents()) {
    const Document& document =
        context.document(row.toObject().value("document_id").toString());
    if (!document.resources) continue;
    for (const Resource& resource : document.resources->resources)
      entries.insert(resource.entry);
  }
  for (auto it = holdState().pinned.constBegin();
       it != holdState().pinned.constEnd(); ++it)
    entries.insert(it.key());
  return entries;
}

WorkerHolds ownHolds(Context& context, const QSet<QString>& entries) {
  WorkerHolds holds;
  holds.instance = jobRegistry(context).instance();
  holds.runtime  = QFileInfo(context.runtimeDirectory).fileName();
  holds.entries  = entries;
  return holds;
}

// Holds `entry` for the running admission before it is published or read, so
// that no sweep, of this worker or another, retires it before a document
// lists it. The holds file is rewritten under the store lock.
//
// Throws:
//   Error: io_error when the lock cannot be taken or the file written.
void pinStoreEntry(Context& context, const QString& entry) {
  // A scene host shares its worker's instance; the worker's holds are its own.
  if (!context.sceneHostDocument.isEmpty()) return;
  HoldState& state = holdState();
  ++state.pinned[entry];
  if (state.written.contains(entry)) return;
  const QString store      = storeDirectory(context);
  const QSet<QString> held = heldEntries(context);
  const StoreLock lock(store);
  if (lock.held() && writeWorkerHolds(store, ownHolds(context, held))) {
    state.written = held;
    state.fresh   = true;
    return;
  }
  if (--state.pinned[entry] == 0) state.pinned.remove(entry);
  throw Error("io_error",
              "The resource store is busy or cannot record what it holds; "
              "try again.",
              {{"reason", "store_busy"}});
}

// ---------------------------------------------------------------------------
// Rows.

QJsonArray resourceUsers(Document& document, const QString& store,
                         const Resource& resource) {
  const QString target = resourceTarget(store, resource);
  QJsonArray users;
  for (const FileUse& use : fileUses(*document.scene))
    if (useValue(use) == target && users.size() < MaxResourcesPerDocument)
      users.append(QJsonObject{{"fx_id", document.idForFx(use.node)},
                               {"parameter", use.parameter}});
  return users;
}

ResourceRegistry& registryOf(Context& context, Document& document) {
  if (!document.resources) {
    document.resources        = std::make_shared<ResourceRegistry>();
    document.resources->store = storeDirectory(context);
  }
  return *document.resources;
}

QJsonObject resourceRow(Document& document, const Resource& resource,
                        const QString& status) {
  const QString store =
      document.resources ? document.resources->store : QString();
  return {{"resource_id", resource.id},
          {"kind", resource.kind},
          {"name", resource.name},
          {"sha256", resource.sha256},
          {"bytes", double(resource.bytes)},
          {"frames", resource.frames},
          {"users", resourceUsers(document, store, resource)},
          {"status", status}};
}

QString resourceStatus(const ResourceRegistry& registry,
                       const Resource& resource, bool verify) {
  if (!verify) return "not_verified";
  return entryState(QDir(registry.store).filePath(resource.entry),
                    resource.files, true, nullptr);
}

}  // namespace

bool automationDocumentHoldsResources(const Document& document) {
  return document.resources && !document.resources->resources.empty();
}

void retireUnheldResources(Context& context) {
  if (!context.sceneHostDocument.isEmpty()) return;
  const QString store = storeDirectory(context);
  if (!QFileInfo(store).isDir()) return;
  try {
    const QSet<QString> held = heldEntries(context);
    StoreSweep sweep;
    sweep.workspace     = context.workspace();
    sweep.store         = store;
    sweep.self          = ownHolds(context, held);
    sweep.beforeRemoval = [&context] {
      return writeFaultFires(context, "resources:retire");
    };
    const StoreSweepResult result = sweepResourceStore(sweep);
    HoldState& state              = holdState();
    state.fresh                   = false;
    if (result.wroteHolds) state.written = held;
    for (const QString& entry : result.retired)
      verifiedEntries().remove(QDir(store).filePath(entry));
    if (!result.incomplete.isEmpty())
      std::cerr << "automation-worker: resource store sweep incomplete: "
                << result.incomplete.toStdString() << '\n';
    // An entry kept by a failed rename is named, so that what holds it open
    // can be found.
    for (const QString& entry : result.kept)
      std::cerr << "automation-worker: resource store entry kept: "
                << entry.toStdString() << '\n';
  } catch (const std::exception& error) {
    std::cerr << "automation-worker: resource store sweep failed: "
              << error.what() << '\n';
  }
}

ResourceAdmission::ResourceAdmission(Context& context) : m_context(context) {
  ++holdState().admissions;
}

ResourceAdmission::~ResourceAdmission() {
  HoldState& state = holdState();
  if (--state.admissions > 0) return;
  state.pinned.clear();
  if (state.fresh) retireUnheldResources(m_context);
}

// ---------------------------------------------------------------------------
// The helper side.

namespace {

[[noreturn]] void helperRejects(const QString& message) {
  throw Error("rejected", message.left(400));
}

[[noreturn]] void helperLimit(const QString& message) {
  throw Error("resource_limit", message.left(400));
}

// The single entry the worker copied under <workspace>/input.
QFileInfo helperInput(Context& context) {
  const QFileInfoList entries =
      QDir(QDir(context.workspace()).filePath("input"))
          .entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot |
                         QDir::Hidden | QDir::System);
  if (entries.size() != 1) helperRejects("The parse copy is incomplete.");
  return entries.first();
}

// A .3dl file's values against its declared output bit depth, which the
// native parser does not check.
void require3dlRange(const QString& path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
    helperRejects("The LUT copy cannot be read.");
  QTextStream stream(&file);
  qint64 maximum = -1;
  int header     = 0;
  while (!stream.atEnd()) {
    const QString line = stream.readLine().trimmed();
    if (line.isEmpty() || line.startsWith('#')) continue;
    const QStringList fields = line.simplified().split(' ');
    if (fields.first() == "Mesh" && fields.size() == 3)
      maximum = (qint64(1) << fields.at(2).toInt()) - 1;
    if (++header <= 3) continue;
    for (const QString& field : fields) {
      const qint64 value = field.toLongLong();
      if (value < 0 || value > maximum)
        helperRejects(
            "A .3dl value lies outside the declared output bit "
            "depth.");
    }
  }
}

QJsonObject lutSummary(const QFileInfo& input) {
  Lut3D lut;
  QString error;
  if (!lut.load(input.filePath(), &error)) helperRejects(error);
  const QString format = input.suffix().toLower();
  if (format == "3dl") require3dlRange(input.filePath());
  const int count = lut.meshSize() * lut.meshSize() * lut.meshSize() * 3;
  for (int index = 0; index < count; ++index)
    if (!std::isfinite(lut.data()[index]))
      helperRejects("The LUT holds a value that is not finite.");
  QJsonArray low, high;
  for (int channel = 0; channel < 3; ++channel) {
    low.append(double(lut.domainMin()[channel]));
    high.append(double(lut.domainMax()[channel]));
  }
  return {{"format", format},
          {"mesh", lut.meshSize()},
          {"domain_min", low},
          {"domain_max", high}};
}

QJsonObject windowJson(const ExrLevelSource::Window& window) {
  return {{"x_min", window.xMin},
          {"y_min", window.yMin},
          {"width", window.width()},
          {"height", window.height()}};
}

QJsonObject exrPartJson(const ExrLevelSource::PartInfo& part) {
  QJsonArray layers, channels;
  for (const std::string& layer : part.layers)
    layers.append(QString::fromStdString(layer));
  for (const ExrLevelSource::ChannelInfo& channel : part.channelInfo)
    channels.append(
        QJsonObject{{"name", QString::fromStdString(channel.name)},
                    {"pixel_type", QString::fromStdString(channel.pixelType)},
                    {"x_sampling", channel.xSampling},
                    {"y_sampling", channel.ySampling}});
  return {{"part", QString::fromStdString(part.stableId)},
          {"name", QString::fromStdString(part.name)},
          {"type", QString::fromStdString(part.type)},
          {"deep", part.deep},
          {"tiled", part.tiled},
          {"supported", part.supported},
          {"base_layer", part.hasBaseLayer},
          {"data_window", windowJson(part.dataWindow)},
          {"display_window", windowJson(part.displayWindow)},
          {"layers", layers},
          {"channels", channels}};
}

QJsonArray exrParts(const QString& path) {
  std::vector<ExrLevelSource::PartInfo> parts;
  try {
    parts = ExrLevelSource::inspect(TFilePath(path.toStdWString()));
  } catch (const std::exception& error) {
    helperRejects(QString::fromUtf8(error.what()));
  }
  if (parts.empty() || parts.size() > 64)
    helperLimit("An EXR frame holds no part or more than 64.");
  QJsonArray result;
  for (const ExrLevelSource::PartInfo& part : parts) {
    if (part.channelInfo.size() > 256 || part.layers.size() > 256)
      helperLimit("An EXR part holds more than 256 channels or layers.");
    if (part.dataWindow.width() > MaxExrWindowSide ||
        part.dataWindow.height() > MaxExrWindowSide ||
        part.displayWindow.width() > MaxExrWindowSide ||
        part.displayWindow.height() > MaxExrWindowSide)
      helperLimit("An EXR window exceeds 8192 pixels a side.");
    result.append(exrPartJson(part));
  }
  return result;
}

// The layout of a part, which every frame of a sequence must repeat.
QJsonArray exrLayout(const QJsonArray& parts) {
  QJsonArray layout;
  for (const QJsonValue& value : parts) {
    QJsonObject part = value.toObject();
    part.remove("data_window");
    layout.append(part);
  }
  return layout;
}

QJsonObject exrSummary(const QFileInfo& input) {
  QStringList frames;
  if (input.isDir()) {
    for (const QFileInfo& frame :
         QDir(input.filePath()).entryInfoList(QDir::Files, QDir::Name))
      frames.append(frame.filePath());
  } else {
    frames.append(input.filePath());
  }
  if (frames.isEmpty() || frames.size() > MaxExrFrames)
    helperLimit("An EXR sequence holds 1 to 240 frames.");
  const QJsonArray parts  = exrParts(frames.first());
  const QJsonArray layout = exrLayout(parts);
  for (int index = 1; index < frames.size(); ++index)
    if (exrLayout(exrParts(frames.at(index))) != layout)
      helperRejects(
          "Every frame of an EXR sequence must have the same parts "
          "and channels.");
  bool flat = false;
  for (const QJsonValue& part : parts)
    flat = flat || (part.toObject().value("supported").toBool() &&
                    !part.toObject().value("deep").toBool());
  if (!flat)
    helperRejects(
        "The EXR holds no flat (scanline or tiled) part; deep "
        "parts are not admitted.");
  return {{"frames", frames.size()}, {"parts", parts}};
}

QJsonObject imageSummary(const QFileInfo& input) {
  if (input.suffix().compare("exr", Qt::CaseInsensitive) == 0) {
    const QJsonArray parts = exrParts(input.filePath());
    const QJsonObject window =
        parts.first().toObject().value("display_window").toObject();
    const qint64 pixels =
        qint64(window.value("width").toInt()) * window.value("height").toInt();
    if (pixels > MaxImagePixels)
      helperLimit("The reference image exceeds 16 megapixels.");
    return {{"format", "exr"},
            {"width", window.value("width")},
            {"height", window.value("height")}};
  }
  QImageReader reader(input.filePath());
  reader.setAutoTransform(true);
  const QSize size = reader.size();
  if (!size.isValid()) helperRejects("The image cannot be decoded.");
  if (qint64(size.width()) * size.height() > MaxImagePixels)
    helperLimit("The reference image exceeds 16 megapixels.");
  const QImage image = reader.read();
  if (image.isNull()) helperRejects(reader.errorString());
  return {{"format", QString::fromLatin1(reader.format()).toLower()},
          {"width", image.width()},
          {"height", image.height()}};
}

// Whether a path the manifest resolves lies inside the package folder.
bool inside(const QString& path, const QString& folder) {
  return QDir::cleanPath(path).startsWith(QDir::cleanPath(folder) + '/');
}

QString frameStatus(const QString& path, const ParticleCache::Mapping& mapping,
                    bool* velocity) {
  if (!QFileInfo(path).isFile()) return "missing";
  QString error;
  const ParticleCache::SnapshotPtr frame =
      ParticleCache::loadFrame(path, mapping, error);
  if (!frame) return "corrupt";
  if (!frame->hasStableIds) return "missing_attribute";
  QSet<qint64> ids;
  for (const ParticleCache::Particle& particle : frame->particles)
    if (particle.id < INT32_MIN || particle.id > INT32_MAX ||
        ids.contains(particle.id))
      return "corrupt";
    else
      ids.insert(particle.id);
  *velocity = *velocity || frame->hasVelocity;
  return "ok";
}

QJsonObject particleCacheSummary(const QFileInfo& input) {
  if (!input.isDir()) helperRejects("A particle cache is a package folder.");
  ParticleCache::Sequence sequence;
  QString error;
  if (!ParticleCache::openSequence(input.filePath(), sequence, error))
    helperRejects(error);
  if (sequence.frames.empty() ||
      int(sequence.frames.size()) > MaxParticleCacheFrames)
    helperLimit("A particle cache holds 1 to 1000 frames.");
  for (const QString& file : ParticleCache::sequenceFiles(sequence))
    if (!inside(file, input.filePath()))
      helperRejects("The particle cache names a file outside its package.");
  QJsonArray frames;
  bool velocity = false;
  for (const auto& frame : sequence.frames) {
    const QString status =
        frameStatus(frame.second, sequence.mapping, &velocity);
    if (status == "missing" || status == "corrupt")
      helperRejects(QString("Particle cache frame %1 is %2.")
                        .arg(frame.first)
                        .arg(status));
    frames.append(QJsonObject{{"frame", frame.first}, {"status", status}});
  }
  bool appearance = !sequence.frameMetadata.empty();
  QJsonObject summary{{"first_frame", sequence.metadata.firstFrame},
                      {"last_frame", sequence.metadata.lastFrame},
                      {"fps", sequence.metadata.framesPerSecond},
                      {"frames", frames},
                      {"motion", velocity},
                      {"baked_appearance", appearance},
                      {"artwork", int(sequence.metadata.artworkPaths.size())}};
  // A bake records the node it came from: the digest of its parameters and
  // texture column, and its native fx id (particles.bake.submit).
  const QJsonObject extra = sequence.metadata.extra;
  if (extra.value("sourceDigest").isString())
    summary.insert("source",
                   QJsonObject{{"digest", extra.value("sourceDigest")},
                               {"fx_id", extra.value("sourceFxId")}});
  // The area a bake captured: "camera" or "custom" with its bounds in camera
  // pixels, or the editor's own framing word.
  if (extra.value("captureFraming").isString()) {
    QJsonObject capture{{"framing", extra.value("captureFraming")}};
    if (extra.value("captureBounds").isObject())
      capture.insert("bounds", extra.value("captureBounds"));
    summary.insert("capture", capture);
  }
  return summary;
}

}  // namespace

QJsonObject resourceHelperSummary(Context& context, const QString& kind) {
  return resourceSummaryOf(helperInput(context), kind);
}

QJsonObject resourceSummaryOf(const QFileInfo& input, const QString& kind) {
  if (kind == "lut") return lutSummary(input);
  if (kind == "exr") return exrSummary(input);
  if (kind == "image") return imageSummary(input);
  if (kind == "particle_cache") return particleCacheSummary(input);
  helperRejects("Unknown resource parse kind.");
}

// ---------------------------------------------------------------------------
// resource.import

namespace {

[[noreturn]] void limit(const QString& message, const QJsonObject& details) {
  throw Error("resource_limit", message, details);
}

const QHash<QString, QStringList>& kindSuffixes() {
  static const QHash<QString, QStringList> suffixes{
      {"lut", {"cube", "3dl"}},
      {"exr_sequence", {"exr"}},
      {"reference_image", {"png", "jpg", "jpeg", "tif", "tiff", "exr"}}};
  return suffixes;
}

void requireSuffix(const QString& kind, const QString& suffix) {
  if (!kindSuffixes().value(kind).contains(suffix))
    throw Error(
        "unsupported_format", "The file's suffix is not one the kind admits.",
        {{"kind", kind},
         {"suffixes", QJsonArray::fromStringList(kindSuffixes().value(kind))}});
}

qint64 singleFileBound(const QString& kind) {
  if (kind == "lut") return MaxLutBytes;
  if (kind == "reference_image") return MaxImageBytes;
  return MaxExrFrameBytes;
}

// The `#` run of an EXR sequence pattern: its start and width, or -1.
int patternRun(const QString& name, int* width) {
  const int first = name.indexOf('#');
  if (first < 0) return -1;
  int last = first;
  while (last < name.size() && name[last] == '#') ++last;
  if (name.indexOf('#', last) >= 0)
    throw Error("invalid_params", "An EXR pattern holds one run of '#'.",
                {{"field", "path"}});
  *width = last - first;
  return first;
}

QString frameName(const QString& name, int first, int width, int frame) {
  QString result = name;
  return result.replace(first, width,
                        QString::number(frame).rightJustified(width, '0'));
}

#ifdef _WIN32

// One source file of an import, opened, with where its copy goes.
struct SourceFile final {
  StoreFiles::Handle handle;
  QString path;  // inside the entry; empty for a single-file entry
  qint64 bytes = 0;
};

struct ImportSource final {
  std::vector<SourceFile> files;
  QString suffix;   // of a single-file entry, lower case
  QString pattern;  // of an EXR sequence entry
  int firstFrame = 0;
  int lastFrame  = 0;
  bool folder    = false;
};

[[noreturn]] void deniedName(const QString& reason, const QString& message) {
  throw Error("path_denied", message, {{"reason", reason}});
}

// The root of `roots` that holds `path`, or empty.
QString rootHolding(const QString& path, const QStringList& roots) {
  for (const QString& root : roots) {
    const QString clean = QDir::cleanPath(root);
    if (path == clean || path.startsWith(clean + '/')) return clean;
  }
  return {};
}

// A folder on the way to a named entry, opened without following a reparse
// point and proven to lie at `path`.
StoreFiles::Handle walkFolder(const QString& path) {
  StoreFiles::Found found = StoreFiles::Found::Failed;
  StoreFiles::Handle folder =
      StoreFiles::openEntry(path, StoreFiles::Want::Folder, &found);
  if (found == StoreFiles::Found::Missing)
    throw Error("not_found", "The named path does not exist.");
  if (found == StoreFiles::Found::Link)
    deniedName("link", "A component of the path is a symbolic link.");
  if (found == StoreFiles::Found::WrongKind)
    throw Error("not_found", "A component of the path is not a directory.");
  if (found == StoreFiles::Found::Denied)
    throw Error("io_error", "A folder of the path cannot be read.");
  if (!folder.valid() ||
      !StoreFiles::sameLocation(StoreFiles::locationOf(folder.get()), path))
    deniedName("changed",
               "A component of the path changed while it was opened.");
  return folder;
}

// The named entry at the end of the walk, of the kind asked for, checked as
// walkFolder checks a folder.
StoreFiles::Handle openWalkedName(const QString& path, bool directory,
                                  StoreIdentity* identity) {
  StoreFiles::Found found = StoreFiles::Found::Failed;
  StoreIdentity opened;
  StoreFiles::Handle entry = StoreFiles::openEntry(
      path, directory ? StoreFiles::Want::Folder : StoreFiles::Want::File,
      &found, &opened);
  if (found == StoreFiles::Found::Missing)
    throw Error("not_found", "The named path does not exist.");
  if (found == StoreFiles::Found::Link)
    deniedName("link", "The named path is a symbolic link.");
  if (found == StoreFiles::Found::WrongKind)
    throw Error("invalid_asset",
                directory ? "The named path is not a directory."
                          : "The named path is not a regular file.",
                {{"reason", directory ? "not_directory" : "not_regular"}});
  if (found == StoreFiles::Found::Denied)
    throw Error("io_error", "The named path cannot be read.");
  if (!entry.valid() ||
      !StoreFiles::sameLocation(StoreFiles::locationOf(entry.get()), path))
    deniedName("changed", "The named path changed while it was opened.");
  if (identity) *identity = opened;
  return entry;
}

// An entry a caller named for a content-addressed import (contract
// w8-resources, section 2), opened so that no alias, ".." or link can redirect it, as
// openUnaliasedEntry opens it on the other platforms. `given` must be
// absolute and spelled as `approved` (Context::resolvePath's answer), with
// either separator; below the root of `roots` that holds it every folder is
// opened and held in turn (a held folder pins every folder above it), none
// may be a reparse point, and each, the entry too, must lie where its path
// says. Throws as openUnaliasedEntry.
StoreFiles::Handle openUnaliasedHandle(const QString& given,
                                       const QString& approved,
                                       const QStringList& roots, bool directory,
                                       StoreIdentity* identity) {
  // A backslash is Windows' own separator, not an alias.
  const QString spelled = QDir::fromNativeSeparators(given);
  for (const QString& part : spelled.split('/'))
    if (part == "..")
      deniedName("parent_reference",
                 "Name the file without a parent (..) component.");
  const QString root = rootHolding(approved, roots);
  if (root.isEmpty() || root == approved)
    throw Error("path_denied", "The path is outside the allowed roots.");
  const QStringList parts =
      approved.mid(root.size() + 1).split('/', Qt::SkipEmptyParts);
  if (parts.isEmpty())
    throw Error("path_denied", "The path is outside the allowed roots.");
  std::vector<StoreFiles::Handle> held;
  held.push_back(StoreFiles::pinFolder(root));
  if (!held.back().valid())
    throw Error("path_denied",
                "A component of the path changed after it was approved.",
                {{"step", "open_root"},
                 {"check", "location"},
                 {"path", root.left(1024)}});
  QString current = root;
  for (int index = 0; index + 1 < parts.size(); ++index) {
    current += '/' + parts.at(index);
    held.push_back(walkFolder(current));
  }
#ifdef BUILD_UI_PORT_TESTS
  firePathSwap("pinned", approved);
#endif
  StoreFiles::Handle entry =
      openWalkedName(current + '/' + parts.last(), directory, identity);
  if (!QDir::isAbsolutePath(spelled) || spelled.contains('$') ||
      spelled != approved)
    deniedName("alias",
               "Name the file by its absolute path as it is stored, with no "
               "alias, '.', repeated separator, link or case variant.");
  return entry;
}

void openSingleFile(const QString& given, const QString& approved,
                    const QStringList& roots, const QString& kind,
                    ImportSource& source) {
  source.suffix = QFileInfo(approved).suffix().toLower();
  requireSuffix(kind, source.suffix);
  StoreIdentity identity;
  StoreFiles::Handle file =
      openUnaliasedHandle(given, approved, roots, false, &identity);
  const qint64 bytes = identity.size;
  if (bytes < 0 || bytes > singleFileBound(kind))
    limit("The file exceeds its kind's size bound.",
          {{"limit", double(singleFileBound(kind))}, {"value", double(bytes)}});
  source.files.push_back({std::move(file), QString(), bytes});
}

// A file of a held folder (an EXR frame, a particle cache file), opened
// without following a link at its name; the held folder pins the path to it.
StoreFiles::Handle openFrame(const QString& folder, const QString& name,
                             qint64* bytes) {
  StoreFiles::Found found = StoreFiles::Found::Failed;
  StoreIdentity identity;
  StoreFiles::Handle file = StoreFiles::openEntry(
      folder + '/' + name, StoreFiles::Want::File, &found, &identity);
  if (found == StoreFiles::Found::Missing)
    throw Error("not_found", "A frame of the EXR sequence is missing.",
                {{"file", name}});
  if (found == StoreFiles::Found::Link)
    throw Error("path_denied", "A frame of the sequence is a symbolic link.",
                {{"reason", "link"}, {"file", name}});
  if (!file.valid())
    throw Error("invalid_asset",
                "A frame of the sequence is not a regular "
                "file.",
                {{"reason", "not_regular"}, {"file", name}});
  *bytes = identity.size;
  return file;
}

void openExrSequence(const QString& given, const QString& approved,
                     const QStringList& roots, const QJsonObject& params,
                     ImportSource& source) {
  const QString name = QFileInfo(approved).fileName();
  int width          = 0;
  const int first    = patternRun(name, &width);
  source.suffix      = QFileInfo(approved).suffix().toLower();
  requireSuffix("exr_sequence", source.suffix);
  if (!params.contains("first_frame") || !params.contains("last_frame"))
    throw Error("invalid_params",
                "An EXR pattern needs first_frame and last_frame.",
                {{"field", "first_frame"}});
  source.firstFrame  = params.value("first_frame").toInt();
  source.lastFrame   = params.value("last_frame").toInt();
  const qint64 count = qint64(source.lastFrame) - source.firstFrame + 1;
  if (count < 1)
    throw Error("invalid_params", "last_frame must not precede first_frame.",
                {{"field", "last_frame"}});
  if (count > MaxExrFrames)
    limit("An EXR sequence holds at most 240 frames.",
          {{"limit", MaxExrFrames}, {"value", double(count)}});
  const QString folder               = QFileInfo(approved).path();
  const StoreFiles::Handle directory = openUnaliasedHandle(
      QFileInfo(given).path(), folder, roots, true, nullptr);
  source.folder  = true;
  source.pattern = "frame." + QString(width, '#') + ".exr";
  const int at   = QString("frame.").size();
  qint64 total   = 0;
  for (int frame = source.firstFrame; frame <= source.lastFrame; ++frame) {
    qint64 bytes = 0;
    StoreFiles::Handle file =
        openFrame(folder, frameName(name, first, width, frame), &bytes);
    source.files.push_back(
        {std::move(file), frameName(source.pattern, at, width, frame), bytes});
    total += bytes;
    if (bytes > MaxExrFrameBytes || total > MaxSequenceBytes)
      limit("The EXR sequence exceeds 256 MiB a frame or 2 GiB in all.",
            {{"limit", double(MaxSequenceBytes)}, {"value", double(total)}});
  }
}

// The regular files of a particle cache package: cache.otpc at the top, and
// the files of its frames and artwork folders (the native bake writes both,
// stdfx/particlebakeio.cpp). Anything else is refused. `folder` is held by the
// caller.
void collectCacheFolder(const QString& folder, const QString& prefix, int depth,
                        ImportSource& source, qint64* total) {
  QVector<EntryInfo> entries;
  if (listApprovedDirectory(folder, entries) != ListResult::Listed)
    throw Error("io_error", "Cannot list the particle cache.");
  std::sort(entries.begin(), entries.end(),
            [](const EntryInfo& a, const EntryInfo& b) {
              return a.fileName() < b.fileName();
            });
  for (const EntryInfo& item : entries) {
    const QString name = item.fileName();
    const QString path = prefix.isEmpty() ? name : prefix + '/' + name;
    if (item.isSymLink())
      throw Error("path_denied", "The particle cache holds a symbolic link.",
                  {{"reason", "link"}, {"file", path}});
    const bool inner = depth == 0 && (name == "frames" || name == "artwork");
    if (item.isDir() && inner) {
      const QString child           = folder + '/' + name;
      const StoreFiles::Handle held = StoreFiles::pinFolder(child);
      if (!held.valid())
        throw Error("io_error", "Cannot open the particle cache folder.");
      collectCacheFolder(child, path, 1, source, total);
      continue;
    }
    if (!item.isFile() || (depth == 0 && name != "cache.otpc"))
      throw Error("invalid_asset",
                  "A particle cache package holds cache.otpc and its frames "
                  "and artwork folders only.",
                  {{"reason", "unexpected_entry"}, {"file", path}});
    qint64 bytes            = 0;
    StoreFiles::Handle file = openFrame(folder, name, &bytes);
    source.files.push_back({std::move(file), path, bytes});
    *total += bytes;
    if (int(source.files.size()) > MaxParticleCacheFiles ||
        *total > MaxSequenceBytes)
      limit("The particle cache exceeds 2048 files or 2 GiB.",
            {{"limit", double(MaxSequenceBytes)}, {"value", double(*total)}});
  }
}

void openCacheFolder(const QString& given, const QString& approved,
                     const QStringList& roots, ImportSource& source) {
  const StoreFiles::Handle directory =
      openUnaliasedHandle(given, approved, roots, true, nullptr);
  source.folder = true;
  qint64 total  = 0;
  collectCacheFolder(approved, QString(), 0, source, &total);
  const bool manifest = std::any_of(
      source.files.begin(), source.files.end(),
      [](const SourceFile& file) { return file.path == "cache.otpc"; });
  if (!manifest)
    throw Error("invalid_asset", "The particle cache has no cache.otpc.",
                {{"reason", "no_manifest"}});
}

#else

class Descriptor final {
public:
  explicit Descriptor(int fd = -1) : m_fd(fd) {}
  ~Descriptor() {
    if (m_fd >= 0) ::close(m_fd);
  }
  Descriptor(const Descriptor&)            = delete;
  Descriptor& operator=(const Descriptor&) = delete;
  int get() const { return m_fd; }
  int release() {
    const int fd = m_fd;
    m_fd         = -1;
    return fd;
  }

private:
  int m_fd;
};

// One source file of an import, opened, with where its copy goes.
struct SourceFile final {
  int descriptor = -1;
  QString path;  // inside the entry; empty for a single-file entry
  qint64 bytes = 0;
};

struct ImportSource final {
  std::vector<SourceFile> files;
  QString suffix;   // of a single-file entry, lower case
  QString pattern;  // of an EXR sequence entry
  int firstFrame = 0;
  int lastFrame  = 0;
  bool folder    = false;
  ~ImportSource() {
    for (const SourceFile& file : files)
      if (file.descriptor >= 0) ::close(file.descriptor);
  }
};

qint64 descriptorSize(int descriptor) {
  FileIdentity identity;
  return identityOf(descriptor, &identity) ? identity.size : -1;
}

void openSingleFile(const QString& given, const QString& approved,
                    const QStringList& roots, const QString& kind,
                    ImportSource& source) {
  source.suffix = QFileInfo(approved).suffix().toLower();
  requireSuffix(kind, source.suffix);
  Descriptor file(openUnaliasedEntry(given, approved, roots, false, nullptr));
  const qint64 bytes = descriptorSize(file.get());
  if (bytes < 0 || bytes > singleFileBound(kind))
    limit("The file exceeds its kind's size bound.",
          {{"limit", double(singleFileBound(kind))}, {"value", double(bytes)}});
  source.files.push_back({file.release(), QString(), bytes});
}

int openFrame(int directory, const QString& name) {
  struct stat status{};
  const QByteArray encoded = QFile::encodeName(name);
  if (::fstatat(directory, encoded.constData(), &status, AT_SYMLINK_NOFOLLOW) !=
      0)
    throw Error("not_found", "A frame of the EXR sequence is missing.",
                {{"file", name}});
  if (S_ISLNK(status.st_mode))
    throw Error("path_denied", "A frame of the sequence is a symbolic link.",
                {{"reason", "link"}, {"file", name}});
  const int fd = ::openat(directory, encoded.constData(),
                          O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
  struct stat opened{};
  if (fd < 0 || ::fstat(fd, &opened) != 0 || !S_ISREG(opened.st_mode) ||
      opened.st_ino != status.st_ino || opened.st_dev != status.st_dev) {
    if (fd >= 0) ::close(fd);
    throw Error("invalid_asset",
                "A frame of the sequence is not a regular "
                "file.",
                {{"reason", "not_regular"}, {"file", name}});
  }
  return fd;
}

void openExrSequence(const QString& given, const QString& approved,
                     const QStringList& roots, const QJsonObject& params,
                     ImportSource& source) {
  const QString name = QFileInfo(approved).fileName();
  int width          = 0;
  const int first    = patternRun(name, &width);
  source.suffix      = QFileInfo(approved).suffix().toLower();
  requireSuffix("exr_sequence", source.suffix);
  if (!params.contains("first_frame") || !params.contains("last_frame"))
    throw Error("invalid_params",
                "An EXR pattern needs first_frame and last_frame.",
                {{"field", "first_frame"}});
  source.firstFrame  = params.value("first_frame").toInt();
  source.lastFrame   = params.value("last_frame").toInt();
  const qint64 count = qint64(source.lastFrame) - source.firstFrame + 1;
  if (count < 1)
    throw Error("invalid_params", "last_frame must not precede first_frame.",
                {{"field", "last_frame"}});
  if (count > MaxExrFrames)
    limit("An EXR sequence holds at most 240 frames.",
          {{"limit", MaxExrFrames}, {"value", double(count)}});
  Descriptor directory(openUnaliasedEntry(QFileInfo(given).path(),
                                          QFileInfo(approved).path(), roots,
                                          true, nullptr));
  source.folder  = true;
  source.pattern = "frame." + QString(width, '#') + ".exr";
  const int at   = QString("frame.").size();
  qint64 total   = 0;
  for (int frame = source.firstFrame; frame <= source.lastFrame; ++frame) {
    const int fd =
        openFrame(directory.get(), frameName(name, first, width, frame));
    const qint64 bytes = descriptorSize(fd);
    source.files.push_back(
        {fd, frameName(source.pattern, at, width, frame), bytes});
    total += bytes;
    if (bytes > MaxExrFrameBytes || total > MaxSequenceBytes)
      limit("The EXR sequence exceeds 256 MiB a frame or 2 GiB in all.",
            {{"limit", double(MaxSequenceBytes)}, {"value", double(total)}});
  }
}

// The regular files of a particle cache package: cache.otpc at the top, and
// the files of its frames and artwork folders (the native bake writes both,
// stdfx/particlebakeio.cpp). Anything else is refused.
void collectCacheFolder(int directory, const QString& prefix, int depth,
                        ImportSource& source, qint64* total) {
  const int listing = ::dup(directory);
  DIR* stream       = listing < 0 ? nullptr : fdopendir(listing);
  if (!stream) throw Error("io_error", "Cannot list the particle cache.");
  std::vector<QString> names;
  while (const dirent* item = readdir(stream)) {
    const QString name = QFile::decodeName(item->d_name);
    if (name != "." && name != "..") names.push_back(name);
  }
  closedir(stream);
  std::sort(names.begin(), names.end());
  for (const QString& name : names) {
    const QString path = prefix.isEmpty() ? name : prefix + '/' + name;
    struct stat status{};
    if (::fstatat(directory, QFile::encodeName(name).constData(), &status,
                  AT_SYMLINK_NOFOLLOW) != 0)
      throw Error("io_error", "Cannot read the particle cache.");
    if (S_ISLNK(status.st_mode))
      throw Error("path_denied", "The particle cache holds a symbolic link.",
                  {{"reason", "link"}, {"file", path}});
    const bool folder = depth == 0 && (name == "frames" || name == "artwork");
    if (S_ISDIR(status.st_mode) && folder) {
      Descriptor inner(
          ::openat(directory, QFile::encodeName(name).constData(),
                   O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
      if (inner.get() < 0)
        throw Error("io_error", "Cannot open the particle cache folder.");
      collectCacheFolder(inner.get(), path, 1, source, total);
      continue;
    }
    if (!S_ISREG(status.st_mode) || (depth == 0 && name != "cache.otpc"))
      throw Error("invalid_asset",
                  "A particle cache package holds cache.otpc and its frames "
                  "and artwork folders only.",
                  {{"reason", "unexpected_entry"}, {"file", path}});
    const int fd       = openFrame(directory, name);
    const qint64 bytes = descriptorSize(fd);
    source.files.push_back({fd, path, bytes});
    *total += bytes;
    if (int(source.files.size()) > MaxParticleCacheFiles ||
        *total > MaxSequenceBytes)
      limit("The particle cache exceeds 2048 files or 2 GiB.",
            {{"limit", double(MaxSequenceBytes)}, {"value", double(*total)}});
  }
}

void openCacheFolder(const QString& given, const QString& approved,
                     const QStringList& roots, ImportSource& source) {
  Descriptor directory(
      openUnaliasedEntry(given, approved, roots, true, nullptr));
  source.folder = true;
  qint64 total  = 0;
  collectCacheFolder(directory.get(), QString(), 0, source, &total);
  const bool manifest = std::any_of(
      source.files.begin(), source.files.end(),
      [](const SourceFile& file) { return file.path == "cache.otpc"; });
  if (!manifest)
    throw Error("invalid_asset", "The particle cache has no cache.otpc.",
                {{"reason", "no_manifest"}});
}

// Copies a source file into `target`, created exclusively under the pinned
// staging folder, hashing it as it reads; the copy is read-only.
QString copyHashed(int source, int folder, const QString& target) {
  Descriptor out(createExclusive(folder, target));
  if (out.get() < 0 || ::lseek(source, 0, SEEK_SET) != 0)
    throw Error("io_error", "Cannot write the resource store copy.");
  QCryptographicHash hash(QCryptographicHash::Sha256);
  std::vector<char> buffer(1 << 20);
  for (;;) {
    const ssize_t read = ::read(source, buffer.data(), buffer.size());
    if (read < 0) throw Error("io_error", "Cannot read the resource source.");
    if (read == 0) break;
    hash.addData(buffer.data(), int(read));
    for (ssize_t done = 0; done < read;) {
      const ssize_t wrote =
          ::write(out.get(), buffer.data() + done, read - done);
      if (wrote <= 0)
        throw Error("io_error", "Cannot write the resource store copy.");
      done += wrote;
    }
  }
  if (::fchmod(out.get(), 0444) != 0 || !fullSync(out.get()))
    throw Error("io_error", "Cannot finish the resource store copy.");
  return QString::fromLatin1(hash.result().toHex());
}

int makeFolders(int root, const QString& path) {
  int current = ::dup(root);
  for (const QString& part : path.split('/', Qt::SkipEmptyParts)) {
    int next = ::openat(current, QFile::encodeName(part).constData(),
                        O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (next < 0) next = makeDirectoryAt(current, part);
    ::close(current);
    if (next < 0) return -1;
    current = next;
  }
  return current;
}

#endif

// The staged copy of an import: a folder in the store holding `data` (a
// file, or a folder of files) and the files it holds with their hashes.
struct Staged final {
  QString folder;
  std::vector<ResourceFile> files;
  QString sha256;
  qint64 bytes = 0;
};

#ifdef _WIN32

Staged stageSource(const Context& context, const QString& store,
                   const ImportSource& source) {
  if (!QDir().mkpath(store))
    throw Error("io_error", "Cannot create the resource store.");
  Staged staged;
  staged.folder = QDir(store).filePath(
      storeStagingName(QFileInfo(context.runtimeDirectory).fileName()));
  if (!QDir().mkdir(staged.folder) ||
      !StoreFiles::pinFolder(staged.folder).valid())
    throw Error("io_error", "Cannot create the resource staging folder.");
  for (const SourceFile& file : source.files) {
    const QString target =
        source.folder ? "data/" + file.path : QString("data");
    const QFileInfo place(target);
    const QString parent = StoreFiles::makeFolders(staged.folder, place.path());
    if (parent.isEmpty())
      throw Error("io_error", "Cannot create the resource staging folder.");
    // A store copy is read-only, as on the other platforms.
    const QString sha = StoreFiles::copyHashed(
        file.handle.get(), QDir(parent).filePath(place.fileName()), true);
    staged.files.push_back({file.path, file.bytes, sha});
    staged.bytes += file.bytes;
  }
  staged.sha256 =
      source.folder ? listingSha(staged.files) : staged.files.front().sha256;
  return staged;
}

// Moves the staged copy to its content address; an entry already there
// that is intact is kept and the staged copy dropped. The caller pinned the
// entry first, so no sweep retires it meanwhile. Whatever else has the name,
// a damaged copy or a link, is removed without being followed.
void publishEntry(const Staged& staged, const QString& entry) {
  const QString data = QDir(staged.folder).filePath("data");
  if (StoreFiles::nameTaken(entry)) {
    if (entryState(entry, staged.files, true, nullptr) == "ok") return;
    StoreFiles::removeName(entry);
  }
  if (publishApproved(data, entry) != PublishResult::Published)
    throw Error("io_error", "Cannot publish the resource store entry.");
}

#else

Staged stageSource(const Context& context, const QString& store,
                   const ImportSource& source) {
  if (!QDir().mkpath(store))
    throw Error("io_error", "Cannot create the resource store.");
  Staged staged;
  staged.folder = QDir(store).filePath(
      storeStagingName(QFileInfo(context.runtimeDirectory).fileName()));
  if (!QDir().mkdir(staged.folder))
    throw Error("io_error", "Cannot create the resource staging folder.");
  Descriptor folder(::open(QFile::encodeName(staged.folder).constData(),
                           O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
  for (const SourceFile& file : source.files) {
    const QString target =
        source.folder ? "data/" + file.path : QString("data");
    const QFileInfo place(target);
    Descriptor parent(makeFolders(folder.get(), place.path()));
    if (parent.get() < 0)
      throw Error("io_error", "Cannot create the resource staging folder.");
    const QString sha =
        copyHashed(file.descriptor, parent.get(), place.fileName());
    staged.files.push_back({file.path, file.bytes, sha});
    staged.bytes += file.bytes;
  }
  staged.sha256 =
      source.folder ? listingSha(staged.files) : staged.files.front().sha256;
  return staged;
}

// Moves the staged copy to its content address; an entry already there
// that is intact is kept and the staged copy dropped. The caller pinned the
// entry first, so no sweep retires it meanwhile.
void publishEntry(const Staged& staged, const QString& entry) {
  const QString data = QDir(staged.folder).filePath("data");
  if (QFileInfo::exists(entry) || QFileInfo(entry).isSymLink()) {
    if (entryState(entry, staged.files, true, nullptr) == "ok") return;
    removeApprovedTree(entry);
    QFile::remove(entry);
  }
  if (publishApproved(data, entry) != PublishResult::Published)
    throw Error("io_error", "Cannot publish the resource store entry.");
}

#endif

QString entryName(const QString& sha, const ImportSource& source) {
  return source.folder ? sha : sha + '.' + source.suffix;
}

QJsonObject sourceLocation(Context& context, const QString& resolved) {
  const auto inside = [&resolved](const QString& root) {
    const QString relative = QDir(root).relativeFilePath(resolved);
    return relative.startsWith("..") || QDir::isAbsolutePath(relative)
               ? QString()
               : relative;
  };
  const QString workspace = inside(context.workspace());
  if (!workspace.isEmpty())
    return {{"source_root", "workspace"}, {"source_path", workspace}};
  for (const QString& root : context.inputRoots()) {
    const QString relative = inside(root);
    if (!relative.isEmpty())
      return {{"source_root", "input_root"}, {"source_path", relative}};
  }
  return {{"source_root", "input_root"},
          {"source_path", QFileInfo(resolved).fileName()}};
}

QString kindParam(const QJsonObject& params) {
  const QString kind = requiredString(params, "kind");
  if (!resourceKinds().contains(kind))
    throw Error("invalid_params",
                "kind is lut, exr_sequence, particle_cache or "
                "reference_image.",
                {{"field", "kind"}});
  return kind;
}

// The given path, refused before it is resolved when it is relative or
// climbs with "..": a resource is named by its absolute stored path.
// The given path before it is resolved: ".." and backslashes are invalid as
// at every file boundary, and a link anywhere in an absolute path is named as
// such; openUnaliasedEntry checks the entry it opens again.
void requireNamedPath(const QString& given) {
  for (const QString& part : QString(given).replace('\\', '/').split('/'))
    if (part == "..")
      throw Error("invalid_path", "Parent traversal is not allowed.");
  if (!QDir::isAbsolutePath(given)) return;
#ifdef _WIN32
  // The drive (C:) or share (//server/share) the path starts with is no name
  // of it; below that no name may be a reparse point (a symbolic link, a
  // junction), which Windows' canonical path would otherwise resolve.
  const QString path      = QDir::fromNativeSeparators(given);
  const QStringList parts = path.split('/', Qt::SkipEmptyParts);
  const bool share        = path.startsWith("//");
  QString prefix =
      share ? "//" + parts.value(0) + '/' + parts.value(1) : parts.value(0);
  for (int index = share ? 2 : 1; index < parts.size(); ++index) {
    prefix += '/' + parts.at(index);
    if (StoreFiles::isLinkName(prefix))
      throw Error("path_denied", "A component of the path is a symbolic link.",
                  {{"reason", "link"}});
  }
#else
  QString prefix;
  for (const QString& part : given.split('/', Qt::SkipEmptyParts)) {
    prefix += '/' + part;
    if (QFileInfo(prefix).isSymLink())
      throw Error("path_denied", "A component of the path is a symbolic link.",
                  {{"reason", "link"}});
  }
#endif
}

void requireCapacity(const ResourceRegistry& registry, qint64 bytes) {
  qint64 total = bytes;
  for (const Resource& resource : registry.resources) total += resource.bytes;
  if (int(registry.resources.size()) >= MaxResourcesPerDocument)
    limit("A document holds at most 64 resources.",
          {{"limit", MaxResourcesPerDocument}});
  if (total > MaxResourceStoreBytes)
    limit("A document's resources hold at most 4 GiB.",
          {{"limit", double(MaxResourceStoreBytes)}, {"value", double(total)}});
}

// The existing row for the same bytes and kind, or a refusal of a name or
// content clash; null when the import is new.
const Resource* existingResource(const ResourceRegistry& registry,
                                 const QString& kind, const QString& sha,
                                 const QString& name) {
  for (const Resource& resource : registry.resources) {
    const bool same = resource.kind == kind && resource.sha256 == sha;
    if (same && resource.name == name) return &resource;
    if (same || resource.name == name)
      throw Error("name_conflict",
                  same ? "The document already holds these bytes under "
                         "another name."
                       : "Resource names are unique per document.",
                  {{"resource_id", resource.id}, {"name", resource.name}});
  }
  return nullptr;
}

// The parts of an import that do not depend on the platform.
struct ImportRequest final {
  QString kind;
  QString name;
  QString given;
  QString resolved;
};

void openSource(Context& context, const ImportRequest& request,
                const QJsonObject& params, ImportSource& source) {
  QStringList roots{context.workspace()};
  roots.append(context.inputRoots());
  const bool pattern = QFileInfo(request.resolved).fileName().contains('#');
  if ((params.contains("first_frame") || params.contains("last_frame")) &&
      !(request.kind == "exr_sequence" && pattern))
    throw Error("invalid_params",
                "first_frame and last_frame name the frames of an EXR "
                "sequence pattern only.",
                {{"field", "first_frame"}});
  if (request.kind == "particle_cache")
    openCacheFolder(request.given, request.resolved, roots, source);
  else if (pattern && request.kind == "exr_sequence")
    openExrSequence(request.given, request.resolved, roots, params, source);
  else
    openSingleFile(request.given, request.resolved, roots, request.kind,
                   source);
}

// The resource an import admits: an existing row of the document for the
// same bytes, kind and name, or a new one whose store entry is pinned,
// published and parsed. A refusal leaves no new store entry behind once the
// admission ends and the store is swept.
Resource admit(Context& context, ResourceRegistry& registry,
               const ImportRequest& request, const QJsonObject& params,
               const Resource** existing) {
  const ResourceAdmission admission(context);
  ImportSource source;
  openSource(context, request, params, source);
  qint64 bytes = 0;
  for (const SourceFile& file : source.files) bytes += file.bytes;
  const Staged staged = stageSource(context, registry.store, source);
  struct Cleanup final {
    QString folder;
    ~Cleanup() { removeApprovedTree(folder); }
  } cleanup{staged.folder};
  *existing =
      existingResource(registry, request.kind, staged.sha256, request.name);
  Resource resource;
  if (*existing) return resource;
  requireCapacity(registry, bytes);
  resource.kind       = request.kind;
  resource.name       = request.name;
  resource.sha256     = staged.sha256;
  resource.bytes      = staged.bytes;
  resource.files      = staged.files;
  resource.pattern    = source.pattern;
  resource.firstFrame = source.firstFrame;
  resource.lastFrame  = source.lastFrame;
  resource.entry      = entryName(staged.sha256, source);
  const QString entry = QDir(registry.store).filePath(resource.entry);
  pinStoreEntry(context, resource.entry);
  publishEntry(staged, entry);
  resource.summary =
      parseResourceEntry(context, helperKind(request.kind), entry);
  recordVerified(entry, resource.files, resource.kind, resource.summary);
  if (request.kind == "lut" || request.kind == "reference_image")
    resource.frames = 1;
  else if (request.kind == "particle_cache")
    resource.frames = resource.summary.value("frames").toArray().size();
  else
    resource.frames = resource.summary.value("frames").toInt();
  return resource;
}

QJsonValue importResource(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  ImportRequest request;
  request.kind  = kindParam(params);
  request.name  = requiredString(params, "name");
  request.given = requiredString(params, "path");
  requireNamedPath(request.given);
  request.resolved = context.resolvePath(request.given, false);
  const ResourceAdmission admission(context);
  ResourceRegistry& registry = registryOf(context, document);
  const Resource* existing   = nullptr;
  // A refused import leaves no trace: not even the store folder it made.
  const bool storeExisted = QFileInfo(registry.store).isDir();
  Resource resource;
  try {
    resource = admit(context, registry, request, params, &existing);
  } catch (...) {
    if (!storeExisted) QDir().rmdir(registry.store);
    throw;
  }
  if (existing)
    return QJsonObject{{"resource", resourceRow(document, *existing, "ok")},
                       {"warnings", QJsonArray()}};
  resource.id         = automationResourceId(resource.kind, resource.sha256);
  resource.provenance = sourceLocation(context, request.resolved);
  resource.provenance.insert("imported_at_revision", document.revisionText());
  context.markMutationStarted();
  registry.resources.push_back(resource);
  return QJsonObject{{"resource", resourceRow(document, resource, "ok")},
                     {"warnings", QJsonArray()}};
}

// ---------------------------------------------------------------------------
// resource.list and resource.remove

const Resource& resourceParam(Document& document, const QJsonObject& params) {
  const QString id = requiredString(params, "resource_id");
  const Resource* resource =
      document.resources ? document.resources->byId(id) : nullptr;
  if (!resource)
    throw Error("invalid_handle", "No resource of this document has that id.",
                {{"resource_id", id}});
  return *resource;
}

QJsonObject detailJson(const Resource& resource) {
  QJsonObject detail{{"resource_id", resource.id},
                     {"summary", resource.summary},
                     {"provenance", resource.provenance},
                     {"files", int(resource.files.size())}};
  if (!resource.pattern.isEmpty()) {
    detail.insert("first_frame", resource.firstFrame);
    detail.insert("last_frame", resource.lastFrame);
  }
  return detail;
}

QJsonValue listResources(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  const bool verify  = params.value("verify").toBool(false);
  const bool full    = params.value("detail").toString() == "full";
  if (full && !params.contains("resource_id"))
    throw Error("invalid_params", "detail full needs resource_id.",
                {{"field", "detail"}});
  const int pageSize =
      integerParam(params, "limit", 1, MaxResourcesPerDocument, 16);
  const int offset =
      params.contains("cursor") ? params.value("cursor").toString().toInt() : 0;
  QJsonObject result;
  QJsonArray rows;
  QJsonValue next = QJsonValue::Null;
  if (params.contains("resource_id")) {
    const Resource& resource = resourceParam(document, params);
    rows.append(
        resourceRow(document, resource,
                    resourceStatus(*document.resources, resource, verify)));
    if (full) result.insert("detail", detailJson(resource));
  } else if (document.resources) {
    const auto& all = document.resources->resources;
    if (offset < 0 || offset > int(all.size()))
      throw Error("invalid_params", "The cursor is not one this tool issued.",
                  {{"field", "cursor"}});
    const int end = std::min(int(all.size()), offset + pageSize);
    for (int index = offset; index < end; ++index)
      rows.append(resourceRow(
          document, all[size_t(index)],
          resourceStatus(*document.resources, all[size_t(index)], verify)));
    if (end < int(all.size())) next = QString::number(end);
  }
  result.insert("resources", rows);
  result.insert("next_cursor", next);
  result.insert("revision", document.revisionText());
  return result;
}

QJsonValue removeResource(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  const Resource& resource = resourceParam(document, params);
  const QJsonArray users =
      resourceUsers(document, document.resources->store, resource);
  if (!users.isEmpty())
    throw Error("in_use", "Effects use this resource; change them first.",
                {{"resource_id", resource.id}, {"users", users}});
  const QString id = resource.id;
  context.markMutationStarted();
  auto& resources = document.resources->resources;
  resources.erase(std::remove_if(resources.begin(), resources.end(),
                                 [&id](const Resource& candidate) {
                                   return candidate.id == id;
                                 }),
                  resources.end());
  retireUnheldResources(context);
  return QJsonObject{{"removed", id}};
}

}  // namespace

// ---------------------------------------------------------------------------
// Packages

namespace {

QJsonObject manifestEntry(const Resource& resource, bool inStore) {
  QJsonArray files;
  for (const ResourceFile& file : resource.files)
    files.append(QJsonObject{{"path", file.path},
                             {"bytes", double(file.bytes)},
                             {"sha256", file.sha256}});
  return QJsonObject{{"resource_id", resource.id},
                               {"kind", resource.kind},
                               {"name", resource.name},
                               {"sha256", resource.sha256},
                               {"bytes", double(resource.bytes)},
                               {"frames", resource.frames},
                               {"entry", resource.entry},
                               {"pattern", resource.pattern},
                               {"first_frame", resource.firstFrame},
                               {"last_frame", resource.lastFrame},
                               {"files", files},
                               {"summary", resource.summary},
                               {"provenance", resource.provenance},
                               {"location", inStore ? "store" : "package"}};
}

}  // namespace

QJsonArray automationResourceManifest(const Document& document, bool inStore) {
  QJsonArray entries;
  if (!document.resources) return entries;
  for (const Resource& resource : document.resources->resources)
    entries.append(manifestEntry(resource, inStore));
  return entries;
}

namespace {

Resource manifestResource(const QJsonObject& entry) {
  Resource resource;
  resource.id         = entry.value("resource_id").toString();
  resource.kind       = entry.value("kind").toString();
  resource.name       = entry.value("name").toString();
  resource.sha256     = entry.value("sha256").toString();
  resource.bytes      = qint64(entry.value("bytes").toDouble());
  resource.frames     = entry.value("frames").toInt();
  resource.entry      = entry.value("entry").toString();
  resource.pattern    = entry.value("pattern").toString();
  resource.firstFrame = entry.value("first_frame").toInt();
  resource.lastFrame  = entry.value("last_frame").toInt();
  resource.summary    = entry.value("summary").toObject();
  resource.provenance = entry.value("provenance").toObject();
  for (const QJsonValue& value : entry.value("files").toArray()) {
    const QJsonObject file = value.toObject();
    resource.files.push_back({file.value("path").toString(),
                              qint64(file.value("bytes").toDouble()),
                              file.value("sha256").toString()});
  }
  return resource;
}

[[noreturn]] void invalidResource(const QString& message, const QString& id,
                                  const QString& file, const QString& cause) {
  throw Error("invalid_package", message,
              {{"resource_id", id},
               {"file", file.isEmpty() ? QJsonValue() : QJsonValue(file)},
               {"cause", cause}});
}

// Every manifest field a reopen relies on, in the shape a worker writes.
void requireManifestShape(const Resource& resource) {
  static const QRegularExpression id("^res_[0-9a-f]{32}$");
  static const QRegularExpression sha("^[0-9a-f]{64}$");
  static const QRegularExpression entry("^[0-9a-f]{64}(\\.[a-z0-9]{1,5})?$");
  static const QRegularExpression file(
      "^([A-Za-z0-9][A-Za-z0-9._#-]{0,127}/){0,1}[A-Za-z0-9][A-Za-z0-9._-]{0,"
      "127}$");
  bool valid =
      id.match(resource.id).hasMatch() &&
      resource.id == automationResourceId(resource.kind, resource.sha256) &&
      sha.match(resource.sha256).hasMatch() &&
      entry.match(resource.entry).hasMatch() &&
      resourceKinds().contains(resource.kind) && !resource.files.empty();
  for (const ResourceFile& item : resource.files)
    valid = valid && sha.match(item.sha256).hasMatch() &&
            (item.path.isEmpty() || file.match(item.path).hasMatch());
  if (!valid)
    invalidResource("A package resource entry is malformed.", resource.id,
                    QString(), "malformed");
}

}  // namespace

QJsonObject automationResourceFileDetails(const QJsonObject& manifest,
                                          const QString& relative,
                                          const QString& cause) {
  QJsonObject details{{"file", relative}, {"cause", cause}};
  const QString prefix = QString(ResourcePackageFolder) + '/';
  if (!relative.startsWith(prefix)) return details;
  const QString entry = relative.mid(prefix.size()).section('/', 0, 0);
  for (const QJsonValue& value : manifest.value("resources").toArray())
    if (value.toObject().value("entry").toString() == entry)
      details.insert("resource_id", value.toObject().value("resource_id"));
  return details;
}

namespace {

#ifdef _WIN32
// A file copy that checks the bytes against `sha` as it reads. A store copy
// (`storeCopy`) is read-only; a package copy is not, since flushTree flushes
// every file of a staged package through a handle opened for writing, which
// Windows refuses for a read-only file.
bool copyChecked(const QString& from, const QString& to, const QString& sha,
                 bool storeCopy) {
  StoreFiles::Found found = StoreFiles::Found::Failed;
  const StoreFiles::Handle source =
      StoreFiles::openEntry(from, StoreFiles::Want::File, &found);
  if (!source.valid()) return false;
  const QFileInfo target(to);
  if (!QDir().mkpath(target.path())) return false;
  const StoreFiles::Handle folder = StoreFiles::pinFolder(target.path());
  return folder.valid() &&
         StoreFiles::copyHashed(source.get(), to, storeCopy) == sha;
}

// Removes whatever has the name of a store entry that is not intact: a
// damaged copy, or a link, which is not followed.
void dropEntry(const QString& entry) { StoreFiles::removeName(entry); }
#else
// A file copy that checks the bytes against `sha` as it reads. Every copy is
// read-only here, a package's too (flushTree reads a file to flush it).
bool copyChecked(const QString& from, const QString& to, const QString& sha,
                 bool /*storeCopy*/) {
  Descriptor source(::open(QFile::encodeName(from).constData(),
                           O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
  if (source.get() < 0) return false;
  const QFileInfo target(to);
  if (!QDir().mkpath(target.path())) return false;
  Descriptor folder(::open(QFile::encodeName(target.path()).constData(),
                           O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
  return folder.get() >= 0 &&
         copyHashed(source.get(), folder.get(), target.fileName()) == sha;
}

// Removes whatever has the name of a store entry that is not intact.
void dropEntry(const QString& entry) {
  removeApprovedTree(entry);
  QFile::remove(entry);
}
#endif

void copyResource(const Resource& resource, const QString& from,
                  const QString& to, bool storeCopy) {
  for (const ResourceFile& file : resource.files) {
    const QString source = filePathOf(from, file);
    StoreIdentity identity;
    if (!fileIdentity(source, &identity))
      invalidResource("A package resource file is missing.", resource.id,
                      file.path, "missing");
    if (!copyChecked(source, filePathOf(to, file), file.sha256, storeCopy))
      invalidResource("A package resource file differs from its manifest.",
                      resource.id, file.path, "changed");
  }
}

}  // namespace

void writeAutomationResources(const Context& context, ToonzScene& scene,
                              const QJsonArray& entries,
                              const QString& directory) {
  const QString store = storeDirectory(context);
  QSet<QString> targets;
  for (const QJsonValue& value : entries) {
    const Resource resource = manifestResource(value.toObject());
    targets.insert(resourceTarget(store, resource));
    if (value.toObject().value("location").toString() == "store") continue;
    const QString entry = QDir(store).filePath(resource.entry);
    if (entryState(entry, resource.files, false, nullptr) != "ok")
      throw Error("package_write_failed",
                  "A resource store entry changed or is missing.",
                  {{"resource_id", resource.id}});
    const QString target = QDir(directory).filePath(
        QString(ResourcePackageFolder) + '/' + resource.entry);
    try {
      copyResource(resource, entry, target, false);
    } catch (const Error& error) {
      throw Error("package_write_failed",
                  "Cannot copy a resource into the package: " + error.message,
                  {{"resource_id", resource.id}});
    }
  }
  for (const FileUse& use : fileUses(scene))
    if (!targets.contains(useValue(use)))
      throw Error("package_write_failed",
                  "An effect names a file the document's resources do not "
                  "hold.",
                  {{"parameter", use.parameter}});
}

namespace {

// Puts a verified package copy of a resource into the store, unless an
// intact entry is there already, and parses it unless this process did.
void admitPackageCopy(Context& context, const Resource& resource,
                      const QString& copy, const QString& entry) {
  if (!QDir().mkpath(QFileInfo(entry).path()))
    throw Error("io_error", "Cannot create the resource store.");
  pinStoreEntry(context, resource.entry);
  if (entryState(entry, resource.files, false, nullptr) != "ok") {
    const QString staging =
        QFileInfo(entry).path() + '/' +
        storeStagingName(QFileInfo(context.runtimeDirectory).fileName());
    struct Cleanup final {
      QString folder;
      ~Cleanup() { removeApprovedTree(folder); }
    } cleanup{staging};
    if (!QDir().mkdir(staging))
      throw Error("io_error", "Cannot create the resource staging folder.");
    const QString data = QDir(staging).filePath("data");
    copyResource(resource, copy, data, true);
    dropEntry(entry);
    if (publishApproved(data, entry) != PublishResult::Published)
      throw Error("io_error", "Cannot publish the resource store entry.");
  }
  const auto known = verifiedEntries().constFind(entry);
  QJsonObject summary;
  if (known != verifiedEntries().constEnd() && known->kind == resource.kind) {
    summary = known->summary;
  } else {
    try {
      summary = parseResourceEntry(context, helperKind(resource.kind), entry);
    } catch (const Error& error) {
      invalidResource("A package resource is not admitted: " + error.message,
                      resource.id, QString(),
                      error.details.value("cause").toString("rejected"));
    }
  }
  recordVerified(entry, resource.files, resource.kind, summary);
}

}  // namespace

void reopenAutomationResources(Context& context, ToonzScene& scene,
                               const QJsonObject& manifest,
                               const QString& directory) {
  const ResourceAdmission admission(context);
  const QString store = storeDirectory(context);
  QHash<QString, QString> rebased;
  for (const QJsonValue& value : manifest.value("resources").toArray()) {
    const Resource resource = manifestResource(value.toObject());
    requireManifestShape(resource);
    const QString entry = QDir(store).filePath(resource.entry);
    if (value.toObject().value("location").toString() == "store") {
      pinStoreEntry(context, resource.entry);
      QString file;
      if (!verifiedEntries().contains(entry) ||
          entryState(entry, resource.files, false, &file) != "ok")
        invalidResource(
            "A resource the package leaves in the store is not "
            "an intact entry this worker verified.",
            resource.id, file, "not_in_store");
    } else {
      const QString copy = QDir(directory).filePath(
          QString(ResourcePackageFolder) + '/' + resource.entry);
      QString file;
      const QString state = entryState(copy, resource.files, true, &file);
      if (state != "ok")
        invalidResource("A package resource differs from its manifest.",
                        resource.id, file, state);
      admitPackageCopy(context, resource, copy, entry);
    }
    rebased.insert(resourceTarget("$scenefolder/resources", resource),
                   resourceTarget(store, resource));
  }
  for (const FileUse& use : fileUses(scene)) {
    const QString target = rebased.value(useValue(use));
    if (target.isEmpty())
      throw Error("invalid_package",
                  "An effect names a file the package's resources do not "
                  "hold.",
                  {{"parameter", use.parameter}, {"cause", "unlisted_file"}});
    use.param->setValue(target.toStdWString());
  }
}

void verifyAutomationResources(Document& document) {
  if (!document.resources || document.resources->resources.empty()) return;
  const QString store = document.resources->store;
  QHash<QString, const Resource*> targets;
  for (const Resource& resource : document.resources->resources)
    targets.insert(resourceTarget(store, resource), &resource);
  QSet<const Resource*> checked;
  for (const FileUse& use : fileUses(*document.scene)) {
    const Resource* resource = targets.value(useValue(use));
    if (!resource || checked.contains(resource)) continue;
    checked.insert(resource);
    QString file;
    const QString state = entryState(QDir(store).filePath(resource->entry),
                                     resource->files, true, &file);
    if (state != "ok")
      throw Error("fx_preflight_failed",
                  "A resource an effect reads changed or is missing since "
                  "it was imported.",
                  {{"reason", "dependency_changed"},
                   {"resource_id", resource->id},
                   {"file", file.isEmpty() ? QJsonValue() : QJsonValue(file)},
                   {"state", state},
                   {"fx_id", document.idForFx(use.node)}});
  }
}

struct AutomationResourcePaths::Saved final {
  TStringParam* param;
  std::wstring value;
};

AutomationResourcePaths::AutomationResourcePaths(const Context& context,
                                                 ToonzScene& scene) {
  const QString prefix = storeDirectory(context) + '/';
  for (const FileUse& use : fileUses(scene)) {
    const QString value = useValue(use);
    if (!value.startsWith(prefix)) continue;
    m_saved.push_back({use.param, use.param->getValue()});
    use.param->setValue((QString("$scenefolder/") + ResourcePackageFolder +
                         '/' + value.mid(prefix.size()))
                            .toStdWString());
  }
}

AutomationResourcePaths::~AutomationResourcePaths() {
  for (const Saved& saved : m_saved) saved.param->setValue(saved.value);
}

void adoptAutomationResources(Context& context, Document& document,
                              const QJsonObject& manifest) {
  const QString store      = storeDirectory(context);
  const QJsonArray entries = manifest.value("resources").toArray();
  if (entries.isEmpty()) return;
  if (!document.resources) {
    document.resources        = std::make_shared<ResourceRegistry>();
    document.resources->store = store;
  }
  for (const QJsonValue& value : entries)
    document.resources->resources.push_back(manifestResource(value.toObject()));
}

// ---------------------------------------------------------------------------
// Editable import of a read-only scene (slice R2)

namespace {

// What a file parameter of an imported scene names: $scenefolder is the
// folder of the source scene (the worker loads a private copy), other
// aliases decode through the scene.
QString decodedUse(ToonzScene& scene, const FileUse& use,
                   const QString& sceneFolder) {
  const QString value  = useValue(use);
  const QString prefix = "$scenefolder/";
  // TFilePath takes either separator on every platform, and a scene saved on
  // Windows spells its paths with '\'.
  const QString portable = QString(value).replace('\\', '/');
  if (portable.startsWith(prefix))
    return QDir::cleanPath(
        QDir(sceneFolder).filePath(portable.mid(prefix.size())));
  const TFilePath decoded = scene.decodeFilePath(TFilePath(value.toStdWString()));
  return QDir::cleanPath(QString::fromStdWString(decoded.getWideString()));
}

// The frames of an EXR pattern that exist next to it, as first and last of
// the longest run from the lowest; empty when there is none.
QJsonObject patternFrames(const QString& pattern) {
  const QFileInfo info(pattern);
  const QString name = info.fileName();
  const int first    = name.indexOf('#');
  const int last     = name.lastIndexOf('#');
  const QRegularExpression frame(
      "^" + QRegularExpression::escape(name.left(first)) + "([0-9]{" +
      QString::number(last - first + 1) + "})" +
      QRegularExpression::escape(name.mid(last + 1)) + "$");
  std::set<int> numbers;
  for (const QString& entry : QDir(info.path()).entryList(QDir::Files)) {
    const auto match = frame.match(entry);
    if (match.hasMatch()) numbers.insert(match.captured(1).toInt());
  }
  if (numbers.empty()) return {};
  int end = *numbers.begin();
  while (numbers.count(end + 1)) ++end;
  return {{"first_frame", *numbers.begin()}, {"last_frame", end}};
}

// A resource name from a file name: the characters resource.import admits.
QString importName(const QString& path, int index) {
  QString name = QFileInfo(path).completeBaseName();
  name.replace(QRegularExpression("[^A-Za-z0-9 _.-]"), "_");
  name = name.left(56);
  if (name.isEmpty() || !name.at(0).isLetterOrNumber()) name.prepend('R');
  return name + QString("-%1").arg(index);
}

}  // namespace

QString automationImportResourceProblem(ToonzScene& scene, TFx* effect,
                                        const QStringList& roots,
                                        const QString& sceneFolder) {
  for (const FileUse& use : fileUses(scene)) {
    if (use.effect != effect) continue;
    const QString path    = decodedUse(scene, use, sceneFolder);
    const bool pattern    = QFileInfo(path).fileName().contains('#');
    const QString checked = pattern ? QFileInfo(path).path() : path;
    try {
#ifdef _WIN32
      openUnaliasedHandle(checked, checked, roots, pattern, nullptr);
#else
      ::close(openUnaliasedEntry(checked, checked, roots, pattern, nullptr));
#endif
    } catch (const Error& error) {
      return error.details.value("reason").toString(error.code);
    }
    if (pattern && patternFrames(path).isEmpty()) return "not_found";
  }
  return {};
}

QJsonArray admitImportResources(Context& context, ToonzScene& scene,
                                const QString& sceneFolder,
                                const std::function<void()>& checkpoint) {
  QJsonArray entries;
  ResourceRegistry registry;
  registry.store = storeDirectory(context);
  QSet<QString> listed;
  QHash<QString, QString> targets;
  int index = 0;
  for (const FileUse& use : fileUses(scene)) {
    checkpoint();
    const QString decoded = decodedUse(scene, use, sceneFolder);
    if (targets.contains(decoded)) {
      use.param->setValue(targets.value(decoded).toStdWString());
      continue;
    }
    ImportRequest request;
    request.kind     = use.kind;
    request.given    = decodedUse(scene, use, sceneFolder);
    request.name     = importName(request.given, ++index);
    QJsonObject params;
    if (QFileInfo(request.given).fileName().contains('#'))
      params = patternFrames(request.given);
    Resource resource;
    try {
      request.resolved = context.resolvePath(request.given, false);
      const Resource* existing = nullptr;
      resource = admit(context, registry, request, params, &existing);
      if (existing) resource = *existing;
    } catch (const Error& error) {
      throw Error("forbidden_dependency",
                  "An effect of the scene reads a file that cannot become a "
                  "resource: it must be a regular file in the workspace or "
                  "an input root, named without links.",
                  {{"parameter", use.parameter},
                   {"cause", error.details.value("reason").toString(
                                 error.details.value("cause").toString(
                                     error.code))}});
    }
    resource.id = automationResourceId(resource.kind, resource.sha256);
    resource.provenance = sourceLocation(context, request.resolved);
    resource.provenance.insert("imported_at_revision", "0");
    registry.resources.push_back(resource);
    targets.insert(decoded, resourceTarget(registry.store, resource));
    use.param->setValue(targets.value(decoded).toStdWString());
    if (!listed.contains(resource.id)) {
      listed.insert(resource.id);
      entries.append(manifestEntry(resource, false));
    }
  }
  return entries;
}

// ---------------------------------------------------------------------------
// What the FX kinds of the colour family read

namespace {

// The store entry a parameter path names: the store folder and the entry's
// absolute path, or empty when the path is not inside a store entry.
QString entryOfPath(const QString& path) {
  const QString marker = QString('/') + ResourceStoreName + '/';
  const int at         = path.indexOf(marker);
  if (at < 0) return {};
  const QString rest = path.mid(at + marker.size());
  return path.left(at + marker.size()) + rest.section('/', 0, 0);
}

}  // namespace

const Resource* automationDocumentResource(const Document& document,
                                           const QString& id) {
  return document.resources ? document.resources->byId(id) : nullptr;
}

QString automationResourcePath(const Document& document,
                               const Resource& resource) {
  return document.resources
             ? resourceTarget(document.resources->store, resource)
             : QString();
}

QJsonValue automationResourceReadBack(const QString& path) {
  if (path.isEmpty()) return QJsonValue::Null;
  const QString entry = entryOfPath(path);
  const auto found    = verifiedEntries().constFind(entry);
  if (found == verifiedEntries().constEnd())
    return QJsonObject{{"path_not_admitted", true}};
  const QString sha = QFileInfo(entry).fileName().left(64);
  return QJsonObject{{"resource_id", automationResourceId(found->kind, sha)}};
}

bool automationResourcePathAdmitted(const QString& path, const QString& kind) {
  const auto found = verifiedEntries().constFind(entryOfPath(path));
  return found != verifiedEntries().constEnd() && found->kind == kind;
}

QJsonObject automationResourceSummaryAt(const QString& path) {
  const auto found = verifiedEntries().constFind(entryOfPath(path));
  return found == verifiedEntries().constEnd() ? QJsonObject() : found->summary;
}

std::vector<int> automationResourceFramesAt(const QString& path) {
  std::vector<int> frames;
  const auto found = verifiedEntries().constFind(entryOfPath(path));
  if (found == verifiedEntries().constEnd()) return frames;
  static const QRegularExpression number("^frame\\.(-?[0-9]+)\\.exr$");
  for (const ResourceFile& file : found->files) {
    const auto match = number.match(file.path);
    if (match.hasMatch()) frames.push_back(match.captured(1).toInt());
  }
  std::sort(frames.begin(), frames.end());
  return frames;
}

// ---------------------------------------------------------------------------
// Catalog

using SceneShared::enumSchema;
using SceneShared::integerSchema;

QJsonArray resourceOperations() {
  const QJsonObject handle{
      {"type", "string"}, {"minLength", 1}, {"maxLength", 128}};
  const QJsonObject resourceId{{"type", "string"},
                               {"pattern", "^res_[0-9a-f]{32}$"}};
  QJsonArray catalog;
  catalog.append(operation(
      "resource.import",
      "Copy a LUT, an EXR file or sequence, a particle cache package or a "
      "reference image from a granted root into the document's resource "
      "store. The worker hashes and parses its copy; effects then name it "
      "by resource_id. A store entry lives while an open document, a render "
      "job or another worker of the workspace holds it, then is retired.",
      {{"document_id", handle},
       {"kind", enumSchema({"lut", "exr_sequence", "particle_cache",
                            "reference_image"})},
       {"path",
        QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 4096}}},
       {"name", boundedNameSchema(64, true)},
       {"first_frame", integerSchema(0, 1000000)},
       {"last_frame", integerSchema(0, 1000000)}},
      {"document_id", "kind", "path", "name"}, true));
  catalog.append(operation(
      "resource.list",
      "List a document's resources with the effects using each; one in "
      "detail (EXR parts and channels, LUT mesh and domain, cache frames); "
      "verify re-hashes the store copies.",
      {{"document_id", handle},
       {"resource_id", resourceId},
       {"detail", enumSchema({"summary", "full"})},
       {"verify", QJsonObject{{"type", "boolean"}}},
       {"cursor", QJsonObject{{"type", "string"}, {"maxLength", 256}}},
       {"limit", integerSchema(1, MaxResourcesPerDocument)}},
      {"document_id"}));
  catalog.append(
      operation("resource.remove",
                "Remove a resource no effect uses; its store entry is retired "
                "unless something else holds it.",
                {{"document_id", handle}, {"resource_id", resourceId}},
                {"document_id", "resource_id"}, true));
  return catalog;
}

QJsonValue executeResources(Context& context, const QString& method,
                            const QJsonObject& params) {
  if (method == "resource.import") return importResource(context, params);
  if (method == "resource.list") return listResources(context, params);
  if (method == "resource.remove") return removeResource(context, params);
  throw Error("unknown_method", "Unknown resource operation: " + method);
}

}  // namespace GroundzeroAutomation
