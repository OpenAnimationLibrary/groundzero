#include "automation_resources.h"

#include "automation.h"
#include "automation_dispatch.h"
#include "automation_files.h"
#include "automation_ownership.h"
#include "automation_resource_store.h"

#include "tfxutil.h"
#include "tnotanimatableparam.h"
#include "tparamcontainer.h"
#include "trasterfx.h"
#include "trenderer.h"
#include "toonz/fxdag.h"
#include "toonz/particlecache.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/toonzscene.h"
#include "toonz/txsheet.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUuid>
#include <QtEndian>

#include <cstring>
#include <functional>
#include <iostream>
#include <stdexcept>

#ifdef _WIN32
#include <qt_windows.h>

#include <winioctl.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace GroundzeroAutomation {
namespace {

void require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

QString writeFile(const QString& path, const QByteArray& bytes) {
  QDir().mkpath(QFileInfo(path).path());
  QFile file(path);
  require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(),
          "Cannot write a resource fixture");
  return path;
}

QByteArray readFile(const QString& path) {
  QFile file(path);
  require(file.open(QIODevice::ReadOnly), "Cannot read a resource file");
  return file.readAll();
}

// A 3D .cube LUT of two points a side: identity, or a grade that swaps red
// and blue.
QByteArray cube(bool swap) {
  QByteArray text = "LUT_3D_SIZE 2\n";
  for (int blue = 0; blue < 2; ++blue)
    for (int green = 0; green < 2; ++green)
      for (int red = 0; red < 2; ++red)
        text += QByteArray::number(swap ? blue : red) + ' ' +
                QByteArray::number(green) + ' ' +
                QByteArray::number(swap ? red : blue) + '\n';
  return text;
}

QByteArray littleInts(std::initializer_list<qint32> values) {
  QByteArray result;
  for (qint32 value : values) {
    const qint32 little = qToLittleEndian(value);
    result += QByteArray(reinterpret_cast<const char*>(&little), 4);
  }
  return result;
}

QByteArray littleFloat(float value) {
  qint32 bits = 0;
  std::memcpy(&bits, &value, 4);
  return littleInts({bits});
}

QByteArray attribute(const char* name, const char* type,
                     const QByteArray& value) {
  return QByteArray(name) + '\0' + QByteArray(type) + '\0' +
         littleInts({qint32(value.size())}) + value;
}

// A flat scanline EXR of FLOAT channels B, G, R, every pixel the same.
QByteArray flatExr(int width, int height, float red, float green, float blue) {
  QByteArray channels;
  for (const char* name : {"B", "G", "R"})
    channels += QByteArray(name) + '\0' + littleInts({2}) +
                QByteArray(4, '\0') + littleInts({1, 1});
  channels += '\0';
  const QByteArray box = littleInts({0, 0, width - 1, height - 1});
  const QByteArray header =
      littleInts({20000630, 2}) + attribute("channels", "chlist", channels) +
      attribute("compression", "compression", QByteArray(1, '\0')) +
      attribute("dataWindow", "box2i", box) +
      attribute("displayWindow", "box2i", box) +
      attribute("lineOrder", "lineOrder", QByteArray(1, '\0')) +
      attribute("pixelAspectRatio", "float", littleFloat(1)) +
      attribute("screenWindowCenter", "v2f", littleFloat(0) + littleFloat(0)) +
      attribute("screenWindowWidth", "float", littleFloat(1)) +
      QByteArray(1, '\0');
  QByteArray line;
  for (float value : {blue, green, red})
    for (int x = 0; x < width; ++x) line += littleFloat(value);
  QByteArray blocks, table;
  qint64 offset = header.size() + 8 * height;
  for (int y = 0; y < height; ++y) {
    const QByteArray block = littleInts({y, qint32(line.size())}) + line;
    const quint64 little   = qToLittleEndian(quint64(offset));
    table += QByteArray(reinterpret_cast<const char*>(&little), 8);
    offset += block.size();
    blocks += block;
  }
  return header + table + blocks;
}

bool refusedWith(const std::function<void()>& call, const QString& code,
                 const QString& reason) {
  try {
    call();
  } catch (const Error& error) {
    return error.code == code &&
           (reason.isEmpty() || error.details.value("reason") == reason);
  }
  return false;
}

#ifndef _WIN32
// The strict open: links, aliases and ".." are refused, the entry kind is
// checked, and a stored spelling opens.
void checkUnaliasedEntry(const QString& root) {
  const QString folder = QDir(root).filePath("unaliased/real");
  const QString file   = writeFile(folder + "/grade.cube", cube(false));
  const QString link   = QDir(root).filePath("unaliased/link");
  require(QFile::link(folder, link), "Cannot link a fixture folder");
  require(QFile::link(file, folder + "/alias.cube"), "Cannot link a fixture");
  const QStringList roots{root};
  const auto open = [&roots](const QString& given, const QString& approved,
                             bool directory) {
    ::close(openUnaliasedEntry(given, approved, roots, directory, nullptr));
  };
  open(file, file, false);
  open(folder, folder, true);
  const QString linked = link + "/grade.cube";
  require(
      refusedWith([&] { open(linked, linked, false); }, "path_denied", "link"),
      "A linked folder was walked");
  const QString alias = folder + "/alias.cube";
  require(
      refusedWith([&] { open(alias, alias, false); }, "path_denied", "link"),
      "A linked file was opened");
  require(
      refusedWith([&] { open(folder + "/../real/grade.cube", file, false); },
                  "path_denied", "parent_reference"),
      "A parent reference was accepted");
  require(refusedWith([&] { open(folder + "//grade.cube", file, false); },
                      "path_denied", "alias"),
          "A respelled path was accepted");
  require(refusedWith([&] { open(folder, folder, false); }, "invalid_asset",
                      "not_regular"),
          "A folder opened as a file");
  require(refusedWith([&] { open(file, file, true); }, "invalid_asset",
                      "not_directory"),
          "A file opened as a folder");
  const QString missing = folder + "/none.cube";
  require(refusedWith([&] { open(missing, missing, false); }, "not_found",
                      QString()),
          "A missing entry was not reported");
}
#endif

QByteArray computeTile(const TFxP& fx) {
  TRenderer renderer(1);
  const auto id = TRenderer::buildRenderId();
  renderer.install(id);
  renderer.declareRenderStart(id);
  renderer.declareFrameStart(0);
  TRenderSettings settings;
  settings.m_bpp = 64;
  TTile tile;
  TRasterFxP(fx)->allocateAndCompute(tile, TPointD(-2, -2), TDimension(4, 4),
                                     TRaster64P(1, 1), 0, settings);
  const TRasterP raster = tile.getRaster();
  require(raster && raster->getLx() == 4 && raster->getLy() == 4,
          "A probe render returned no tile");
  raster->lock();
  const QByteArray bytes(reinterpret_cast<const char*>(raster->getRawData()),
                         raster->getRowSize() * raster->getLy());
  raster->unlock();
  return bytes;
}

void setPath(const TFxP& fx, const char* parameter, const QString& path) {
  auto* param =
      dynamic_cast<TStringParam*>(fx->getParams()->getParam(parameter));
  require(param, "An effect lacks its file parameter");
  param->setValue(path.toStdWString());
}

QString paramValue(const TFxP& fx, const char* parameter) {
  return QString::fromStdWString(
      dynamic_cast<TStringParam*>(fx->getParams()->getParam(parameter))
          ->getValue());
}

QByteArray lutRender(const QString& path) {
  const TFxP card = TFxUtil::makeColorCard(TPixel32(200, 100, 50));
  const TFxP lut  = TFx::create("STD_lut3DBakeFx");
  require(lut && lut->connect("Source", card.getPointer()),
          "Cannot build the LUT probe graph");
  setPath(lut, "lutFile", path);
  return computeTile(lut);
}

QByteArray exrRender(const QString& path) {
  const TFxP aov = TFx::create("STD_openExrAovFx");
  require(aov, "Cannot create the EXR AOV effect");
  setPath(aov, "exrFile", path);
  return computeTile(aov);
}

QByteArray particleFrames(const QString& path) {
  ParticleCache::Sequence sequence;
  QString error;
  require(ParticleCache::openSequence(path, sequence, error),
          "Cannot open the probe particle cache");
  QByteArray read;
  for (const auto& frame : sequence.frames) {
    const auto snapshot =
        ParticleCache::loadFrame(frame.second, sequence.mapping, error);
    require(bool(snapshot), "Cannot read a probe particle frame");
    for (const ParticleCache::Particle& particle : snapshot->particles)
      read += QByteArray::number(qlonglong(particle.id)) + ':' +
              QByteArray::number(particle.position[0]) + ',' +
              QByteArray::number(particle.position[1]) + ';';
  }
  return read;
}

void writeCache(const QString& folder) {
  QJsonArray frames;
  for (int frame = 1; frame <= 2; ++frame) {
    const QString name = QString("frames/%1.pda").arg(frame, 6, 10, QChar('0'));
    writeFile(QDir(folder).filePath(name),
              "ATTRIBUTES\nposition id\nTYPES\nV I\nNUMBER_OF_PARTICLES: 2\n"
              "BEGIN DATA\n" +
                  QByteArray::number(frame) + " 0 0 7\n" +
                  QByteArray::number(frame + 1) + " 1 0 9\n");
    frames.append(QJsonObject{{"frame", frame}, {"file", name}});
  }
  const QJsonObject manifest{{"format", "opentoonz-particle-cache"},
                             {"version", 1},
                             {"fps", 24},
                             {"firstFrame", 1},
                             {"lastFrame", 2},
                             {"frames", frames}};
  writeFile(QDir(folder).filePath("cache.otpc"),
            QJsonDocument(manifest).toJson());
}

QJsonObject succeeded(const QJsonObject& response) {
  if (!response.contains("result"))
    throw std::runtime_error("A resource call failed: " +
                             QJsonDocument(response).toJson().toStdString());
  return response.value("result").toObject();
}

QJsonObject call(Dispatcher& dispatcher, Document* document,
                 const QString& method, QJsonObject params) {
  static int sequence = 0;
  if (document) {
    params.insert("document_id", document->id);
    params.insert("expected_revision", document->revisionText());
  }
  params.insert("operation_id", "resource-test-" + QString::number(++sequence));
  return dispatcher.dispatch(
      {{"id", "resource"}, {"method", method}, {"params", params}});
}

QJsonObject importResource(Dispatcher& dispatcher, Document& document,
                           const QString& kind, const QString& path,
                           const QString& name) {
  return succeeded(call(dispatcher, &document, "resource.import",
                        {{"kind", kind}, {"path", path}, {"name", name}}))
      .value("resource")
      .toObject();
}

// On a platform whose build has no resource store yet, an import is refused
// with the area the worker declares.
void importIsRefusedAsDeclared(Context& context, Dispatcher& dispatcher,
                               Document& document) {
  const QString lut = writeFile(
      QDir(context.workspace()).filePath("declared/grade.cube"), cube(false));
  const QJsonObject error =
      call(dispatcher, &document, "resource.import",
           {{"kind", "lut"}, {"path", lut}, {"name", "Grade"}})
          .value("error")
          .toObject();
  require(error.value("code") == "unsupported_platform" &&
              error.value("details").toObject().value("unavailable_area") ==
                  "resource_store",
          "An import does not name the area this platform lacks");
}

// Probe P-RS-2: each native effect renders from its store copy (absolute,
// read-only, content-addressed) what it renders from the original file.
void storeCopiesRenderAsOriginals(Context& context, Dispatcher& dispatcher,
                                  Document& document) {
  const QString root  = QDir(context.workspace()).filePath("rs2");
  const QString store = QDir(context.workspace()).filePath(ResourceStoreName);
  const QString lut   = writeFile(root + "/swap.cube", cube(true));
  const QJsonObject lutRow =
      importResource(dispatcher, document, "lut", lut, "Swap");
  const QString lutCopy =
      store + '/' + lutRow.value("sha256").toString() + ".cube";
  const QByteArray graded = lutRender(lut);
  require(graded == lutRender(lutCopy), "P-RS-2: the LUT copy renders apart");
  require(graded != lutRender(QString()), "P-RS-2: the LUT changed nothing");
  const QString exr =
      writeFile(root + "/plate.exr", flatExr(4, 4, 0.25f, 0.5f, 2.0f));
  const QJsonObject exrRow =
      importResource(dispatcher, document, "exr_sequence", exr, "Plate");
  const QString exrCopy =
      store + '/' + exrRow.value("sha256").toString() + ".exr";
  const QByteArray plate = exrRender(exr);
  require(plate.count('\0') < plate.size(), "P-RS-2: the EXR rendered empty");
  require(plate == exrRender(exrCopy), "P-RS-2: the EXR copy renders apart");
  const QString cache = root + "/rain";
  writeCache(cache);
  const QJsonObject cacheRow =
      importResource(dispatcher, document, "particle_cache", cache, "Rain");
  const QString cacheCopy = store + '/' + cacheRow.value("sha256").toString();
  require(!particleFrames(cache).isEmpty() &&
              particleFrames(cache) == particleFrames(cacheCopy),
          "P-RS-2: the particle cache copy reads apart");
  std::cerr << "automation-resources-test: P-RS-2 LUT, EXR and particle "
               "cache store copies read as their originals\n";
}

TFxP addEffect(Document& document, const char* type, const char* parameter,
               const QString& path) {
  const TFxP fx = TFx::create(type);
  require(fx, "Cannot create a resource effect");
  setPath(fx, parameter, path);
  document.scene->getXsheet()->getFxDag()->getInternalFxs()->addFx(
      fx.getPointer());
  return fx;
}

void requireInUse(Dispatcher& dispatcher, Document& document,
                  const QJsonObject& row) {
  const QJsonObject listed = succeeded(dispatcher.dispatch(
      {{"id", "resource"},
       {"method", "resource.list"},
       {"params", QJsonObject{{"document_id", document.id},
                              {"resource_id", row.value("resource_id")}}}}));
  const QJsonArray users   = listed.value("resources")
                                 .toArray()
                                 .at(0)
                                 .toObject()
                                 .value("users")
                                 .toArray();
  require(users.size() == 1 &&
              users.at(0).toObject().value("parameter") == "lutFile",
          "resource.list does not name the effect using the resource");
  const QJsonObject removal = call(dispatcher, &document, "resource.remove",
                                   {{"resource_id", row.value("resource_id")}});
  require(removal.value("error").toObject().value("code") == "in_use",
          "resource.remove removed a resource in use");
}

// The package path while a scene is written and its rebase at reopen.
void packagePathsRebase(Context& context, Document& document, const TFxP& fx,
                        const QString& copy, const QString& entry) {
  {
    const AutomationResourcePaths paths(context, *document.scene);
    require(paramValue(fx, "lutFile") == "$scenefolder/resources/" + entry,
            "A saved scene does not name the package copy");
  }
  require(paramValue(fx, "lutFile") == copy,
          "The document kept the package path after the save");
  const QJsonObject manifest{
      {"resources", automationResourceManifest(document, true)}};
  setPath(fx, "lutFile", "$scenefolder/resources/" + entry);
  reopenAutomationResources(context, *document.scene, manifest, QString());
  require(paramValue(fx, "lutFile") == copy,
          "A reopen did not rebase the effect onto the store copy");
  setPath(fx, "lutFile", QDir(context.workspace()).filePath("users/x.cube"));
  require(refusedWith(
              [&] {
                reopenAutomationResources(context, *document.scene, manifest,
                                          QString());
              },
              "invalid_package", QString()),
          "A reopen trusted a path the package does not hold");
  setPath(fx, "lutFile", copy);
}

// Users, in_use, package paths, and the check before every render.
void usersPathsAndVerification(Context& context, Dispatcher& dispatcher,
                               Document& document) {
  const QString store = QDir(context.workspace()).filePath(ResourceStoreName);
  const QString lut   = writeFile(
      QDir(context.workspace()).filePath("users/grade.cube"), cube(false));
  const QJsonObject row =
      importResource(dispatcher, document, "lut", lut, "Grade");
  const QString entry = row.value("sha256").toString() + ".cube";
  const QString copy  = store + '/' + entry;
  const TFxP fx       = addEffect(document, "STD_lut3DBakeFx", "lutFile", copy);
  requireInUse(dispatcher, document, row);
  packagePathsRebase(context, document, fx, copy, entry);
  verifyAutomationResources(document);
  // The store copy is read-only (on Windows its read-only attribute).
  const QFile::Permissions writable = QFile::WriteOwner | QFile::WriteUser |
                                      QFile::WriteGroup | QFile::WriteOther;
  require(!(QFile::permissions(copy) & writable), "A store copy is writable");
  require(QFile::setPermissions(copy, QFile::ReadOwner | QFile::WriteOwner |
                                          QFile::ReadGroup | QFile::ReadOther),
          "Cannot unlock the store copy");
  QByteArray changed = readFile(copy);
  changed.replace("0 0 0", "0 0 1");
  writeFile(copy, changed);
  require(refusedWith([&] { verifyAutomationResources(document); },
                      "fx_preflight_failed", "dependency_changed"),
          "A changed store copy passed the render check");
  document.scene->getXsheet()->getFxDag()->getInternalFxs()->removeFx(
      fx.getPointer());
}

// ---------------------------------------------------------------------------
// Retirement (W7CL-66): the sweep keeps what a holds file or a job manifest
// lists, ignores dead workers, and names what it retires.

QString uuid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }

QString entryNamed(int number) {
  return QString::fromLatin1(
             QCryptographicHash::hash(QByteArray::number(number),
                                      QCryptographicHash::Sha256)
                 .toHex()) +
         ".cube";
}

// A private workspace with a store, the way a worker's looks.
struct SweepFixture final {
  QString workspace;
  QString store;
  QString instance = uuid();
  QString runtime  = "runtime_" + uuid();

  explicit SweepFixture(const Context& context)
      : workspace(QDir(context.workspace()).filePath("retirement-" + uuid())) {
    store = QDir(workspace).filePath(ResourceStoreName);
    require(QDir().mkpath(store), "Cannot make the retirement store");
  }

  QString entry(int number) const {
    const QString name = entryNamed(number);
    writeFile(QDir(store).filePath(name), "entry");
    return name;
  }

  StoreSweep sweep(const QSet<QString>& held) const {
    StoreSweep plan;
    plan.workspace  = workspace;
    plan.store      = store;
    plan.self       = {instance, runtime, held};
    plan.lockWaitMs = 50;
    return plan;
  }

  QStringList retiredFolders() const {
    QStringList names;
    for (const QString& name : QDir(store).entryList(
             QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden))
      if (isRetiredName(name)) names.append(name);
    return names;
  }

  bool has(const QString& name) const {
    return QFileInfo::exists(QDir(store).filePath(name));
  }
};

// A runtime folder of a worker that is alive (its claim held until `claim`
// is released) or dead (its claim left unheld).
QString makeRuntime(const SweepFixture& fixture, OwnershipClaim& claim,
                    bool alive) {
  const QString runtime = "runtime_" + uuid();
  const QString folder  = QDir(fixture.workspace).filePath(runtime);
  require(QDir().mkpath(folder) && claim.acquire(folder),
          "Cannot claim a worker runtime folder");
  if (!alive) claim.release();
  return runtime;
}

void writeHolds(const SweepFixture& fixture, const QString& runtime,
                const QSet<QString>& entries) {
  require(writeWorkerHolds(fixture.store, {uuid(), runtime, entries}),
          "Cannot write a holds file");
}

void writeManifest(const SweepFixture& fixture, const QString& job,
                   const QString& entry, const QString& location) {
  const QJsonObject manifest{
      {"resources",
       QJsonArray{QJsonObject{{"entry", entry}, {"location", location}}}}};
  writeFile(QDir(fixture.workspace)
                .filePath("renders/" + job + "/snapshot/manifest.json"),
            QJsonDocument(manifest).toJson());
}

void retirementNames() {
  const QString entry = entryNamed(1);
  require(isStoreEntryName(entry) && isStoreEntryName(entry.left(64)),
          "A store entry name was not recognized");
  require(!isStoreEntryName(".lock") && !isStoreEntryName(".holds") &&
              !isStoreEntryName(entry + ".x.y") && !isStoreEntryName("notes"),
          "A name outside the store was taken for an entry");
  const QString retired = retiredName(entry);
  require(isRetiredName(retired) && retired != retiredName(entry) &&
              !isRetiredName(entry) && !isRetiredName(".retired-" + entry),
          "A retired name does not follow its pattern");
  QString owner;
  const QString runtime = "runtime_" + uuid();
  require(isStoreStagingName(storeStagingName(runtime), &owner) &&
              owner == runtime &&
              !isStoreStagingName(storeStagingName(QString())) &&
              !isStoreStagingName(entry),
          "A staging name does not name its owner");
}

void retirementReadsEveryHolder(Context& context) {
  const SweepFixture fixture(context);
  OwnershipClaim liveClaim(true), deadClaim(true), goneJobClaim(true);
  const QString live = makeRuntime(fixture, liveClaim, true);
  const QString dead = makeRuntime(fixture, deadClaim, false);
  const QString own = fixture.entry(1), heldByLive = fixture.entry(2),
                heldByDead = fixture.entry(3), heldByJob = fixture.entry(4),
                packaged = fixture.entry(5), heldByGoneJob = fixture.entry(6),
                orphan = fixture.entry(7);
  writeHolds(fixture, live, {heldByLive});
  writeHolds(fixture, dead, {heldByDead});
  writeManifest(fixture, "job_live", heldByJob, "store");
  writeManifest(fixture, "job_package", packaged, "package");
  writeManifest(fixture, "job_gone", heldByGoneJob, "store");
  const QString goneFolder =
      QDir(fixture.workspace).filePath("renders/job_gone");
  require(goneJobClaim.acquire(goneFolder), "Cannot claim a job folder");
  goneJobClaim.release();
  writeFile(QDir(fixture.store).filePath("notes.txt"), "foreign");
  StoreSweep sweep = fixture.sweep({own});
  QStringList planned;
  sweep.beforeRemoval = [&] {
    planned = fixture.retiredFolders();
    return true;
  };
  const StoreSweepResult result = sweepResourceStore(sweep);
  require(result.incomplete.isEmpty() && result.wroteHolds,
          "The sweep did not run");
  QStringList retired = result.retired;
  retired.sort();
  QStringList expected{heldByDead, packaged, heldByGoneJob, orphan};
  expected.sort();
  require(retired == expected,
          "The plan retired other entries than the unheld ones");
  require(
      planned.size() == 4 && !fixture.has(orphan) && !fixture.has(heldByDead),
      "A retired entry kept its name or left no retired folder");
  for (const QString& name : {own, heldByLive, heldByJob, QString("notes.txt")})
    require(fixture.has(name), "The plan retired an entry something holds");
  sweep.beforeRemoval           = nullptr;
  const StoreSweepResult second = sweepResourceStore(sweep);
  require(second.incomplete.isEmpty() && second.retired.isEmpty() &&
              fixture.retiredFolders().isEmpty(),
          "A second sweep left retired folders or retired more");
  require(fixture.has(own) && fixture.has(heldByLive) && fixture.has(heldByJob),
          "The removal touched a held entry");
  require(QDir(fixture.store + "/" + StoreHoldsName)
                  .entryList(QDir::Files)
                  .size() == 2,
          "The holds of a dead worker were kept");
}

void retirementRemovesDeadStaging(Context& context) {
  const SweepFixture fixture(context);
  OwnershipClaim liveClaim(true), deadClaim(true);
  const QString live    = makeRuntime(fixture, liveClaim, true);
  const QString dead    = makeRuntime(fixture, deadClaim, false);
  const QString gone    = "runtime_" + uuid();
  const QString mine    = storeStagingName(fixture.runtime);
  const QString names[] = {storeStagingName(live), storeStagingName(dead),
                           storeStagingName(gone), mine,
                           storeStagingName(QString())};
  for (const QString& name : names)
    require(QDir().mkpath(QDir(fixture.store).filePath(name)),
            "Cannot make a staging folder");
  const QString leftover = ".retired-" + entryNamed(9) + '-' + uuid();
  require(QDir().mkpath(QDir(fixture.store).filePath(leftover)),
          "Cannot make a retired folder");
  const StoreSweepResult result = sweepResourceStore(fixture.sweep({}));
  require(result.incomplete.isEmpty(), "The staging sweep did not run");
  require(fixture.has(names[0]) && !fixture.has(names[1]) &&
              !fixture.has(names[2]) && fixture.has(names[3]) &&
              fixture.has(names[4]),
          "Staging folders were removed by liveness of their owner wrongly");
  require(!fixture.has(leftover), "A retired folder of a crash was kept");
}

void retirementFailsClosed(Context& context) {
  const SweepFixture fixture(context);
  const QString entry = fixture.entry(11);
  const QString holds = QDir(fixture.store).filePath(StoreHoldsName);
  const QString other = QDir(holds).filePath(uuid());
  writeFile(other, "{ not a holds file");
  StoreSweepResult result = sweepResourceStore(fixture.sweep({}));
  require(result.incomplete == "holds_unreadable" && result.retired.isEmpty() &&
              fixture.has(entry),
          "A holds file that cannot be read did not stop the sweep");
  QFile::remove(other);
  writeManifest(fixture, "job_damaged", entry, "store");
  writeFile(QDir(fixture.workspace)
                .filePath("renders/job_damaged/snapshot/"
                          "manifest.json"),
            "{ not a manifest");
  result = sweepResourceStore(fixture.sweep({}));
  require(result.incomplete == "manifest_unreadable" &&
              result.retired.isEmpty() && fixture.has(entry),
          "A manifest that cannot be read did not stop the sweep");
  const StoreLock lock(fixture.store);
  require(lock.held(), "Cannot take the store lock");
  result = sweepResourceStore(fixture.sweep({}));
  require(result.incomplete == "store_busy" && fixture.has(entry),
          "A sweep ran while another held the store lock");
}

void retirementPlan(Context& context) {
  retirementNames();
  retirementReadsEveryHolder(context);
  retirementRemovesDeadStaging(context);
  retirementFailsClosed(context);
  std::cerr << "automation-resources-test: retirement plan holds, ignores dead "
               "workers and fails closed\n";
}

#ifdef _WIN32
// ---------------------------------------------------------------------------
// Windows: the store's file primitives, and the refusal of a redirected name.

// A junction at `path` to the folder `target`, made as mklink /J makes one
// (an unprivileged process may make it, unlike a symbolic link).
void makeJunction(const QString& path, const QString& target) {
  require(QDir().mkpath(path), "Cannot create a junction fixture");
  const QString substitute = "\\??\\" + QDir::toNativeSeparators(target);
  const QString printable  = QDir::toNativeSeparators(target);
  struct Header {
    DWORD tag;
    WORD length;
    WORD reserved;
    WORD substituteOffset;
    WORD substituteLength;
    WORD printOffset;
    WORD printLength;
  };
  static_assert(sizeof(Header) == 16, "REPARSE_DATA_BUFFER mount point header");
  const Header header{IO_REPARSE_TAG_MOUNT_POINT,
                      WORD(8 + (substitute.size() + printable.size() + 2) * 2),
                      0,
                      0,
                      WORD(substitute.size() * 2),
                      WORD((substitute.size() + 1) * 2),
                      WORD(printable.size() * 2)};
  QByteArray data(reinterpret_cast<const char*>(&header), sizeof(header));
  data.append(reinterpret_cast<const char*>(substitute.utf16()),
              substitute.size() * 2);
  data.append(2, '\0');
  data.append(reinterpret_cast<const char*>(printable.utf16()),
              printable.size() * 2);
  data.append(2, '\0');
  const QString native = QDir::toNativeSeparators(path);
  const HANDLE folder  = CreateFileW(
      reinterpret_cast<const wchar_t*>(native.utf16()), GENERIC_WRITE,
      FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
      FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
  require(folder != INVALID_HANDLE_VALUE, "Cannot open a junction fixture");
  DWORD returned  = 0;
  const bool made = DeviceIoControl(folder, FSCTL_SET_REPARSE_POINT,
                                    data.data(), DWORD(data.size()), nullptr, 0,
                                    &returned, nullptr) != FALSE;
  CloseHandle(folder);
  require(made, "Cannot make a junction fixture");
}

// Remove a junction itself, never what it points at.
void removeJunction(const QString& path) {
  const QString native = QDir::toNativeSeparators(path);
  RemoveDirectoryW(reinterpret_cast<const wchar_t*>(native.utf16()));
}

// A symbolic link to a file, where this process may make one (developer mode
// or the privilege); false where it may not.
bool makeFileLink(const QString& path, const QString& target) {
  const QString link = QDir::toNativeSeparators(path);
  const QString to   = QDir::toNativeSeparators(target);
  return CreateSymbolicLinkW(reinterpret_cast<const wchar_t*>(link.utf16()),
                             reinterpret_cast<const wchar_t*>(to.utf16()),
                             SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE) != 0;
}

// The handle primitives: a read-only name and a junction are removed without
// being followed, a copy is exclusive, hashed and read-only, a kind is
// checked, and no folder is made or read through a junction.
void storeFilesOnWindows(Context& context) {
  const QString root   = QDir(context.workspace()).filePath("store-files");
  const QString locked = writeFile(root + "/locked.cube", "locked");
  require(QFile::setPermissions(locked, QFile::ReadOwner),
          "Cannot make a fixture read-only");
  require(StoreFiles::removeName(locked) && !QFileInfo::exists(locked),
          "A read-only store name was not removed");
  const QString target   = writeFile(root + "/target/kept.cube", "kept");
  const QString junction = root + "/junction";
  makeJunction(junction, QFileInfo(target).path());
  StoreFiles::Identity identity;
  require(StoreFiles::isLinkName(junction) &&
              !StoreFiles::regularIdentity(junction + "/kept.cube", &identity),
          "A file was read through a junction");
  require(StoreFiles::removeName(junction) &&
              !StoreFiles::nameTaken(junction) && QFileInfo::exists(target),
          "Removing a junction touched the folder it names");
  StoreFiles::Found found = StoreFiles::Found::Failed;
  {
    // The source stays open, sharing no deletion, until the copies are made.
    const StoreFiles::Handle source = StoreFiles::openEntry(
        target, StoreFiles::Want::File, &found, &identity);
    require(source.valid() && found == StoreFiles::Found::Opened &&
                identity.regular && identity.size == 4,
            "Cannot open a store fixture");
    const QString copy     = root + "/copy.cube";
    const QString sha      = StoreFiles::copyHashed(source.get(), copy, true);
    const QString expected = QString::fromLatin1(
        QCryptographicHash::hash(QByteArray("kept"), QCryptographicHash::Sha256)
            .toHex());
    require(sha == expected && readFile(copy) == "kept" &&
                StoreFiles::sha256Of(copy) == expected,
            "A store copy differs from its source");
    const QFile::Permissions writable = QFile::WriteOwner | QFile::WriteUser |
                                        QFile::WriteGroup | QFile::WriteOther;
    require(!(QFile::permissions(copy) & writable), "A store copy is writable");
    require(
        refusedWith([&] { StoreFiles::copyHashed(source.get(), copy, true); },
                    "io_error", QString()),
        "A store copy replaced an existing name");
  }
  StoreFiles::openEntry(QFileInfo(target).path(), StoreFiles::Want::File,
                        &found);
  require(found == StoreFiles::Found::WrongKind, "A folder opened as a file");
  StoreFiles::openEntry(target, StoreFiles::Want::Folder, &found);
  require(found == StoreFiles::Found::WrongKind, "A file opened as a folder");
  StoreFiles::openEntry(root + "/none.cube", StoreFiles::Want::File, &found);
  require(found == StoreFiles::Found::Missing, "A missing name opened");
  require(
      StoreFiles::makeFolders(root, "made/./deeper") == root + "/made/deeper",
      "Cannot make store folders");
  makeJunction(root + "/redirect", QFileInfo(target).path());
  require(StoreFiles::makeFolders(root, "redirect/inner").isEmpty() &&
              !QFileInfo::exists(QFileInfo(target).path() + "/inner"),
          "A store folder was made through a junction");
  removeJunction(root + "/redirect");
  // A folder goes with everything under it: a read-only store copy, and a
  // junction, which is removed itself and never followed.
  const QString tree = root + "/tree";
  require(!StoreFiles::makeFolders(root, "tree/frames").isEmpty(),
          "Cannot make a store tree fixture");
  {
    const StoreFiles::Handle source =
        StoreFiles::openEntry(target, StoreFiles::Want::File, &found);
    require(source.valid(), "Cannot open a store fixture");
    StoreFiles::copyHashed(source.get(), tree + "/frames/000001.pda", true);
  }
  makeJunction(tree + "/frames/link", QFileInfo(target).path());
  require(StoreFiles::removeName(tree) && !StoreFiles::nameTaken(tree) &&
              QFileInfo::exists(target),
          "A store folder was kept, or a junction in it was followed");
  require(removeApprovedTree(root), "Cannot remove the store-files fixture");
  std::cerr << "automation-resources-test: Windows store names are removed, "
               "copied and walked without following a link\n";
}

// The sweep on Windows. An unheld folder entry with a file open beneath it
// cannot be renamed: it keeps its name and is named in `kept`, every other
// unheld entry is retired all the same, and the next sweep retires it. A
// retired folder whose names pass MAX_PATH, holding read-only store copies,
// is removed.
void retirementOnWindows(Context& context) {
  const SweepFixture fixture(context);
  const QString busy  = entryNamed(21).left(64);
  const QString frame = writeFile(
      QDir(fixture.store).filePath(busy + "/frames/000001.pda"), "frame");
  const QString free = fixture.entry(22);
  {
    QFile reader(frame);
    require(reader.open(QIODevice::ReadOnly), "Cannot hold a store fixture");
    const StoreSweepResult result = sweepResourceStore(fixture.sweep({}));
    require(result.incomplete == "rename_failed" &&
                result.retired == QStringList{free} &&
                result.kept.size() == 1 &&
                result.kept.front().startsWith(busy + " (error ") &&
                fixture.has(busy) && !fixture.has(free) &&
                fixture.retiredFolders().isEmpty(),
            "An entry in use kept the other unheld entries from retirement");
  }
  const QString leftover =
      QDir(fixture.store).filePath(".retired-" + entryNamed(23) + '-' + uuid());
  const QString deep =
      leftover + '/' + QString(64, 'd') + '/' + QString(64, 'e');
  require(QDir().mkpath(deep), "Cannot make a deep retired folder");
  {
    StoreFiles::Found found = StoreFiles::Found::Failed;
    const StoreFiles::Handle source =
        StoreFiles::openEntry(frame, StoreFiles::Want::File, &found);
    require(source.valid(), "Cannot open a store fixture");
    const QString copy = deep + "/000001.pda";
    StoreFiles::copyHashed(source.get(), copy, true);
    require(copy.size() > 259 && StoreFiles::nameTaken(copy),
            "Cannot make a store copy past MAX_PATH");
  }
  const StoreSweepResult later = sweepResourceStore(fixture.sweep({}));
  require(later.incomplete.isEmpty() && later.kept.isEmpty() &&
              later.retired == QStringList{busy} && !fixture.has(busy) &&
              fixture.retiredFolders().isEmpty(),
          "An entry no longer in use, or a retired folder past MAX_PATH, was "
          "kept");
  std::cerr << "automation-resources-test: a Windows sweep retires past an "
               "entry in use and removes names past MAX_PATH\n";
}

// resource.import on Windows: a junction or a file link in the path, a
// respelled path, the wrong kind and a missing name are refused as on the
// other platforms, and Windows' own separator is no alias.
void importRefusesRedirectsOnWindows(Context& context, Dispatcher& dispatcher) {
  const QJsonObject created =
      succeeded(call(dispatcher, nullptr, "scene.create",
                     {{"name", "Redirects"},
                      {"width_px", 32},
                      {"height_px", 32},
                      {"frame_rate", 24}}));
  Document& document =
      context.document(created.value("document_id").toString());
  const QString base   = QDir(context.workspace()).filePath("redirects");
  const QString folder = base + "/real";
  const QString file   = writeFile(folder + "/grade.cube", cube(true));
  writeFile(base + "/dir.cube/x", "x");
  makeJunction(base + "/link", folder);
  const auto refused = [&](const QString& kind, const QString& path,
                           const QString& code, const QString& reason) {
    const QJsonObject error =
        call(dispatcher, &document, "resource.import",
             {{"kind", kind}, {"path", path}, {"name", "Redirected"}})
            .value("error")
            .toObject();
    return error.value("code").toString() == code &&
           (reason.isEmpty() ||
            error.value("details").toObject().value("reason").toString() ==
                reason);
  };
  require(refused("lut", base + "/link/grade.cube", "path_denied", "link"),
          "A junction in a resource path was walked");
  require(refused("lut", folder + "//grade.cube", "path_denied", "alias"),
          "A respelled resource path was accepted");
  require(refused("lut", base + "/dir.cube", "invalid_asset", "not_regular"),
          "A folder was imported as a LUT");
  require(refused("particle_cache", file, "invalid_asset", "not_directory"),
          "A file was imported as a particle cache");
  require(refused("lut", folder + "/none.cube", "not_found", QString()),
          "A missing resource was not reported");
  if (makeFileLink(folder + "/alias.cube", file))
    require(refused("lut", folder + "/alias.cube", "path_denied", "link"),
            "A file link was imported");
  else
    std::cerr << "automation-resources-test: this process may not make a "
                 "symbolic link; the file link refusal is not checked\n";
  const QJsonObject row = importResource(
      dispatcher, document, "lut", QDir::toNativeSeparators(file), "Native");
  require(row.value("frames").toInt() == 1,
          "A path in Windows' own spelling did not import");
  context.removeDocument(document.id);
  retireUnheldResources(context);
  removeJunction(base + "/link");
  std::cerr << "automation-resources-test: Windows refuses junctions, links "
               "and respelled resource paths\n";
}
#endif

}  // namespace

void runAutomationResourceTests(Context& context) {
#ifndef _WIN32
  checkUnaliasedEntry(context.workspace());
#endif
  Dispatcher dispatcher(context);
  const QJsonObject created =
      succeeded(call(dispatcher, nullptr, "scene.create",
                     {{"name", "Resources"},
                      {"width_px", 32},
                      {"height_px", 32},
                      {"frame_rate", 24}}));
  Document& document =
      context.document(created.value("document_id").toString());
  if (unavailableAreas().contains("resource_store")) {
    importIsRefusedAsDeclared(context, dispatcher, document);
    context.removeDocument(document.id);
    std::cerr << "automation-resources-test: PASS (store not built here)\n";
    return;
  }
  storeCopiesRenderAsOriginals(context, dispatcher, document);
  usersPathsAndVerification(context, dispatcher, document);
  context.removeDocument(document.id);
#ifdef _WIN32
  storeFilesOnWindows(context);
  importRefusesRedirectsOnWindows(context, dispatcher);
#endif
  retirementPlan(context);
#ifdef _WIN32
  retirementOnWindows(context);
#endif
  std::cerr << "automation-resources-test: PASS\n";
}

}  // namespace GroundzeroAutomation
