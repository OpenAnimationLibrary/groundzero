#include "automation.h"
#include "automation_render_audio.h"
#include "automation_render_profile.h"

#include "tfilepath.h"
#include "toonz/sceneproperties.h"
#include "toutputproperties.h"
#include "trasterfx.h"
#include "tstream.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtEndian>

#include <cmath>
#include <stdexcept>
#include <string>
#include <vector>

namespace GroundzeroAutomation {
namespace {

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

QStringList kinds(const std::vector<Conversion>& conversions,
                  bool avoidableOnly) {
  QStringList result;
  for (const Conversion& conversion : conversions)
    if (!avoidableOnly || conversion.avoidable) result.append(conversion.kind);
  return result;
}

RenderPipeline pipeline(int bpp, const QString& source = "profile_default") {
  RenderPipeline result;
  result.source = source;
  result.bpp    = bpp;
  return result;
}

void profileTable() {
  require(profileNames() == QStringList({"rgba8-png", "opaque8-mp4",
                                         "rgba-half-exr", "rgba-float-exr",
                                         "rgba16-png", "rgba16-tiff"}),
          "The profile names changed");
  require(profileInfo(RenderProfile::Rgba16Png).defaultBpp == 64 &&
              profileInfo(RenderProfile::Rgba16Tiff).defaultBpp == 64 &&
              profileInfo(RenderProfile::Rgba16Png).reserveBytesPerPixel == 8,
          "16-bit profiles do not render in a 16-bit pipeline by default");
  require(QString(profileInfo(RenderProfile::Rgba16Png).alpha) == "straight" &&
              QString(profileInfo(RenderProfile::Rgba16Tiff).alpha) ==
                  "premultiplied" &&
              QString(profileInfo(RenderProfile::RgbaHalfExr).alpha) ==
                  "premultiplied" &&
              QString(profileInfo(RenderProfile::Rgba8Png).alpha) == "straight",
          "A format's alpha convention changed");
  require(
      profileInfo(RenderProfile::RgbaHalfExr).reserveBytesPerPixel == 8 &&
          profileInfo(RenderProfile::RgbaFloatExr).reserveBytesPerPixel == 16,
      "EXR reservations do not match their sample sizes");
  require(profileInfo(RenderProfile::RgbaHalfExr).defaultBpp == 128,
          "EXR does not render in a float pipeline by default");
  bool refused = false;
  try {
    profileFromText("rgba32-png");
  } catch (const Error& error) {
    refused = error.code == "invalid_params";
  }
  require(refused, "An unadmitted profile was accepted");
  // 120 frames at 2048 x 2048 fit one job's budget in 8-bit PNG.
  const qint64 frames = 120 * (2048LL * 2048 * 4 + 65536);
  require(frames <= RenderJobBytes,
          "The job budget does not hold the journey's sequence");
}

void inherentConversions() {
  const std::vector<EffectPrecision> none;
  require(kinds(renderConversions(RenderProfile::Rgba8Png, pipeline(32), none,
                                  {}, {}),
                false) == QStringList{"depremultiply_rounding"},
          "8-bit PNG lists other than its inherent conversion");
  require(
      kinds(renderConversions(RenderProfile::Opaque8Mp4, pipeline(32), none, {},
                              {}),
            false) == QStringList({"yuv420_subsampling", "lossy_video_codec",
                                   "alpha_flattened_black"}),
      "MP4 inherent conversions changed");
  require(kinds(renderConversions(RenderProfile::RgbaFloatExr, pipeline(128),
                                  none, {}, {}),
                false)
              .isEmpty(),
          "A float EXR from a float pipeline converted something");
  require(kinds(renderConversions(RenderProfile::Rgba16Png, pipeline(64), none,
                                  {}, {}),
                false) == QStringList{"depremultiply_rounding"},
          "16-bit PNG lists other than its inherent conversion");
  require(kinds(renderConversions(RenderProfile::Rgba16Tiff, pipeline(64),
                                  none, {}, {}),
                false)
              .isEmpty(),
          "A 16-bit TIFF from a 16-bit pipeline converted something");
}

void avoidableConversions() {
  const std::vector<EffectPrecision> none;
  require(kinds(renderConversions(RenderProfile::Rgba8Png, pipeline(128), none,
                                  {}, {}),
                true) == QStringList({"quantize_to_8bit", "clip_hdr"}),
          "A float pipeline to 8-bit PNG did not quantize and clip");
  require(kinds(renderConversions(RenderProfile::Rgba8Png, pipeline(64), none,
                                  {}, {}),
                true) == QStringList{"quantize_to_8bit"},
          "A 16-bit pipeline to 8-bit PNG did not quantize only");
  require(kinds(renderConversions(RenderProfile::RgbaHalfExr, pipeline(32),
                                  none, {}, {}),
                true) == QStringList{"linearize_quantized"},
          "An 8-bit pipeline to EXR was not linearized at integer depth");
  require(kinds(renderConversions(RenderProfile::Rgba16Png, pipeline(128), none,
                                  {}, {}),
                true) == QStringList({"quantize_to_16bit", "clip_hdr"}),
          "A float pipeline to 16-bit PNG did not quantize and clip");
  require(kinds(renderConversions(RenderProfile::Rgba16Tiff, pipeline(32),
                                  none, {}, {}),
                true) == QStringList{"widen_8bit_pipeline"},
          "An 8-bit pipeline to 16-bit TIFF was not reported as widened");
  require(kinds(renderConversions(RenderProfile::Rgba16Png, pipeline(64), none,
                                  {}, {}),
                true)
              .isEmpty(),
          "A 16-bit pipeline to 16-bit PNG lost something avoidable");
  EffectPrecision integer;
  integer.fxId = "fx_a";
  EffectPrecision floating;
  floating.fxId    = "fx_b";
  floating.float32 = true;
  const std::vector<Conversion> effects =
      renderConversions(RenderProfile::RgbaHalfExr, pipeline(128),
                        {integer, floating}, {}, {"fx_integer_intermediate"});
  require(kinds(effects, true) == QStringList{"fx_integer_intermediate"} &&
              effects.back().fxId == "fx_a" && effects.back().accepted,
          "Only the integer effect is an accepted intermediate");
  const std::vector<EffectPrecision> many(EffectRowLimit + 3, integer);
  const std::vector<Conversion> capped = renderConversions(
      RenderProfile::RgbaFloatExr, pipeline(128), many, {}, {});
  require(capped.size() == size_t(EffectRowLimit + 1) &&
              capped.back().count == 3 && capped.back().fxId.isEmpty(),
          "Effect rows past the limit are not one counted row");
  const std::vector<Conversion> integerOnly = renderConversions(
      RenderProfile::Rgba8Png, pipeline(64), {integer}, {}, {});
  require(!kinds(integerOnly, true).contains("fx_integer_intermediate"),
          "An integer pipeline reported a float intermediate");
}

void omissionsAndSceneSettings() {
  SceneOutputFacts scene;
  require(outputOmissions(scene, 0, 1.0).isEmpty(),
          "Default settings were reported as omitted");
  scene.stretchTo            = 2;
  scene.stereoscopic         = true;
  scene.field                = TRenderSettings::OddField;
  scene.shrink               = 2;
  scene.multimedia           = 1;
  scene.clapperboard         = true;
  scene.renderGamma          = 1.5;
  scene.aspectMode           = TOutputProperties::AspectCrop;
  scene.aspectRatio          = 2.0;
  scene.sound                = true;
  const QJsonArray omissions = outputOmissions(scene, 0, 1.0);
  QStringList settings;
  for (const QJsonValue& row : omissions)
    settings.append(row.toObject().value("setting").toString());
  require(settings ==
              QStringList({"time_stretch", "stereoscopic", "field_prevalence",
                           "shrink", "multimedia", "clapperboard",
                           "render_gamma", "aspect_export", "audio"}),
          "Scene output settings were not all reported");
  require(outputOmissions(scene, TOutputProperties::AspectCrop, 2.0).size() ==
              omissions.size() - 1,
          "A requested aspect equal to the scene's was reported");
  require(outputOmissions(scene, 0, 1.0, true).size() == omissions.size() - 1,
          "The scene's sound was reported as omitted by a render that mixes it");
  const std::vector<Conversion> scenePipeline = renderConversions(
      RenderProfile::Rgba8Png, pipeline(32, "scene"), {}, omissions, {});
  require(kinds(scenePipeline, true).count("output_setting_ignored") == 8,
          "A scene pipeline did not refuse each ignored setting but audio");
  require(kinds(renderConversions(RenderProfile::Rgba8Png, pipeline(32), {},
                                  omissions, {}),
                true)
              .isEmpty(),
          "profile_default turned omissions into conversions");
  scene.bpp    = 48;
  bool refused = false;
  try {
    resolvePipeline(RenderProfile::Rgba8Png, "scene", scene);
  } catch (const Error& error) {
    refused = error.code == "unsupported_render_settings";
  }
  require(refused, "A scene pipeline accepted an unknown channel depth");
}

void putInt(QByteArray& data, qint32 value) {
  char bytes[4];
  qToLittleEndian(value, bytes);
  data.append(bytes, 4);
}

void attribute(QByteArray& data, const char* name, const char* type,
               const QByteArray& value) {
  data.append(name).append('\0').append(type).append('\0');
  putInt(data, value.size());
  data.append(value);
}

// A 2 x 3 half RGBA scanline file without compression.
QByteArray exrFixture() {
  QByteArray data;
  putInt(data, 20000630);
  putInt(data, 2);
  QByteArray channels;
  for (const char* name : {"A", "B", "G", "R"}) {
    channels.append(name).append('\0');
    putInt(channels, 1);
    channels.append(4, '\0');
    putInt(channels, 1);
    putInt(channels, 1);
  }
  channels.append('\0');
  attribute(data, "channels", "chlist", channels);
  attribute(data, "compression", "compression", QByteArray(1, '\0'));
  QByteArray window;
  for (qint32 value : {0, 0, 1, 2}) putInt(window, value);
  attribute(data, "dataWindow", "box2i", window);
  attribute(data, "lineOrder", "lineOrder", QByteArray(1, '\0'));
  data.append('\0');
  const qint64 table = data.size() + 3 * 8;
  const int chunk    = 8 + 2 * 4 * 2;
  for (int row = 0; row < 3; ++row) {
    char bytes[8];
    qToLittleEndian<quint64>(table + row * chunk, bytes);
    data.append(bytes, 8);
  }
  for (int row = 0; row < 3; ++row) {
    putInt(data, row);
    putInt(data, 16);
    data.append(16, '\0');
  }
  return data;
}

bool exrRefused(const QByteArray& data) {
  try {
    readExrFacts(data);
  } catch (const Error& error) {
    return error.code == "invalid_artifact";
  }
  return false;
}

void exrFacts() {
  const QByteArray fixture = exrFixture();
  const ExrFacts facts     = readExrFacts(fixture);
  require(facts.width == 2 && facts.height == 3 && facts.sample == "half" &&
              facts.channels == QStringList({"A", "B", "G", "R"}) &&
              facts.compression == 0,
          "The EXR fixture's facts were misread");
  require(exrRefused(fixture.left(fixture.size() - 1)),
          "A truncated EXR file was accepted");
  require(exrRefused(fixture + QByteArray(1, '\0')),
          "An EXR file with trailing bytes was accepted");
  QByteArray tiled = fixture;
  tiled[4]         = char(2);
  tiled[5]         = char(2);
  require(exrRefused(tiled), "A tiled EXR file was accepted");
  QByteArray moved   = fixture;
  const int offsets  = fixture.size() - 3 * 24 - 3 * 8;
  moved[offsets + 8] = char(moved[offsets + 8] + 1);
  require(exrRefused(moved), "An inconsistent offset table was accepted");
  require(exrRefused(QByteArray("not an exr file at all")),
          "A non-EXR file was accepted");
}

void renderAudioModes() {
  require(renderAudioFromText("none") == RenderAudio::None &&
              renderAudioFromText("scene_mix") == RenderAudio::SceneMix,
          "A named audio mode was not read");
  require(QString(renderAudioName(RenderAudio::None)) == "none" &&
              QString(renderAudioName(RenderAudio::SceneMix)) == "scene_mix",
          "An audio mode lost its name");
  for (const char* text : {"", "loud", "Scene_Mix", "scene_mix "}) {
    bool refused = false;
    try {
      renderAudioFromText(text);
    } catch (const Error& error) {
      refused = error.code == "invalid_params";
    }
    require(refused, "An unknown audio mode was accepted");
  }
  const QJsonObject schema = renderAudioSchema();
  require(schema.value("enum").toArray() == QJsonArray({"none", "scene_mix"}) &&
              schema.value("default") == "none",
          "The audio input does not offer exactly its two modes");
}

void saveProperties(const TSceneProperties& properties, const QString& file) {
  TOStream out(TFilePath(file.toStdWString()));
  out.openChild("properties");
  properties.saveData(out);
  out.closeChild();
}

void loadProperties(TSceneProperties& properties, const QString& file) {
  TIStream in(TFilePath(file.toStdWString()));
  std::string tag;
  require(in.matchTag(tag) && tag == "properties",
          "A saved properties file has no root tag");
  properties.loadData(in, false);
}

QByteArray fileText(const QString& file) {
  QFile text(file);
  require(text.open(QIODevice::ReadOnly),
          "A saved properties file cannot be read");
  return text.readAll();
}

// The options this fork added to a scene, each stored only when it is in use
// so that builds without it still load the scene.
const char* const kOptionTags[] = {"aspectExport", "multiplaneDepth",
                                   "activeChecks"};

bool aspectExportOn(const TSceneProperties& properties) {
  return properties.getOutputProperties()->getAspectMode() !=
             TOutputProperties::NoAspectExport ||
         properties.getPreviewProperties()->getAspectMode() !=
             TOutputProperties::NoAspectExport;
}

bool activeChecksOn(const TSceneProperties& properties) {
  return properties.getOutputProperties()
             ->getRenderSettings()
             .m_activeChecks.m_enabled ||
         properties.getPreviewProperties()
             ->getRenderSettings()
             .m_activeChecks.m_enabled;
}

// A scene saved before an option existed has no tag for it. It loads with the
// option off, and saving it without turning the option on adds no tag, which
// is what an old scene looks like to the build that reads it next.
void oldScenesLoadNewOptionsOff() {
  QTemporaryDir scratch;
  require(scratch.isValid(), "No scratch directory for scene properties");
  const QString old = scratch.filePath("old.xml");
  saveProperties(TSceneProperties(), old);
  const QByteArray oldText = fileText(old);
  for (const char* tag : kOptionTags)
    require(!oldText.contains(tag),
            "A scene that uses no new option wrote one of their tags");
  TSceneProperties loaded;
  loadProperties(loaded, old);
  require(!aspectExportOn(loaded) && !activeChecksOn(loaded) &&
              !loaded.getMultiplaneDepth().enabled,
          "A scene without the new option tags loads with one of them on");

  TSceneProperties used;
  used.getOutputProperties()->setAspectMode(TOutputProperties::AspectCrop);
  used.getOutputProperties()->setAspectRatio(2.0);
  TRenderSettings checks = used.getPreviewProperties()->getRenderSettings();
  checks.m_activeChecks.m_enabled = true;
  used.getPreviewProperties()->setRenderSettings(checks);
  MultiplaneDepth::Settings depth;
  depth.enabled = true;
  used.setMultiplaneDepth(depth);
  const QString current = scratch.filePath("used.xml");
  saveProperties(used, current);
  const QByteArray usedText = fileText(current);
  for (const char* tag : kOptionTags)
    require(usedText.contains(tag), "A new option in use was not saved");
  TSceneProperties reloaded;
  loadProperties(reloaded, current);
  require(reloaded.getOutputProperties()->getAspectMode() ==
                  TOutputProperties::AspectCrop &&
              activeChecksOn(reloaded) && reloaded.getMultiplaneDepth().enabled,
          "A new option in use did not load back on");
}


QByteArray pngHeader(quint32 width, quint32 height, quint8 depth,
                     quint8 colorType, quint8 interlace) {
  QByteArray data("\x89PNG\r\n\x1a\n", 8);
  QByteArray header;
  const auto big = [&header](quint32 value) {
    for (int shift = 24; shift >= 0; shift -= 8)
      header.append(char((value >> shift) & 0xff));
  };
  big(13);
  header.append("IHDR");
  big(width);
  big(height);
  header.append(char(depth));
  header.append(char(colorType));
  header.append(char(0));
  header.append(char(0));
  header.append(char(interlace));
  big(0);
  return data + header;
}

// A little-endian TIFF with one directory; `tags` are {tag, type, count,
// value} with the value inline.
struct TiffTag {
  quint16 tag, type;
  quint32 count, value;
};

QByteArray tiff(const std::vector<TiffTag>& tags, int pixelBytes,
                bool bits16 = true) {
  QByteArray data("II", 2);
  const auto little = [&data](quint32 value, int bytes) {
    for (int index = 0; index < bytes; ++index)
      data.append(char((value >> (8 * index)) & 0xff));
  };
  little(42, 2);
  little(8, 4);
  little(quint32(tags.size()), 2);
  const quint32 after = 8 + 2 + 12 * quint32(tags.size()) + 4;
  for (const TiffTag& entry : tags) {
    little(entry.tag, 2);
    little(entry.type, 2);
    little(entry.count, 4);
    little(entry.value == 0xffffffff ? after : entry.value, 4);
  }
  little(0, 4);
  // BitsPerSample's four shorts at `after`, then the pixels.
  for (int index = 0; index < 4; ++index) little(bits16 ? 16 : 8, 2);
  data.append(QByteArray(pixelBytes, '\0'));
  return data;
}

void rasterFacts() {
  const RasterFacts png =
      readPngFacts(pngHeader(24, 16, 16, 6, 0));
  require(png.width == 24 && png.height == 16 && png.bitsPerSample == 16 &&
              png.samplesPerPixel == 4 && png.alpha == "straight",
          "A 16-bit RGBA PNG header was misread");
  bool refused = false;
  try {
    readPngFacts(pngHeader(24, 16, 16, 2, 0));
  } catch (const Error& error) {
    refused = error.code == "invalid_artifact";
  }
  require(refused, "An RGB PNG was taken for an RGBA one");
  refused = false;
  try {
    readPngFacts(pngHeader(24, 16, 16, 6, 1));
  } catch (const Error& error) {
    refused = error.code == "invalid_artifact";
  }
  require(refused, "An interlaced PNG was accepted");

  const std::vector<TiffTag> tags{
      {256, 4, 1, 3}, {257, 4, 1, 2}, {258, 3, 4, 0xffffffff}, {259, 3, 1, 1},
      {262, 3, 1, 2}, {277, 3, 1, 4},  {284, 3, 1, 1},          {338, 3, 1, 1},
      {273, 4, 1, 0}, {282, 5, 1, 0},  {283, 5, 1, 0},          {305, 2, 4, 0},
      {279, 4, 1, 48}};
  std::vector<TiffTag> placed = tags;
  const quint32 pixels = 8 + 2 + 12 * quint32(tags.size()) + 4 + 8;
  placed.back().value  = 48;
  placed[8].value      = pixels;
  const RasterFacts facts = readTiffFacts(tiff(placed, 48));
  require(facts.width == 3 && facts.height == 2 && facts.bitsPerSample == 16 &&
              facts.samplesPerPixel == 4 && facts.alpha == "premultiplied",
          "A 16-bit RGBA TIFF directory was misread; the writer's RATIONAL "
          "resolution and ASCII software tags must be skipped");
  refused = false;
  try {
    std::vector<TiffTag> rationalWidth = placed;
    rationalWidth[0].type              = 5;
    readTiffFacts(tiff(rationalWidth, 48));
  } catch (const Error& error) {
    refused = error.code == "invalid_artifact";
  }
  require(refused, "A TIFF whose width is not a SHORT or LONG was accepted");
  refused = false;
  try {
    std::vector<TiffTag> unspecified = placed;
    unspecified[7].value             = 2;
    readTiffFacts(tiff(unspecified, 48));
  } catch (const Error& error) {
    refused = error.code == "invalid_artifact";
  }
  require(refused, "A TIFF with unassociated alpha was accepted");
  refused = false;
  try {
    std::vector<TiffTag> shortStrips = placed;
    shortStrips.back().value         = 40;
    readTiffFacts(tiff(shortStrips, 48));
  } catch (const Error& error) {
    refused = error.code == "invalid_artifact";
  }
  require(refused, "A TIFF whose strips miss pixels was accepted");
}

void rationalRates() {
  const struct {
    double fps;
    qint64 numerator, denominator;
  } rates[] = {{24, 24, 1},         {12.5, 25, 2},
               {23.976, 2997, 125}, {29.97, 2997, 100},
               {24000.0 / 1001.0, 24000, 1001},
               {30000.0 / 1001.0, 30000, 1001}};
  for (const auto& row : rates) {
    const RationalRate rate = approximateRate(row.fps);
    require(rate.numerator == row.numerator &&
                rate.denominator == row.denominator,
            "A frame rate was not reduced to its fraction");
  }
  require(approximateRate(0).numerator == 0 &&
              approximateRate(std::nan("")).numerator == 0,
          "A rate that is not positive was given a fraction");
  require(movieFrameRateCarried(23.976) && movieFrameRateCarried(1) &&
              movieFrameRateCarried(240) && !movieFrameRateCarried(0.5) &&
              !movieFrameRateCarried(241) && !movieFrameRateCarried(0) &&
              !movieFrameRateCarried(std::nan("")),
          "The movie frame rate bounds changed");
}

void fidelityRecords() {
  RenderPipeline sixteen = pipeline(64);
  const std::vector<Conversion> conversions = renderConversions(
      RenderProfile::Rgba16Png, sixteen, {}, {}, {});
  QJsonArray rows;
  for (const Conversion& conversion : conversions)
    rows.append(conversion.toJson());
  const QJsonArray omissions{QJsonObject{{"setting", "shrink"}, {"scene", 2}}};
  const QJsonObject png = fidelityRecord(
      RenderProfile::Rgba16Png, sixteen, rows, omissions,
      approximateRate(23.976), 5, QJsonValue(QJsonValue::Null));
  require(png.value("format") == "png" && png.value("bit_depth") == 16 &&
              png.value("sample") == "uint16" && png.value("alpha") == "straight" &&
              png.value("frame_count") == 5 && png.value("audio").isNull(),
          "A 16-bit PNG's fidelity names the wrong format, depth or alpha");
  const QJsonObject rate = png.value("frame_rate").toObject();
  require(rate.value("numerator") == 2997 && rate.value("denominator") == 125,
          "A fidelity record lost the frame rate's fraction");
  require(png.value("conversions").toArray() ==
              QJsonArray{"depremultiply_rounding"} &&
              png.value("omissions").toArray() == QJsonArray{"shrink"},
          "A fidelity record did not list what was converted and omitted");
  const QJsonObject exr = fidelityRecord(
      RenderProfile::RgbaFloatExr, pipeline(128), {}, {},
      approximateRate(24), 1, QJsonValue(QJsonValue::Null));
  require(exr.value("alpha") == "premultiplied" &&
              exr.value("bit_depth") == 32 &&
              exr.value("color_space").toObject().value("transfer") == "linear",
          "A float EXR's fidelity is not premultiplied linear 32-bit");
}

// A movie reserves by the encoder's bit rate, not by uncompressed frames: a
// 10 s 720p movie (the frog showcase's 240 frames) and five minutes of 1080p
// at 24 fps fit one job; five minutes at the largest size does not.
void movieReservations() {
  // 921600 pixels: 5529 kbit/s at quality 90, 28797 bytes a frame at 24 fps.
  const qint64 frog = movieReserveBytes(1280, 720, 240, 24);
  require(frog == 240 * (3 * 28797 + RenderFrameSlackBytes) + 1280 * 720 * 4,
          "A 720p movie's reservation is not three times its bit rate");
  require(movieReserveBytes(1920, 1080, 7200, 24) <= RenderJobBytes,
          "Five minutes of 1080p at 24 fps outgrow a movie job");
  require(movieReserveBytes(2048, 2048, 7200, 24) > RenderJobBytes,
          "Five minutes at the largest size fit a movie job");
  require(movieReserveBytes(1280, 720, 240, 0) ==
                  movieReserveBytes(1280, 720, 240, MinMovieFrameRate) &&
              movieReserveBytes(1280, 720, 240, 0.5) >
                  movieReserveBytes(1280, 720, 240, 24),
          "A frame rate under the minimum reserves less than one per second");
}

QJsonObject outputSchema(const char* tool) {
  QFile file(":/automation/automation_output_schemas.json");
  require(file.open(QIODevice::ReadOnly),
          "automation_output_schemas.json is not a resource");
  return QJsonDocument::fromJson(file.readAll())
      .object()
      .value(tool)
      .toObject();
}

// Every limits object a schema states for a render job, at any depth.
void renderLimits(const QJsonValue& value, bool render,
                  std::vector<QJsonObject>& found) {
  if (value.isArray()) {
    for (const QJsonValue& item : value.toArray())
      renderLimits(item, render, found);
    return;
  }
  const QJsonObject object     = value.toObject();
  const QJsonObject properties = object.value("properties").toObject();
  const bool kinds =
      properties.value("kind").toObject().value("enum").toArray().contains(
          "render_sequence");
  if (properties.contains("limits") && (render || kinds))
    found.push_back(properties.value("limits").toObject());
  for (const QJsonValue& nested : object) renderLimits(nested, render, found);
}

// The maxima a schema states for the frame counts of a render job.
void frameMaxima(const QJsonValue& value, std::vector<double>& found) {
  if (value.isArray()) {
    for (const QJsonValue& item : value.toArray()) frameMaxima(item, found);
    return;
  }
  const QJsonObject properties =
      value.toObject().value("properties").toObject();
  for (const char* name :
       {"frame_count", "completed_frames", "failed_frames", "count"}) {
    const QJsonObject bound = properties.value(name).toObject();
    if (bound.contains("maximum"))
      found.push_back(bound.value("maximum").toDouble());
  }
  for (const QJsonValue& nested : value.toObject()) frameMaxima(nested, found);
}

// The results of render jobs declare the reservation the worker admits, so a
// job it starts never breaks its own output schema (W8-111).
void reservationSchemas() {
  for (const char* tool : {"render.submit", "render.preview", "job.status",
                           "job.result", "job.cancel"}) {
    std::vector<QJsonObject> limits;
    renderLimits(outputSchema(tool), QString(tool).startsWith("render."),
                 limits);
    require(!limits.empty(), "A render job result states no limits");
    for (const QJsonObject& object : limits)
      require(object.value("properties")
                      .toObject()
                      .value("storage_reserved_bytes")
                      .toObject()
                      .value("maximum")
                      .toDouble() >= double(RenderJobBytes),
              "A render job result's schema caps storage_reserved_bytes "
              "below RenderJobBytes");
  }
  for (const char* tool : {"render.submit", "render.preflight", "job.status",
                           "job.result", "job.cancel"}) {
    std::vector<double> maxima;
    frameMaxima(outputSchema(tool), maxima);
    require(!maxima.empty(), "A render job result states no frame counts");
    for (double maximum : maxima)
      require(maximum >= MaxMovieFrames,
              "A render job result's schema caps a frame count below the "
              "movie frame ceiling");
  }
  require(outputSchema("render.capabilities")
              .value("required")
              .toArray()
              .contains("max_movie_frames"),
          "render.capabilities does not state the movie frame ceiling");
}

}  // namespace

void runAutomationRenderProfileTests() {
  profileTable();
  inherentConversions();
  avoidableConversions();
  omissionsAndSceneSettings();
  exrFacts();
  rasterFacts();
  rationalRates();
  fidelityRecords();
  renderAudioModes();
  oldScenesLoadNewOptionsOff();
  movieReservations();
  reservationSchemas();
}

}  // namespace GroundzeroAutomation
