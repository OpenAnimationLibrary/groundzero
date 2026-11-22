#include "automation_fx_color.h"

#include "automation_compare.h"
#include "automation_resources.h"
#include "automation_scene_shared.h"
#include "automation_shared_parse.h"

#include "../toonzlib/exrlevelsource.h"
#include "tfx.h"
#include "tnotanimatableparam.h"
#include "tparamcontainer.h"
#include "traster.h"
#include "toonz/colormatch.h"

#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QRectF>

#include <algorithm>
#include <cmath>

namespace GroundzeroAutomation {
namespace {

constexpr int kAnalysisSide = 1024;

QString textParam(TFx* fx, const char* name) {
  auto* param = dynamic_cast<TStringParam*>(fx->getParams()->getParam(name));
  return param ? QString::fromStdWString(param->getValue()) : QString();
}

int enumParam(TFx* fx, const char* name) {
  auto* param = dynamic_cast<TIntEnumParam*>(fx->getParams()->getParam(name));
  return param ? param->getValue() : 0;
}

int intParam(TFx* fx, const char* name) {
  auto* param = dynamic_cast<TIntParam*>(fx->getParams()->getParam(name));
  return param ? param->getValue() : 0;
}

QString outputModeName(int mode) {
  static const char* const names[] = {"layer", "single_channel", "false_color",
                                      "custom_rgba", "composite"};
  return mode >= 0 && mode < 5 ? names[mode] : QString("unknown");
}

// --- helper side: decoding and statistics ------------------------------------

[[noreturn]] void helperRejects(const QString& message) {
  throw Error("rejected", message.left(400));
}

QImage floatToImage(const TRasterP& raster) {
  TRasterFP pixels = raster;
  if (!pixels) helperRejects("The EXR sample did not decode to float pixels.");
  QImage image(pixels->getLx(), pixels->getLy(), QImage::Format_ARGB32);
  pixels->lock();
  const auto clamp = [](float value) {
    return int(std::lround(std::clamp(double(value), 0.0, 1.0) * 255));
  };
  for (int y = 0; y < pixels->getLy(); ++y) {
    const TPixelF* row = pixels->pixels(pixels->getLy() - 1 - y);
    for (int x = 0; x < pixels->getLx(); ++x)
      image.setPixel(x, y,
                     qRgba(clamp(row[x].r), clamp(row[x].g), clamp(row[x].b),
                           clamp(row[x].m)));
  }
  pixels->unlock();
  return image;
}

// A sample at most 1024 a side; *scaled says whether it was larger.
QImage loadSample(const QString& path, bool* scaled) {
  QImage image;
  if (QFileInfo(path).suffix().compare("exr", Qt::CaseInsensitive) == 0) {
    const TRasterImageP decoded =
        ExrLevelSource::load(TFilePath(path.toStdWString()), {}, 1.0);
    image = decoded ? floatToImage(decoded->getRaster()) : QImage();
  } else {
    QImageReader reader(path);
    reader.setAutoTransform(true);
    if (!reader.size().isValid())
      helperRejects("The sample cannot be decoded.");
    image = reader.read();
  }
  if (image.isNull()) helperRejects("The sample cannot be decoded.");
  *scaled = image.width() > kAnalysisSide || image.height() > kAnalysisSide;
  if (*scaled)
    image = image.scaled(kAnalysisSide, kAnalysisSide, Qt::KeepAspectRatio,
                         Qt::SmoothTransformation);
  return image;
}

QRectF cropOf(const QString& kind) {
  const QStringList parts = kind.mid(QString("color_stats:").size()).split(',');
  if (parts.size() != 4) helperRejects("The sample crop is malformed.");
  return QRectF(parts[0].toDouble(), parts[1].toDouble(), parts[2].toDouble(),
                parts[3].toDouble());
}

QJsonArray triple(const ColorMatch::Color& color) {
  return QJsonArray{color[0], color[1], color[2]};
}

}  // namespace

QJsonObject colorStatsSummary(Context& context, const QString& kind) {
  const QDir input(QDir(context.workspace()).filePath("input"));
  const QFileInfoList samples = input.entryInfoList({"sample.*"}, QDir::Files);
  const QFileInfoList masks   = input.entryInfoList({"mask.*"}, QDir::Files);
  if (samples.size() != 1) helperRejects("The colour sample is missing.");
  bool scaled        = false;
  const QImage image = loadSample(samples.first().filePath(), &scaled);
  QImage mask;
  if (!masks.isEmpty()) {
    bool maskScaled = false;
    mask            = loadSample(masks.first().filePath(), &maskScaled)
                          .scaled(image.size(), Qt::IgnoreAspectRatio,
                                  Qt::SmoothTransformation);
  }
  ColorMatch::Statistics statistics;
  QString error;
  if (!ColorMatch::analyze(image, mask, cropOf(kind), statistics, error))
    helperRejects(error);
  return {{"mean", triple(statistics.mean)},
          {"deviation", triple(statistics.deviation)},
          {"digest", ColorMatch::sampleDigest(image)},
          {"scaled", scaled},
          {"width", image.width()},
          {"height", image.height()}};
}

QJsonObject automationColorProvenance(TFx* effect, int start, int end,
                                      int step) {
  const std::string type = effect->getFxType();
  if (type == "STD_lut3DBakeFx")
    return {
        {"resource", automationResourceReadBack(textParam(effect, "lutFile"))}};
  if (type != "STD_openExrAovFx") return {};
  const QString path = textParam(effect, "exrFile");
  const int offset   = intParam(effect, "frameOffset");
  QJsonObject frames{{"first", start + offset},
                     {"last", start + offset + (end - start) / step * step},
                     {"step", step}};
  if (automationResourceFramesAt(path).empty()) frames = {{"single", true}};
  return {
      {"interpretation",
       enumParam(effect, "interpretation") == 1 ? "raw_data" : "scene_linear"},
      {"output_mode", outputModeName(enumParam(effect, "outputMode"))},
      {"resource", automationResourceReadBack(path)},
      {"resource_frames", frames}};
}

namespace {

// --- color.match.analyze -----------------------------------------------------

struct Sample final {
  QList<QPair<QString, QString>> inputs;
  QString name;
  QRectF crop{0, 0, 1, 1};
};

QString imageEntry(Context& context, Document& document, const QString& id,
                   const char* field) {
  const Resource* resource = automationDocumentResource(document, id);
  if (!resource || resource->kind != "reference_image")
    throw Error("invalid_handle",
                "The sample names no reference_image resource of this "
                "document.",
                {{"field", field}, {"resource_id", id}});
  const QString path = automationResourcePath(document, *resource);
  if (!automationResourcePathAdmitted(path, "reference_image"))
    throw Error("invalid_asset", "The resource's store copy is not verified.",
                {{"cause", "changed"}, {"resource_id", id}});
  Q_UNUSED(context);
  return path;
}

QString frameFile(Context& context, Document& document, const QString& job,
                  int frame) {
  for (const RenderFrameRef& ref : completedRenderFrames(context, job)) {
    if (ref.frame != frame) continue;
    if (ref.documentId != document.id)
      throw Error("invalid_params", "The render job rendered another document.",
                  {{"job_id", job}});
    if (ref.profile != "rgba8-png")
      throw Error("unsupported_artifact_kind",
                  "Only 8-bit PNG render frames are colour samples.",
                  {{"job_id", job}, {"profile", ref.profile}});
    return ref.path;
  }
  throw Error("frame_mismatch", "The job did not render this frame.",
              {{"job_id", job}, {"frame", frame}});
}

QRectF cropParam(const QJsonObject& side, const char* field) {
  if (!side.contains("crop")) return {0, 0, 1, 1};
  const QJsonObject crop = side.value("crop").toObject();
  const QRectF rect(crop.value("left").toDouble(), crop.value("top").toDouble(),
                    crop.value("width").toDouble(),
                    crop.value("height").toDouble());
  if (rect.right() > 1.0000001 || rect.bottom() > 1.0000001)
    throw Error("invalid_params", "A crop lies inside the unit square.",
                {{"field", QString(field) + ".crop"}});
  return rect;
}

Sample sampleParam(Context& context, Document& document,
                   const QJsonObject& params, const char* field) {
  const QJsonObject side = params.value(field).toObject();
  const bool resource    = side.contains("resource_id");
  const bool job         = side.contains("job_id") || side.contains("frame");
  if (resource == job ||
      (job && !(side.contains("job_id") && side.contains("frame"))))
    throw Error("invalid_params",
                "A sample names resource_id, or job_id with frame.",
                {{"field", field}});
  Sample sample;
  QString path;
  if (resource) {
    const QString id = side.value("resource_id").toString();
    path             = imageEntry(context, document, id, field);
    sample.name      = automationDocumentResource(document, id)->name;
  } else {
    const QString id = side.value("job_id").toString();
    const int frame  = side.value("frame").toInt();
    path             = frameFile(context, document, id, frame);
    sample.name      = QString("%1 frame %2").arg(id).arg(frame);
  }
  sample.inputs.append({"sample." + QFileInfo(path).suffix(), path});
  if (side.contains("mask_resource_id")) {
    const QString mask = imageEntry(
        context, document, side.value("mask_resource_id").toString(), field);
    sample.inputs.append({"mask." + QFileInfo(mask).suffix(), mask});
  }
  sample.crop = cropParam(side, field);
  return sample;
}

QString statsKind(const QRectF& crop) {
  return QString("color_stats:%1,%2,%3,%4")
      .arg(crop.left(), 0, 'g', 17)
      .arg(crop.top(), 0, 'g', 17)
      .arg(crop.width(), 0, 'g', 17)
      .arg(crop.height(), 0, 'g', 17);
}

ColorMatch::Statistics statisticsOf(const QJsonObject& summary) {
  ColorMatch::Statistics statistics;
  for (int channel = 0; channel < 3; ++channel) {
    statistics.mean[channel] =
        summary.value("mean").toArray().at(channel).toDouble();
    statistics.deviation[channel] =
        summary.value("deviation").toArray().at(channel).toDouble();
  }
  return statistics;
}

QJsonObject statisticsJson(const QJsonObject& summary) {
  return {{"mean", summary.value("mean")},
          {"deviation", summary.value("deviation")},
          {"width", summary.value("width")},
          {"height", summary.value("height")}};
}

QJsonValue analyzeColorMatch(Context& context, const QJsonObject& params) {
  Document& document  = context.document(requiredString(params, "document_id"));
  const Sample source = sampleParam(context, document, params, "source");
  const Sample reference = sampleParam(context, document, params, "reference");
  const QJsonObject sourceStats =
      parseHelperInputs(context, statsKind(source.crop), source.inputs);
  const QJsonObject referenceStats =
      parseHelperInputs(context, statsKind(reference.crop), reference.inputs);
  ColorMatch::Profile profile;
  profile.source            = statisticsOf(sourceStats);
  profile.reference         = statisticsOf(referenceStats);
  profile.sourceCrop        = source.crop;
  profile.referenceCrop     = reference.crop;
  profile.sampleNames[0]    = source.name;
  profile.sampleNames[1]    = reference.name;
  profile.sampleDigests[0]  = sourceStats.value("digest").toString();
  profile.sampleDigests[1]  = referenceStats.value("digest").toString();
  profile.preserveLightness = params.value("preserve_lightness").toBool(true);
  profile.strength          = params.value("strength").toDouble(1);
  return QJsonObject{{"profile", ColorMatch::serialize(profile)},
                     {"source_statistics", statisticsJson(sourceStats)},
                     {"reference_statistics", statisticsJson(referenceStats)},
                     {"sample_digests", QJsonArray{profile.sampleDigests[0],
                                                   profile.sampleDigests[1]}},
                     {"scaled", sourceStats.value("scaled").toBool() ||
                                    referenceStats.value("scaled").toBool()},
                     {"revision", document.revisionText()}};
}

QJsonObject sampleSchema() {
  const QJsonObject unit{{"type", "number"}, {"minimum", 0}, {"maximum", 1}};
  const QJsonObject extent{
      {"type", "number"}, {"minimum", 0.001}, {"maximum", 1}};
  const QJsonObject resource{{"type", "string"},
                             {"pattern", "^res_[0-9a-f]{32}$"}};
  return {
      {"type", "object"},
      {"additionalProperties", false},
      {"properties",
       QJsonObject{
           {"resource_id", resource},
           {"job_id",
            QJsonObject{
                {"type", "string"}, {"minLength", 1}, {"maxLength", 128}}},
           {"frame", SceneShared::integerSchema(0, 1000000)},
           {"mask_resource_id", resource},
           {"crop", QJsonObject{{"type", "object"},
                                {"additionalProperties", false},
                                {"properties", QJsonObject{{"left", unit},
                                                           {"top", unit},
                                                           {"width", extent},
                                                           {"height", extent}}},
                                {"required", QJsonArray{"left", "top", "width",
                                                        "height"}}}}}}};
}

}  // namespace

QJsonArray colorOperations() {
  const QJsonObject handle{
      {"type", "string"}, {"minLength", 1}, {"maxLength", 128}};
  QJsonArray catalog;
  catalog.append(operation(
      "color.match.analyze",
      "Build a reference colour match profile from a source and a reference "
      "sample, each a reference_image resource or a frame of a completed "
      "PNG render job, with optional mask and crop. Returns the profile "
      "text to set on STD_referenceColorMatchFx.",
      {{"document_id", handle},
       {"source", sampleSchema()},
       {"reference", sampleSchema()},
       {"strength",
        QJsonObject{{"type", "number"}, {"minimum", 0}, {"maximum", 1}}},
       {"preserve_lightness", QJsonObject{{"type", "boolean"}}}},
      {"document_id", "source", "reference"}));
  return catalog;
}

QJsonValue executeColor(Context& context, const QString& method,
                        const QJsonObject& params) {
  if (method == "color.match.analyze")
    return analyzeColorMatch(context, params);
  throw Error("unknown_method", "Unknown colour operation: " + method);
}

}  // namespace GroundzeroAutomation
