#pragma once

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <vector>

class ToonzScene;
class TOutputProperties;

namespace GroundzeroAutomation {

// The output profiles render.submit admits (contract w3-fidelity §2).
enum class RenderProfile {
  Rgba8Png,
  Opaque8Mp4,
  RgbaHalfExr,
  RgbaFloatExr,
  Rgba16Png,
  Rgba16Tiff
};

struct ProfileInfo final {
  RenderProfile id;
  const char* name;
  const char* extension;
  // The pipeline channel depth profile_default renders at: 32, 64 or 128 bpp.
  int defaultBpp;
  int reserveBytesPerPixel;
  qint64 frameFileLimit;
  // "uint8", "uint16", "half" or "float".
  const char* sample;
  // "straight", "opaque" or "premultiplied": how the file stores alpha.
  const char* alpha;
  bool movie;
  // The writer stores linear-light values (EXR); otherwise power-curve coded.
  bool linearOutput;
  // The container: "png", "tiff", "exr" or "mp4".
  const char* format;
  // The artifact kind: "image" (8-bit PNG, served inline), "png16", "tiff16",
  // "exr" or "movie".
  const char* kind;
  const char* mimeType;
  // Bits of one channel sample in the file.
  int channelBits;
};

const ProfileInfo& profileInfo(RenderProfile profile);
// The profile a request names; invalid_params for any other text.
RenderProfile profileFromText(const QString& text);
QStringList profileNames();
// Whether `profile` writes a numbered image sequence (not a movie).
bool profileIsSequence(RenderProfile profile);

// The channel depth and color space a render computes in.
struct RenderPipeline final {
  // "profile_default" or "scene".
  QString source = "profile_default";
  int bpp        = 32;
  bool linear    = false;
  double gamma   = 2.2;
};

// What the scene stores and the worker does not apply, read before the render
// snapshot is configured.
struct SceneOutputFacts final {
  int bpp            = 32;
  bool linear        = false;
  double gamma       = 2.2;
  double renderGamma = 1.0;
  double stretchFrom = 1.0;
  double stretchTo   = 1.0;
  int shrink         = 1;
  int field          = 0;
  bool stereoscopic  = false;
  int multimedia     = 0;
  bool clapperboard  = false;
  int aspectMode     = 0;
  double aspectRatio = 1.0;
  bool sound         = false;
};

SceneOutputFacts readSceneOutputFacts(ToonzScene& scene);
RenderPipeline resolvePipeline(RenderProfile profile, const QString& source,
                               const SceneOutputFacts& scene);

// An effect the render evaluates and whether it computes in float.
struct EffectPrecision final {
  QString fxId;
  QString memberKey;
  QString type;
  bool float32 = false;
  // An EXR AOV's interpretation as its fx_provenance row records it
  // (scene_linear or raw_data); empty for any other effect.
  QString interpretation;
};

struct Conversion final {
  QString kind;
  bool avoidable = false;
  bool accepted  = true;
  QString fxId;
  QString memberKey;
  QString setting;
  // Effects a summary row stands for, past EffectRowLimit; 0 on other rows.
  int count = 0;

  QJsonObject toJson() const;
};

// Effects listed one row each before the rest share a counted row.
constexpr int EffectRowLimit = 16;

// Scene output settings the request does not apply, each {setting, scene};
// `requestAspectMode` and `requestAspectRatio` are the explicit aspect export,
// and `audioMixed` says the request renders the scene's sound.
QJsonArray outputOmissions(const SceneOutputFacts& scene, int requestAspectMode,
                           double requestAspectRatio, bool audioMixed = false);

// Every conversion a render of `profile` through `pipeline` makes, inherent
// first, then avoidable ones marked accepted when `accepted` names their kind.
std::vector<Conversion> renderConversions(
    RenderProfile profile, const RenderPipeline& pipeline,
    const std::vector<EffectPrecision>& effects, const QJsonArray& omissions,
    const QStringList& accepted);
// The avoidable conversion kinds every conversion name may list.
QStringList avoidableConversionKinds();

// effective.color: the pipeline, the written output and the scene's settings.
QJsonObject colorReport(RenderProfile profile, const RenderPipeline& pipeline,
                        const SceneOutputFacts& scene);

// What a written EXR file's header says (contract w3-fidelity §5).
struct ExrFacts final {
  int width  = 0;
  int height = 0;
  QString sample;
  QStringList channels;
  int compression = -1;
};

// Read and check an EXR file's header, line offset table and chunk framing
// without decoding pixels; invalid_artifact on any departure from a
// single-part scanline file.
ExrFacts readExrFacts(const QByteArray& data);

// What a written 16-bit PNG or TIFF file's header says.
struct RasterFacts final {
  int width           = 0;
  int height          = 0;
  int bitsPerSample   = 0;
  int samplesPerPixel = 0;
  // "straight" (PNG), or "premultiplied" (a TIFF's associated alpha).
  QString alpha;
};

// Read and check a PNG's header: invalid_artifact unless it is a
// non-interlaced RGBA file.
RasterFacts readPngFacts(const QByteArray& data);

// Read and check a TIFF's directory: invalid_artifact unless it is one
// uncompressed, contiguous RGB image with one associated-alpha sample whose
// strips hold exactly its pixels.
RasterFacts readTiffFacts(const QByteArray& data);

// A frame rate as the numerator and denominator a movie or sequence carries.
struct RationalRate final {
  qint64 numerator   = 0;
  qint64 denominator = 1;

  QJsonObject toJson() const;
};

// The slowest and fastest rates an MP4 render carries (those scene.settings
// admits); movie rates outside them or not finite are refused.
constexpr double MinMovieFrameRate = 1;
constexpr double MaxMovieFrameRate = 240;
bool movieFrameRateCarried(double fps);

// The closest fraction to `fps` whose terms stay within the bound FFmpeg's
// own rate conversion uses (1001000), so 24000/1001 stays that and 23.976
// is 2997/125; 0/1 when `fps` is not a positive finite number.
RationalRate approximateRate(double fps);

// What one output file keeps and what it gives up (contract w3-fidelity, section 5): its
// container, sample depth, colour space, alpha convention, rate, frame and
// audio counts and every conversion and scene setting the render applied or
// omitted. `rate` is the rate the file carries, `audio` the movie's audio
// object or null, and `frames` the frames of the whole export.
QJsonObject fidelityRecord(RenderProfile profile, const RenderPipeline& pipeline,
                           const QJsonArray& conversions,
                           const QJsonArray& omissions,
                           const RationalRate& rate, int frames,
                           const QJsonValue& audio);

// Storage the render lane may reserve (contract w3-fidelity §6).
constexpr qint64 RenderJobBytes        = 2LL * 1024 * 1024 * 1024;
constexpr qint64 RenderWorkerBytes     = 4LL * 1024 * 1024 * 1024;
constexpr qint64 RenderFreeSpaceMargin = 1LL * 1024 * 1024 * 1024;

// Bytes reserved beside each frame of a job: file headers, a movie's container
// and the encoder's per-frame overhead.
constexpr qint64 RenderFrameSlackBytes = 64 * 1024;
// The most frames a movie job renders: five minutes at 24 fps. Its frames
// stream to the encoder (at most three in memory) and it keeps one file sized
// by movieReserveBytes; the reservation and the job deadline bound it further.
constexpr int MaxMovieFrames = 7200;
// The MP4 writer's fixed quality option; tiio_mp4.cpp turns it into the
// encoder's average bit rate.
constexpr int MovieQuality = 90;
// The bytes an MP4 of `count` frames of width x height at `fps` may take: three
// times the average bit rate the writer asks the encoder for (pixels / 150
// kbit/s at MovieQuality; libx264 reached 2.2 times that on full-frame noise
// at 1 fps and 1.4 times at 24 fps), RenderFrameSlackBytes per frame and one
// uncompressed RGBA frame for the first key frame. A frame rate below
// MinMovieFrameRate reserves as MinMovieFrameRate.
qint64 movieReserveBytes(int width, int height, int count, double fps);

#ifdef BUILD_UI_PORT_TESTS
void runAutomationRenderProfileTests();
#endif

}  // namespace GroundzeroAutomation
