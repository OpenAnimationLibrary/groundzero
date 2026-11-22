#include "automation_fx_color.h"

#include "automation.h"
#include "automation_dispatch.h"
#include "automation_fx_parameter_kinds.h"
#include "automation_fx_profile_types.h"
#include "automation_resources.h"

#include "tfxutil.h"
#include "tnotanimatableparam.h"
#include "tparamcontainer.h"
#include "trasterfx.h"
#include "trenderer.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QtEndian>

#include <cmath>
#include <cstring>
#include <iostream>
#include <stdexcept>

// The colour family of slice S8 (contract w8-colour): probes P-CO-1 (HDR
// through the AOV kept in float) and P-CO-2 (a LUT on HDR input clips at 1, an
// identity LUT keeps its input), and the resource_ref kind.

namespace GroundzeroAutomation {
namespace {

void require(bool value, const std::string& message) {
  if (!value) throw std::runtime_error(message);
}

QString writeFile(const QString& path, const QByteArray& bytes) {
  QDir().mkpath(QFileInfo(path).path());
  QFile file(path);
  require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(),
          "Cannot write a colour fixture");
  return path;
}

QByteArray identityCube() {
  QByteArray text = "LUT_3D_SIZE 2\n";
  for (int blue = 0; blue < 2; ++blue)
    for (int green = 0; green < 2; ++green)
      for (int red = 0; red < 2; ++red)
        text += QByteArray::number(red) + ' ' + QByteArray::number(green) +
                ' ' + QByteArray::number(blue) + '\n';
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

// A flat scanline EXR of FLOAT channels A, B, G, R, every pixel the same.
QByteArray floatExr(int side, float red, float green, float blue) {
  QByteArray channels;
  for (const char* name : {"A", "B", "G", "R"})
    channels += QByteArray(name) + '\0' + littleInts({2}) +
                QByteArray(4, '\0') + littleInts({1, 1});
  channels += '\0';
  const QByteArray box = littleInts({0, 0, side - 1, side - 1});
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
  for (float value : {1.0f, blue, green, red})
    for (int x = 0; x < side; ++x) line += littleFloat(value);
  QByteArray blocks, table;
  qint64 offset = header.size() + 8 * side;
  for (int y = 0; y < side; ++y) {
    const QByteArray block = littleInts({y, qint32(line.size())}) + line;
    const quint64 little   = qToLittleEndian(quint64(offset));
    table += QByteArray(reinterpret_cast<const char*>(&little), 8);
    offset += block.size();
    blocks += block;
  }
  return header + table + blocks;
}

void setPath(const TFxP& fx, const char* parameter, const QString& path) {
  auto* param =
      dynamic_cast<TStringParam*>(fx->getParams()->getParam(parameter));
  require(param, "An effect lacks its file parameter");
  param->setValue(path.toStdWString());
}

// The centre pixel of a 128-bit tile the effect computes.
TPixelF centre(const TFxP& fx) {
  TRenderer renderer(1);
  const auto id = TRenderer::buildRenderId();
  renderer.install(id);
  renderer.declareRenderStart(id);
  renderer.declareFrameStart(0);
  TRenderSettings settings;
  settings.m_bpp = 128;
  TTile tile;
  TRasterFxP(fx)->allocateAndCompute(tile, TPointD(-2, -2), TDimension(4, 4),
                                     TRasterFP(1, 1), 0, settings);
  TRasterFP raster = tile.getRaster();
  require(bool(raster), "A probe render returned no float tile");
  return raster->pixels(2)[2];
}

QJsonObject call(Dispatcher& dispatcher, Document* document,
                 const QString& method, QJsonObject params) {
  static int sequence = 0;
  if (document) {
    params.insert("document_id", document->id);
    params.insert("expected_revision", document->revisionText());
  }
  params.insert("operation_id", "color-test-" + QString::number(++sequence));
  return dispatcher.dispatch(
      {{"id", "color"}, {"method", method}, {"params", params}});
}

QJsonObject succeeded(const QJsonObject& response) {
  if (!response.contains("result"))
    throw std::runtime_error("A colour call failed: " +
                             QJsonDocument(response).toJson().toStdString());
  return response.value("result").toObject();
}

QString storeCopy(Context& context, const QJsonObject& row,
                  const QString& suffix) {
  return QDir(context.workspace())
      .filePath(QString(ResourceStoreName) + '/' +
                row.value("sha256").toString() + suffix);
}

// P-CO-1 and P-CO-2 on the store copies the effects read.
void hdrProbes(Context& context, Dispatcher& dispatcher, Document& document) {
  const QString root = QDir(context.workspace()).filePath("color-probes");
  const auto import  = [&](const QString& kind, const QString& path) {
    return succeeded(call(dispatcher, &document, "resource.import",
                          {{"kind", kind},
                           {"path", path},
                           {"name", QFileInfo(path).baseName()}}))
        .value("resource")
        .toObject();
  };
  const QJsonObject exr =
      import("exr_sequence",
             writeFile(root + "/hdr.exr", floatExr(4, 2.0f, 0.5f, 0.25f)));
  const QJsonObject lut =
      import("lut", writeFile(root + "/identity.cube", identityCube()));
  const TFxP aov = TFx::create("STD_openExrAovFx");
  setPath(aov, "exrFile", storeCopy(context, exr, ".exr"));
  const TPixelF hdr = centre(aov);
  require(hdr.r > 1.0f, "P-CO-1: the AOV clipped an HDR value in float (" +
                            std::to_string(hdr.r) + ")");
  const TFxP graded = TFx::create("STD_lut3DBakeFx");
  require(graded->connect("Source", aov.getPointer()),
          "Cannot connect the LUT probe");
  setPath(graded, "lutFile", storeCopy(context, lut, ".cube"));
  const TPixelF clipped = centre(graded);
  require(clipped.r == 1.0f && std::fabs(clipped.g - hdr.g) < 1e-6f,
          "P-CO-2: a LUT on HDR input does not clip at 1 (" +
              std::to_string(clipped.r) + ")");
  const TFxP card  = TFxUtil::makeColorCard(TPixel32(200, 100, 50));
  const TFxP plain = TFx::create("STD_lut3DBakeFx");
  require(plain->connect("Source", card.getPointer()),
          "Cannot connect the identity probe");
  setPath(plain, "lutFile", storeCopy(context, lut, ".cube"));
  const TPixelF in = centre(card), out = centre(plain);
  require(std::fabs(in.r - out.r) <= 1.0f / 255 &&
              std::fabs(in.g - out.g) <= 1.0f / 255 &&
              std::fabs(in.b - out.b) <= 1.0f / 255,
          "P-CO-2: an identity LUT changed its input by more than one code "
          "value");
  std::cerr << "automation-fx-color-test: P-CO-1 HDR kept (" << hdr.r
            << "), P-CO-2 clipped at 1, identity within one code value\n";
}

// The three colour types are rows; their file, selection and profile
// parameters take the named kinds, never a TStringParam's default kind.
void namedKinds() {
  const struct {
    const char* type;
    const char* parameter;
    const char* kind;
  } rows[] = {{"STD_lut3DBakeFx", "lutFile", "resource_ref"},
              {"STD_openExrAovFx", "exrFile", "resource_ref"},
              {"STD_openExrAovFx", "layer", "exr_selection"},
              {"STD_openExrAovFx", "slot3Layer", "exr_selection"},
              {"STD_referenceColorMatchFx", "profile", "color_match_profile"}};
  for (const auto& row : rows) {
    const AutomationFxTypeProfile* profile =
        findAutomationFxTypeProfile(row.type);
    require(profile, std::string(row.type) + " is not admitted");
    const TFxP fx                         = TFx::create(row.type);
    const AutomationFxParameterKind* kind = automationFxParameterKind(
        profile, row.parameter, fx->getParams()->getParam(row.parameter));
    require(
        kind && std::string(kind->id) == row.kind,
        std::string(row.type) + "/" + row.parameter + " is not " + row.kind);
  }
}

}  // namespace

void runAutomationFxColorTests(Context& context) {
  namedKinds();
  Dispatcher dispatcher(context);
  const QJsonObject created =
      succeeded(call(dispatcher, nullptr, "scene.create",
                     {{"name", "Colour"},
                      {"width_px", 32},
                      {"height_px", 32},
                      {"frame_rate", 24}}));
  Document& document =
      context.document(created.value("document_id").toString());
  hdrProbes(context, dispatcher, document);
  context.removeDocument(document.id);
  std::cerr << "automation-fx-color-test: PASS\n";
}

}  // namespace GroundzeroAutomation
