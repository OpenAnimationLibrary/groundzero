#include "automation_resources.h"

#include "automation.h"
#include "automation_dispatch.h"
#include "automation_files.h"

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

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QtEndian>

#include <cstring>
#include <functional>
#include <iostream>
#include <stdexcept>

#ifndef _WIN32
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
#ifndef _WIN32
  require(::chmod(QFile::encodeName(copy).constData(), 0644) == 0,
          "Cannot unlock the store copy");
  QByteArray changed = readFile(copy);
  changed.replace("0 0 0", "0 0 1");
  writeFile(copy, changed);
  require(refusedWith([&] { verifyAutomationResources(document); },
                      "fx_preflight_failed", "dependency_changed"),
          "A changed store copy passed the render check");
#endif
  document.scene->getXsheet()->getFxDag()->getInternalFxs()->removeFx(
      fx.getPointer());
}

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
  storeCopiesRenderAsOriginals(context, dispatcher, document);
  usersPathsAndVerification(context, dispatcher, document);
  context.removeDocument(document.id);
  std::cerr << "automation-resources-test: PASS\n";
}

}  // namespace GroundzeroAutomation
