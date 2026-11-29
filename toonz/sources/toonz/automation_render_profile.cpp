#include "automation_render_profile.h"

#include "automation.h"

#include "toonz/boardsettings.h"
#include "toonz/sceneproperties.h"
#include "toonz/toonzscene.h"
#include "toonz/txsheet.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshsoundcolumn.h"
#include "toutputproperties.h"
#include "trasterfx.h"

#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <map>

namespace GroundzeroAutomation {

namespace {

constexpr qint64 MiB = 1024 * 1024;

const ProfileInfo Profiles[] = {
    {RenderProfile::Rgba8Png, "rgba8-png", "png", 32, 4, 20 * MiB, "uint8",
     "straight", false, false, "png", "image", "image/png", 8},
    {RenderProfile::Opaque8Mp4, "opaque8-mp4", "mp4", 32, 4, 0, "uint8",
     "opaque", true, false, "mp4", "movie", "video/mp4", 8},
    {RenderProfile::RgbaHalfExr, "rgba-half-exr", "exr", 128, 8, 40 * MiB,
     "half", "premultiplied", false, true, "exr", "exr", "image/x-exr", 16},
    {RenderProfile::RgbaFloatExr, "rgba-float-exr", "exr", 128, 16, 72 * MiB,
     "float", "premultiplied", false, true, "exr", "exr", "image/x-exr", 32},
    {RenderProfile::Rgba16Png, "rgba16-png", "png", 64, 8, 40 * MiB, "uint16",
     "straight", false, false, "png", "png16", "image/png", 16},
    {RenderProfile::Rgba16Tiff, "rgba16-tiff", "tif", 64, 8, 40 * MiB,
     "uint16", "premultiplied", false, false, "tiff", "tiff16", "image/tiff",
     16}};

// OpenEXR's numbers for the two compressions the profiles write and the lines
// each stores per chunk.
constexpr int ExrMagic       = 20000630;
constexpr int ExrNone        = 0;
constexpr int ExrZip         = 3;
constexpr int ExrHeaderLimit = 65536;

QJsonObject omission(const QString& setting, const QJsonValue& scene) {
  return {{"setting", setting}, {"scene", scene}};
}

QString fieldText(int field) {
  return field == TRenderSettings::OddField ? "odd" : "even";
}

QString aspectText(int mode) {
  static const char* modes[] = {"none", "letterbox", "crop"};
  return mode >= 0 && mode <= 2 ? modes[mode] : "none";
}

void addInherent(std::vector<Conversion>& result, RenderProfile profile) {
  QStringList kinds;
  switch (profile) {
  case RenderProfile::Rgba8Png:
  case RenderProfile::Rgba16Png:
    // The writers store straight alpha: each premultiplied channel divided by
    // the alpha and rounded to the nearest step (depremultRounded).
    kinds = QStringList{"depremultiply_rounding"};
    break;
  case RenderProfile::Opaque8Mp4:
    kinds = QStringList{"yuv420_subsampling", "lossy_video_codec",
                        "alpha_flattened_black"};
    break;
  case RenderProfile::RgbaHalfExr:
    kinds = QStringList{"half_float_range"};
    break;
  case RenderProfile::RgbaFloatExr:
  case RenderProfile::Rgba16Tiff:
    break;
  }
  for (const QString& kind : kinds) {
    Conversion conversion;
    conversion.kind = kind;
    result.push_back(conversion);
  }
}

Conversion avoidable(const QString& kind, const QStringList& accepted) {
  Conversion conversion;
  conversion.kind      = kind;
  conversion.avoidable = true;
  conversion.accepted  = accepted.contains(kind);
  return conversion;
}

class ExrHeaderReader final {
public:
  explicit ExrHeaderReader(const QByteArray& data) : m_data(data) {}

  qint64 position = 0;

  QByteArray take(qint64 count) {
    if (count < 0 || position + count > m_data.size())
      fail("The EXR file is truncated.");
    const QByteArray chunk = m_data.mid(position, count);
    position += count;
    return chunk;
  }

  qint32 int32() {
    return qFromLittleEndian<qint32>(
        reinterpret_cast<const uchar*>(take(4).constData()));
  }

  quint64 uint64() {
    return qFromLittleEndian<quint64>(
        reinterpret_cast<const uchar*>(take(8).constData()));
  }

  QByteArray text() {
    const int end = m_data.indexOf('\0', position);
    if (end < 0 || end - position > 255) fail("An EXR name is malformed.");
    const QByteArray value = m_data.mid(position, end - position);
    position               = end + 1;
    return value;
  }

  [[noreturn]] static void fail(const QString& message) {
    throw Error("invalid_artifact", message);
  }

private:
  const QByteArray& m_data;
};

void readChannels(const QByteArray& value, ExrFacts& facts) {
  ExrHeaderReader reader(value);
  QStringList types;
  for (QByteArray name = reader.text(); !name.isEmpty(); name = reader.text()) {
    const qint32 type = reader.int32();
    reader.take(4);
    const qint32 xSampling = reader.int32();
    const qint32 ySampling = reader.int32();
    if ((type != 1 && type != 2) || xSampling != 1 || ySampling != 1)
      ExrHeaderReader::fail("An EXR channel has an unexpected sample form.");
    facts.channels.append(QString::fromLatin1(name));
    types.append(type == 1 ? "half" : "float");
  }
  types.removeDuplicates();
  if (types.size() != 1)
    ExrHeaderReader::fail("The EXR channels do not share one sample type.");
  facts.sample = types.first();
}

void readWindow(const QByteArray& value, ExrFacts& facts) {
  if (value.size() != 16) ExrHeaderReader::fail("The EXR window is malformed.");
  ExrHeaderReader reader(value);
  const qint32 x0 = reader.int32(), y0 = reader.int32();
  const qint32 x1 = reader.int32(), y1 = reader.int32();
  if (x0 != 0 || y0 != 0 || x1 < x0 || y1 < y0 || x1 >= 65536 || y1 >= 65536)
    ExrHeaderReader::fail("The EXR data window is not the whole frame.");
  facts.width  = x1 + 1;
  facts.height = y1 + 1;
}

void readChunks(ExrHeaderReader& reader, const ExrFacts& facts, qint64 size) {
  const int lines  = facts.compression == ExrZip ? 16 : 1;
  const int chunks = (facts.height + lines - 1) / lines;
  std::vector<quint64> offsets;
  for (int index = 0; index < chunks; ++index)
    offsets.push_back(reader.uint64());
  qint64 expected = reader.position;
  for (int index = 0; index < chunks; ++index) {
    if (offsets[index] != quint64(expected))
      ExrHeaderReader::fail("The EXR line offset table is inconsistent.");
    reader.position    = expected;
    const qint32 y     = reader.int32();
    const qint32 bytes = reader.int32();
    if (y != index * lines || bytes <= 0)
      ExrHeaderReader::fail("An EXR chunk is out of place.");
    reader.take(bytes);
    expected = reader.position;
  }
  if (expected != size)
    ExrHeaderReader::fail("The EXR file has bytes after its last chunk.");
}

}  // namespace

const ProfileInfo& profileInfo(RenderProfile profile) {
  for (const ProfileInfo& info : Profiles)
    if (info.id == profile) return info;
  throw Error("internal_error", "Unknown render profile.");
}

RenderProfile profileFromText(const QString& text) {
  for (const ProfileInfo& info : Profiles)
    if (text == info.name) return info.id;
  throw Error("invalid_params", "Unknown render profile.",
              {{"profile", text},
               {"profiles", QJsonArray::fromStringList(profileNames())}});
}

QStringList profileNames() {
  QStringList names;
  for (const ProfileInfo& info : Profiles) names.append(info.name);
  return names;
}

bool profileIsSequence(RenderProfile profile) {
  return !profileInfo(profile).movie;
}

SceneOutputFacts readSceneOutputFacts(ToonzScene& scene) {
  TOutputProperties& output     = *scene.getProperties()->getOutputProperties();
  const TRenderSettings& stored = output.getRenderSettings();
  SceneOutputFacts facts;
  facts.bpp          = stored.m_bpp;
  facts.linear       = stored.m_linearColorSpace;
  facts.gamma        = stored.m_colorSpaceGamma;
  facts.renderGamma  = stored.m_gamma;
  facts.stretchFrom  = stored.m_timeStretchFrom;
  facts.stretchTo    = stored.m_timeStretchTo;
  facts.shrink       = stored.m_shrinkX;
  facts.field        = stored.m_fieldPrevalence;
  facts.stereoscopic = stored.m_stereoscopic;
  facts.multimedia   = output.getMultimediaRendering();
  facts.clapperboard =
      output.getBoardSettings() && output.getBoardSettings()->isActive();
  facts.aspectMode  = output.getAspectMode();
  facts.aspectRatio = output.getAspectRatio();
  TXsheet* sheet    = scene.getXsheet();
  for (int index = 0; index < sheet->getColumnCount(); ++index) {
    TXshColumn* column = sheet->getColumn(index);
    if (column && column->getSoundColumn() && !column->isEmpty())
      facts.sound = true;
  }
  return facts;
}

RenderPipeline resolvePipeline(RenderProfile profile, const QString& source,
                               const SceneOutputFacts& scene) {
  RenderPipeline pipeline;
  pipeline.source = source;
  if (source == "scene") {
    if (scene.bpp != 32 && scene.bpp != 64 && scene.bpp != 128)
      throw Error("unsupported_render_settings",
                  "The scene's stored channel depth is not 32, 64 or 128 bits "
                  "per pixel.",
                  {{"reason", "scene_bpp"}, {"bpp", scene.bpp}});
    if (!(scene.gamma >= 0.1 && scene.gamma <= 10))
      throw Error("unsupported_render_settings",
                  "The scene's stored color space gamma is outside 0.1 to 10.",
                  {{"reason", "scene_gamma"}});
    pipeline.bpp    = scene.bpp;
    pipeline.linear = scene.linear;
    pipeline.gamma  = scene.gamma;
    return pipeline;
  }
  pipeline.bpp = profileInfo(profile).defaultBpp;
  return pipeline;
}

QJsonObject Conversion::toJson() const {
  QJsonObject result{{"kind", kind},
                     {"class", avoidable ? "avoidable" : "inherent"},
                     {"accepted", accepted}};
  if (!fxId.isEmpty()) result.insert("fx_id", fxId);
  if (!memberKey.isEmpty()) result.insert("member_key", memberKey);
  if (!setting.isEmpty()) result.insert("setting", setting);
  if (count > 0) result.insert("count", count);
  return result;
}

QJsonArray outputOmissions(const SceneOutputFacts& scene, int requestAspectMode,
                           double requestAspectRatio, bool audioMixed) {
  QJsonArray result;
  if (scene.stretchFrom != scene.stretchTo)
    result.append(omission(
        "time_stretch",
        QJsonObject{{"from", scene.stretchFrom}, {"to", scene.stretchTo}}));
  if (scene.stereoscopic) result.append(omission("stereoscopic", true));
  if (scene.field != TRenderSettings::NoField)
    result.append(omission("field_prevalence", fieldText(scene.field)));
  if (scene.shrink != 1) result.append(omission("shrink", scene.shrink));
  if (scene.multimedia != 0)
    result.append(
        omission("multimedia", scene.multimedia == 1 ? "columns" : "layers"));
  if (scene.clapperboard) result.append(omission("clapperboard", true));
  if (scene.renderGamma != 1.0)
    result.append(omission("render_gamma", scene.renderGamma));
  const bool sameAspect =
      scene.aspectMode == requestAspectMode &&
      (scene.aspectMode == TOutputProperties::NoAspectExport ||
       scene.aspectRatio == requestAspectRatio);
  if (scene.aspectMode != TOutputProperties::NoAspectExport && !sameAspect)
    result.append(omission("aspect_export",
                           QJsonObject{{"mode", aspectText(scene.aspectMode)},
                                       {"ratio", scene.aspectRatio}}));
  if (scene.sound && !audioMixed) result.append(omission("audio", true));
  return result;
}

QStringList avoidableConversionKinds() {
  return {"quantize_to_8bit",        "clip_hdr",
          "fx_integer_intermediate", "linearize_quantized",
          "output_setting_ignored",  "hdr_source_quantized",
          "raw_data_as_display",     "lut_sdr_clip",
          "quantize_to_16bit",       "widen_8bit_pipeline"};
}

namespace {

// The colour effects' conversions (contract w8-colour D-CO-1): an EXR AOV
// in an integer pipeline quantizes its HDR source, its raw data reaching a
// display (power transfer) output is shown as colour, and a LUT in a float
// pipeline clips whatever it receives above 1.
void addColorConversions(std::vector<Conversion>& result, RenderProfile profile,
                         const RenderPipeline& pipeline,
                         const std::vector<EffectPrecision>& effects,
                         const QStringList& accepted) {
  const bool display = !profileInfo(profile).linearOutput;
  for (const EffectPrecision& effect : effects) {
    QStringList kinds;
    if (effect.type == "STD_openExrAovFx" && pipeline.bpp < 128)
      kinds.append("hdr_source_quantized");
    if (effect.type == "STD_openExrAovFx" &&
        effect.interpretation == "raw_data" && display)
      kinds.append("raw_data_as_display");
    if (effect.type == "STD_lut3DBakeFx" && pipeline.bpp == 128)
      kinds.append("lut_sdr_clip");
    for (const QString& kind : kinds) {
      Conversion conversion = avoidable(kind, accepted);
      conversion.fxId       = effect.fxId;
      conversion.memberKey  = effect.memberKey;
      result.push_back(conversion);
    }
  }
}

}  // namespace

std::vector<Conversion> renderConversions(
    RenderProfile profile, const RenderPipeline& pipeline,
    const std::vector<EffectPrecision>& effects, const QJsonArray& omissions,
    const QStringList& accepted) {
  std::vector<Conversion> result;
  addInherent(result, profile);
  addColorConversions(result, profile, pipeline, effects, accepted);
  const ProfileInfo& info = profileInfo(profile);
  const bool exr          = info.linearOutput;
  const bool sixteen      = !exr && info.channelBits == 16;
  if (!exr && !sixteen && pipeline.bpp > 32)
    result.push_back(avoidable("quantize_to_8bit", accepted));
  if (sixteen && pipeline.bpp == 128)
    result.push_back(avoidable("quantize_to_16bit", accepted));
  if (sixteen && pipeline.bpp == 32)
    result.push_back(avoidable("widen_8bit_pipeline", accepted));
  if (!exr && pipeline.bpp == 128)
    result.push_back(avoidable("clip_hdr", accepted));
  if (exr && pipeline.bpp < 128)
    result.push_back(avoidable("linearize_quantized", accepted));
  if (pipeline.bpp == 128) {
    int listed = 0, more = 0;
    for (const EffectPrecision& effect : effects) {
      if (effect.float32) continue;
      if (listed == EffectRowLimit) {
        ++more;
        continue;
      }
      Conversion conversion = avoidable("fx_integer_intermediate", accepted);
      conversion.fxId       = effect.fxId;
      conversion.memberKey  = effect.memberKey;
      result.push_back(conversion);
      ++listed;
    }
    // Effects past the limit share one row with their count, so job records
    // stay within the control receipt bound.
    if (more > 0) {
      Conversion conversion = avoidable("fx_integer_intermediate", accepted);
      conversion.count      = more;
      result.push_back(conversion);
    }
  }
  if (pipeline.source == "scene")
    for (const QJsonValue& row : omissions) {
      const QString setting = row.toObject().value("setting").toString();
      if (setting == "audio") continue;
      Conversion conversion = avoidable("output_setting_ignored", accepted);
      conversion.setting    = setting;
      result.push_back(conversion);
    }
  return result;
}

namespace {

// How a written file's values relate to light: shared by the colour report
// and a file's fidelity record.
QJsonObject outputColorSpace(const ProfileInfo& info,
                             const RenderPipeline& pipeline) {
  return {{"transfer", info.linearOutput ? "linear" : "power"},
          {"gamma", pipeline.gamma},
          {"referred", info.linearOutput ? "linear_light" : "display"},
          // No automation path applies the editor's display LUT
          // (LutCalibrator) to a render (w8-colour section 2).
          {"display_lut", "never_applied"},
          {"primaries", "unspecified"},
          {"tagged", false},
          {"range", info.movie ? "limited" : "full"}};
}

}  // namespace

QJsonObject colorReport(RenderProfile profile, const RenderPipeline& pipeline,
                        const SceneOutputFacts& scene) {
  const ProfileInfo& info = profileInfo(profile);
  const int channelBits   = pipeline.bpp / 4;
  QJsonObject output      = outputColorSpace(info, pipeline);
  output.insert("sample", info.sample);
  output.insert("channels", info.movie ? "rgb" : "rgba");
  output.insert("alpha", info.alpha);
  return {
      {"pipeline", QJsonObject{{"source", pipeline.source},
                               {"bpp", pipeline.bpp},
                               {"channel_bits", channelBits},
                               {"float", pipeline.bpp == 128},
                               {"linear", pipeline.linear},
                               {"gamma", pipeline.gamma}}},
      {"output", output},
      {"scene_settings", QJsonObject{{"bpp", scene.bpp},
                                     {"linear", scene.linear},
                                     {"gamma", scene.gamma}}}};
}

QJsonObject RationalRate::toJson() const {
  return {{"numerator", double(numerator)}, {"denominator", double(denominator)}};
}

bool movieFrameRateCarried(double fps) {
  return std::isfinite(fps) && fps >= MinMovieFrameRate &&
         fps <= MaxMovieFrameRate;
}

qint64 movieReserveBytes(int width, int height, int count, double fps) {
  const qint64 pixels = qint64(width) * height;
  // tiio_mp4.cpp: pixels / 150 kbit/s scaled by the quality, in whole kbit/s.
  const qint64 kilobits = pixels / 150 * MovieQuality / 100;
  const double rate =
      std::isfinite(fps) && fps > MinMovieFrameRate ? fps : MinMovieFrameRate;
  const qint64 averageFrameBytes = qint64(std::ceil(kilobits * 125 / rate));
  return qint64(count) * (3 * averageFrameBytes + RenderFrameSlackBytes) +
         pixels * 4;
}

RationalRate approximateRate(double fps) {
  constexpr qint64 TermLimit = 1001000;
  RationalRate none;
  none.numerator = 0;
  if (!std::isfinite(fps) || fps <= 0 || fps > double(TermLimit)) return none;
  // Continued fraction convergents h/k, stopped at the limit or when the
  // fraction is as close to `fps` as a double can say.
  qint64 previousH = 0, h = 1, previousK = 1, k = 0;
  double rest = fps;
  for (int step = 0; step < 40; ++step) {
    const double whole = std::floor(rest);
    if (whole > double(TermLimit)) break;
    const qint64 term = qint64(whole);
    const qint64 nextH = term * h + previousH;
    const qint64 nextK = term * k + previousK;
    if (nextH > TermLimit || nextK > TermLimit) break;
    previousH = h;
    previousK = k;
    h         = nextH;
    k         = nextK;
    const double fraction = rest - whole;
    if (k > 0 && std::fabs(fps - double(h) / double(k)) <= fps * 1e-13) break;
    if (fraction <= 0) break;
    rest = 1.0 / fraction;
  }
  RationalRate result;
  result.numerator   = h;
  result.denominator = k > 0 ? k : 1;
  return result;
}

QJsonObject fidelityRecord(RenderProfile profile, const RenderPipeline& pipeline,
                           const QJsonArray& conversions,
                           const QJsonArray& omissions,
                           const RationalRate& rate, int frames,
                           const QJsonValue& audio) {
  const ProfileInfo& info = profileInfo(profile);
  QJsonArray kinds;
  for (const QJsonValue& row : conversions) {
    const QString kind = row.toObject().value("kind").toString();
    if (!kinds.contains(kind)) kinds.append(kind);
  }
  QJsonArray settings;
  for (const QJsonValue& row : omissions)
    settings.append(row.toObject().value("setting").toString());
  return {{"format", info.format},
          {"profile", info.name},
          {"sample", info.sample},
          {"bit_depth", info.channelBits},
          {"color_space", outputColorSpace(info, pipeline)},
          {"alpha", info.alpha},
          {"frame_rate", rate.toJson()},
          {"frame_count", frames},
          {"audio", audio},
          {"conversions", kinds},
          {"omissions", settings}};
}

namespace {

// Reads the numbers of a PNG or TIFF header, in the file's byte order.
class HeaderBytes final {
public:
  HeaderBytes(const QByteArray& data, bool bigEndian)
      : m_data(data), m_big(bigEndian) {}

  quint16 uint16(qint64 position) const {
    const uchar* bytes = bytesAt(position, 2);
    return m_big ? qFromBigEndian<quint16>(bytes)
                 : qFromLittleEndian<quint16>(bytes);
  }

  quint32 uint32(qint64 position) const {
    const uchar* bytes = bytesAt(position, 4);
    return m_big ? qFromBigEndian<quint32>(bytes)
                 : qFromLittleEndian<quint32>(bytes);
  }

  qint64 size() const { return m_data.size(); }

  [[noreturn]] static void fail(const QString& message) {
    throw Error("invalid_artifact", message);
  }

private:
  const uchar* bytesAt(qint64 position, qint64 count) const {
    if (position < 0 || position + count > m_data.size())
      fail("The image file is truncated.");
    return reinterpret_cast<const uchar*>(m_data.constData()) + position;
  }

  const QByteArray& m_data;
  bool m_big;
};

constexpr quint16 TiffWidth       = 256;
constexpr quint16 TiffLength      = 257;
constexpr quint16 TiffBits        = 258;
constexpr quint16 TiffCompression = 259;
constexpr quint16 TiffPhotometric = 262;
constexpr quint16 TiffStripOffset = 273;
constexpr quint16 TiffSamples     = 277;
constexpr quint16 TiffStripBytes  = 279;
constexpr quint16 TiffPlanar      = 284;
constexpr quint16 TiffExtra       = 338;
constexpr quint16 TiffShort       = 3;
constexpr quint16 TiffLong        = 4;

// One directory entry's values: a SHORT or LONG array held inline or at an
// offset.
std::vector<quint32> tiffValues(const HeaderBytes& reader, qint64 entry) {
  const quint16 type  = reader.uint16(entry + 2);
  const quint32 count = reader.uint32(entry + 4);
  if ((type != TiffShort && type != TiffLong) || count == 0 || count > 65536)
    HeaderBytes::fail("A TIFF tag has an unexpected form.");
  const qint64 width  = type == TiffShort ? 2 : 4;
  const qint64 where  = width * count <= 4 ? entry + 8
                                           : qint64(reader.uint32(entry + 8));
  std::vector<quint32> values;
  for (quint32 index = 0; index < count; ++index)
    values.push_back(type == TiffShort ? reader.uint16(where + width * index)
                                       : reader.uint32(where + width * index));
  return values;
}

// Only the tags readTiffFacts reads are parsed; the writer also emits others
// (Software, X/YResolution as RATIONAL) that are not SHORT or LONG arrays.
bool isReadTiffTag(quint16 tag) {
  switch (tag) {
  case TiffWidth:
  case TiffLength:
  case TiffBits:
  case TiffCompression:
  case TiffPhotometric:
  case TiffStripOffset:
  case TiffSamples:
  case TiffStripBytes:
  case TiffPlanar:
  case TiffExtra:
    return true;
  default:
    return false;
  }
}

quint32 tiffOne(const std::map<quint16, std::vector<quint32>>& tags,
                quint16 tag) {
  const auto found = tags.find(tag);
  if (found == tags.end() || found->second.size() != 1)
    HeaderBytes::fail("A TIFF tag is missing or repeated.");
  return found->second.front();
}

}  // namespace

RasterFacts readPngFacts(const QByteArray& data) {
  static const char Signature[] = "\x89PNG\r\n\x1a\n";
  if (data.size() < 33 || data.left(8) != QByteArray(Signature, 8) ||
      data.mid(12, 4) != "IHDR")
    HeaderBytes::fail("Not a PNG file.");
  const HeaderBytes reader(data, true);
  const quint8 colorType = quint8(data[25]);
  const quint8 interlace = quint8(data[28]);
  if (colorType != 6 || interlace != 0)
    HeaderBytes::fail("The PNG is not a non-interlaced RGBA image.");
  RasterFacts facts;
  facts.width           = int(reader.uint32(16));
  facts.height          = int(reader.uint32(20));
  facts.bitsPerSample   = quint8(data[24]);
  facts.samplesPerPixel = 4;
  facts.alpha           = "straight";
  return facts;
}

RasterFacts readTiffFacts(const QByteArray& data) {
  if (data.size() < 8 || (data.left(2) != "II" && data.left(2) != "MM"))
    HeaderBytes::fail("Not a TIFF file.");
  const HeaderBytes reader(data, data.left(2) == "MM");
  if (reader.uint16(2) != 42) HeaderBytes::fail("Not a classic TIFF file.");
  const qint64 directory = reader.uint32(4);
  const quint16 entries  = reader.uint16(directory);
  std::map<quint16, std::vector<quint32>> tags;
  for (int index = 0; index < entries; ++index) {
    const qint64 entry = directory + 2 + 12 * index;
    const quint16 tag  = reader.uint16(entry);
    if (isReadTiffTag(tag)) tags[tag] = tiffValues(reader, entry);
  }
  RasterFacts facts;
  facts.width           = int(tiffOne(tags, TiffWidth));
  facts.height          = int(tiffOne(tags, TiffLength));
  facts.samplesPerPixel = int(tiffOne(tags, TiffSamples));
  const std::vector<quint32>& bits = tags[TiffBits];
  if (bits.empty() ||
      std::count(bits.begin(), bits.end(), bits.front()) != qint64(bits.size()) ||
      int(bits.size()) != facts.samplesPerPixel)
    HeaderBytes::fail("The TIFF samples differ in depth.");
  facts.bitsPerSample = int(bits.front());
  const quint32 extra = tiffOne(tags, TiffExtra);
  if (tiffOne(tags, TiffCompression) != 1 || tiffOne(tags, TiffPlanar) != 1 ||
      tiffOne(tags, TiffPhotometric) != 2 || facts.samplesPerPixel != 4 ||
      extra != 1)
    HeaderBytes::fail(
        "The TIFF is not uncompressed contiguous RGB with associated alpha.");
  facts.alpha = "premultiplied";
  const std::vector<quint32>& offsets = tags[TiffStripOffset];
  const std::vector<quint32>& counts  = tags[TiffStripBytes];
  qint64 total                        = 0;
  if (offsets.empty() || offsets.size() != counts.size())
    HeaderBytes::fail("The TIFF strips are inconsistent.");
  for (size_t index = 0; index < counts.size(); ++index) {
    if (qint64(offsets[index]) + counts[index] > reader.size())
      HeaderBytes::fail("A TIFF strip lies outside the file.");
    total += counts[index];
  }
  if (total != qint64(facts.width) * facts.height * facts.samplesPerPixel *
                   (facts.bitsPerSample / 8))
    HeaderBytes::fail("The TIFF strips do not hold exactly its pixels.");
  return facts;
}

ExrFacts readExrFacts(const QByteArray& data) {
  ExrHeaderReader reader(data);
  if (reader.int32() != ExrMagic) ExrHeaderReader::fail("Not an EXR file.");
  if (reader.int32() != 2)
    ExrHeaderReader::fail("The EXR file is not a single-part scanline file.");
  ExrFacts facts;
  bool window = false, lineOrder = false;
  for (QByteArray name = reader.text(); !name.isEmpty(); name = reader.text()) {
    if (reader.position > ExrHeaderLimit)
      ExrHeaderReader::fail("The EXR header exceeds its bound.");
    reader.text();
    const QByteArray value = reader.take(reader.int32());
    if (name == "channels") readChannels(value, facts);
    if (name == "dataWindow") {
      readWindow(value, facts);
      window = true;
    }
    if (name == "compression" && value.size() == 1)
      facts.compression = quint8(value[0]);
    if (name == "lineOrder") lineOrder = value.size() == 1 && value[0] == 0;
  }
  if (facts.channels.isEmpty() || !window || !lineOrder ||
      (facts.compression != ExrNone && facts.compression != ExrZip))
    ExrHeaderReader::fail(
        "The EXR header lacks channels, a data window, increasing line order "
        "or a supported compression.");
  readChunks(reader, facts, data.size());
  return facts;
}

}  // namespace GroundzeroAutomation
