#include "automation_fx_color.h"

#include "automation.h"
#include "automation_dispatch.h"
#include "automation_fx_parameter_kinds.h"
#include "automation_fx_profile_types.h"
#include "automation_resources.h"

#include "toonz/colormatch.h"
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

#include <array>
#include <cmath>
#include <cstring>
#include <functional>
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

// A scanline EXR of FLOAT channels A, B, G, R whose value at a pixel is
// `value(channel, x, y)`, channel 0 to 3 being A, B, G, R and y counting down
// from the top row.
QByteArray exrWith(int side,
                   const std::function<float(int, int, int)>& value) {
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
  QByteArray blocks, table;
  qint64 offset = header.size() + 8 * side;
  for (int y = 0; y < side; ++y) {
    QByteArray line;
    for (int channel = 0; channel < 4; ++channel)
      for (int x = 0; x < side; ++x)
        line += littleFloat(value(channel, x, y));
    const QByteArray block = littleInts({y, qint32(line.size())}) + line;
    const quint64 little   = qToLittleEndian(quint64(offset));
    table += QByteArray(reinterpret_cast<const char*>(&little), 8);
    offset += block.size();
    blocks += block;
  }
  return header + table + blocks;
}

// A flat EXR: every pixel the same.
QByteArray floatExr(int side, float red, float green, float blue) {
  const std::array<float, 4> flat{1.0f, blue, green, red};
  return exrWith(side, [flat](int channel, int, int) { return flat[channel]; });
}

// An EXR that changes at every pixel, with values below 0 and above 1.
QByteArray gradientExr(int side) {
  return exrWith(side, [side](int channel, int x, int y) {
    const float across = float(x) / float(side);
    const float down   = float(y) / float(side);
    const float values[] = {1.0f, 0.25f + 0.5f * across * down,
                            1.5f * across, 2.0f * down - 0.5f};
    return values[channel];
  });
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

// `side` x `side` pixels of the effect at `bpp` bits per pixel (32, 64 or
// 128), computed in tiles of `step` x `step` pixels and laid out row by row.
QByteArray computeRegion(const TFxP& fx, int side, int bpp, int step) {
  TRenderer renderer(1);
  const auto id = TRenderer::buildRenderId();
  renderer.install(id);
  renderer.declareRenderStart(id);
  renderer.declareFrameStart(0);
  TRenderSettings settings;
  settings.m_bpp = bpp;
  TRasterP model;
  if (bpp == 128)
    model = TRasterFP(1, 1);
  else if (bpp == 64)
    model = TRaster64P(1, 1);
  else
    model = TRaster32P(1, 1);
  const int pixel = model->getPixelSize();
  QByteArray image(side * side * pixel, '\0');
  const int origin = -side / 2;
  for (int y = 0; y < side; y += step)
    for (int x = 0; x < side; x += step) {
      TTile tile;
      TRasterFxP(fx)->allocateAndCompute(
          tile, TPointD(origin + x, origin + y), TDimension(step, step), model,
          0, settings);
      TRasterP raster = tile.getRaster();
      require(bool(raster), "A tiling probe returned no tile");
      raster->lock();
      for (int row = 0; row < step; ++row)
        std::memcpy(image.data() + ((y + row) * side + x) * pixel,
                    raster->getRawData(0, row), step * pixel);
      raster->unlock();
    }
  return image;
}

// W7CL-49: the colour effects give the same pixels however a frame is tiled.
// Each effect computes an 8 x 8 region as one tile and as 64 one-pixel tiles,
// at 8, 16 and float bits per channel, and the pixels must be identical.
void tilingProbes(Context& context, Dispatcher& dispatcher, Document& document) {
  const QString root = QDir(context.workspace()).filePath("tiling-probes");
  const auto import  = [&](const QString& kind, const QString& path) {
    return succeeded(call(dispatcher, &document, "resource.import",
                          {{"kind", kind},
                           {"path", path},
                           {"name", QFileInfo(path).baseName()}}))
        .value("resource")
        .toObject();
  };
  constexpr int side = 8;
  const QJsonObject exr = import(
      "exr_sequence", writeFile(root + "/gradient.exr", gradientExr(side)));
  const QJsonObject lut =
      import("lut", writeFile(root + "/identity.cube", identityCube()));
  const TFxP aov = TFx::create("STD_openExrAovFx");
  setPath(aov, "exrFile", storeCopy(context, exr, ".exr"));
  const TFxP graded = TFx::create("STD_lut3DBakeFx");
  require(graded->connect("Source", aov.getPointer()),
          "Cannot connect the LUT tiling probe");
  setPath(graded, "lutFile", storeCopy(context, lut, ".cube"));
  ColorMatch::Profile profile;
  profile.source.mean       = {{0.4, 0.5, 0.6}};
  profile.source.deviation  = {{0.2, 0.2, 0.2}};
  profile.reference.mean    = {{0.5, 0.45, 0.4}};
  profile.reference.deviation = {{0.25, 0.3, 0.2}};
  const TFxP match = TFx::create("STD_referenceColorMatchFx");
  require(match->connect("Source", aov.getPointer()),
          "Cannot connect the colour match tiling probe");
  auto* text = dynamic_cast<TStringParam*>(match->getParams()->getParam("profile"));
  require(text, "The colour match effect lacks its profile parameter");
  text->setValue(ColorMatch::serialize(profile).toStdWString());
  const struct {
    const char* name;
    TFxP fx;
  } probes[] = {{"STD_openExrAovFx", aov},
                {"STD_lut3DBakeFx", graded},
                {"STD_referenceColorMatchFx", match}};
  for (const auto& probe : probes)
    for (const int bpp : {32, 64, 128}) {
      const QByteArray whole  = computeRegion(probe.fx, side, bpp, side);
      const QByteArray pixels = computeRegion(probe.fx, side, bpp, 1);
      require(whole == pixels,
              std::string(probe.name) + " at " + std::to_string(bpp) +
                  " bits per pixel gives different pixels in one tile and in "
                  "one-pixel tiles");
    }
  std::cerr << "automation-fx-color-test: the three colour effects tile "
               "independently at 32, 64 and 128 bits per pixel\n";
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
  tilingProbes(context, dispatcher, document);
  context.removeDocument(document.id);
  std::cerr << "automation-fx-color-test: PASS\n";
}

}  // namespace GroundzeroAutomation
