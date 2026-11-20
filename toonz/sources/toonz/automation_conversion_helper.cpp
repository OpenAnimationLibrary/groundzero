// The helper side of a conversion job: one process per step, started by the
// worker as `--conversion-helper convert` and then, on a fresh process,
// `--conversion-helper verify`, in the job directory (its workspace). It
// reads only that directory and answers with bounded JSON lines; its crash,
// hang or memory growth ends only the helper.

#include "automation_conversion.h"

#include "automation_cleanup.h"
#include "automation_drawing.h"
#include "automation_drawing_digest.h"
#include "automation_shared_parse.h"
#include "convert2tlv.h"
#include "exportlevelcommand.h"

#include "tcolorstyles.h"
#include "texception.h"
#include "tiio.h"
#include "tproperty.h"
#include "timage_io.h"
#include "tlevel_io.h"
#include "tpalette.h"
#include "trop.h"
#include "trasterimage.h"
#include "tstroke.h"
#include "ttoonzimage.h"
#include "tvectorimage.h"
#include "toonz/preferences.h"
#include "toonz/stage.h"
#include "toonz/tcamera.h"
#include "toonz/tcenterlinevectorizer.h"
#include "toonz/toonzscene.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/vectorizerparameters.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QImageReader>
#include <QJsonDocument>
#include <QXmlStreamReader>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <thread>

#ifndef _WIN32
#include <unistd.h>
#endif

namespace GroundzeroAutomation {
namespace {

constexpr qint64 MaxRequestBytes = 1024 * 1024;
constexpr int TimeoutExit        = 124;
constexpr int MemoryExit         = 125;

// Whether the worker that started this helper has ended; a helper never
// outlives it, contained launch or not.
bool parentEnded(qint64 parent) {
#ifdef _WIN32
  Q_UNUSED(parent);
  return false;
#else
  return qint64(getppid()) != parent;
#endif
}

qint64 parentProcess() {
#ifdef _WIN32
  return 0;
#else
  return qint64(getppid());
#endif
}

// The helper's own bound on its life and memory; the worker enforces the same
// bounds from outside and kills it first.
void startWatchdog(int deadlineMs) {
  const qint64 parent = parentProcess();
  std::thread([deadlineMs, parent] {
    const auto start   = std::chrono::steady_clock::now();
    const auto process = QCoreApplication::applicationPid();
    for (;;) {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      if (std::chrono::steady_clock::now() - start >
          std::chrono::milliseconds(deadlineMs + 5000))
        std::_Exit(TimeoutExit);
      if (processMemoryBytes(process) > ConversionHelperMemoryBytes)
        std::_Exit(MemoryExit);
      if (parentEnded(parent)) std::_Exit(TimeoutExit);
    }
  }).detach();
}

int levelType(const QString& format) {
  if (format == "vector") return PLI_XSHLEVEL;
  if (format == "toonzRaster") return TZP_XSHLEVEL;
  return OVL_XSHLEVEL;
}

// The job directory (the helper's workspace) and the scene its in-memory
// levels belong to, set once when the helper starts.
QString& jobDirectory() {
  static QString directory;
  return directory;
}

ToonzScene& helperScene() {
  static ToonzScene scene;
  return scene;
}

QString jobPath(const QString& relative) {
  return QDir(jobDirectory()).filePath(relative);
}

// A level of the helper's scene, which native frame storage needs.
TXshSimpleLevelP helperLevel(const QString& format, TPalette* palette) {
  TXshSimpleLevelP level = new TXshSimpleLevel(L"helper");
  level->setScene(&helperScene());
  level->setType(levelType(format));
  if (palette && format != "rgba8") level->setPalette(palette);
  return level;
}

QJsonObject readJson(const QString& relative) {
  QFile file(jobPath(relative));
  if (!file.open(QIODevice::ReadOnly) || file.size() > MaxRequestBytes)
    throw Error("rejected", "The job request cannot be read.");
  QJsonParseError parse;
  const QJsonDocument document =
      QJsonDocument::fromJson(file.readAll(), &parse);
  if (parse.error != QJsonParseError::NoError || !document.isObject())
    throw Error("rejected", "The job request is not a JSON object.");
  return document.object();
}

class Lines final {
public:
  explicit Lines(QFile& output) : m_output(output) {}
  void write(const QJsonObject& line) {
    const QByteArray bytes =
        QJsonDocument(line).toJson(QJsonDocument::Compact) + '\n';
    if (m_output.write(bytes) != bytes.size() || !m_output.flush())
      std::_Exit(2);
  }

private:
  QFile& m_output;
};

TFrameId frameOf(const QJsonObject& drawing) {
  return TFrameId(drawing.value("number").toInt(),
                  drawing.value("suffix").toString());
}

QJsonObject drawingOf(const TFrameId& frame) {
  return {{"number", frame.getNumber()}, {"suffix", frame.getLetter()}};
}

QString extension(const QString& format) {
  if (format == "vector") return "pli";
  if (format == "toonzRaster") return "tlv";
  if (format == "svg") return "svg";
  return "png";
}

// A level's file inside the job directory; PNG and SVG levels are frame
// sequences.
TFilePath levelFile(const QString& folder, const QString& format) {
  const QString separator = format == "rgba8" || format == "svg" ? ".." : ".";
  return TFilePath(jobPath(folder + "/level" + separator + extension(format))
                       .toStdWString());
}

// The drawing's profile as the worker admits it: one drawing in a level of
// the output format, checked by the worker's own persistence profile.
void requireDrawingProfile(const QString& format, TPalette* palette,
                           const TFrameId& frame, const TImageP& image) {
  TXshSimpleLevelP level = helperLevel(format, palette);
  level->setFrame(frame, image);
  validateDrawingProfile(level.getPointer());
}

QJsonObject vectorCounts(const TVectorImageP& image) {
  int points = 0;
  for (UINT index = 0; index < image->getStrokeCount(); ++index)
    points += image->getStroke(index)->getControlPointCount();
  return {{"strokes", int(image->getStrokeCount())},
          {"control_points", points}};
}

// ----------------------------------------------------------------- convert

VectorizerParameters vectorizerParameters(const QJsonObject& settings) {
  VectorizerParameters parameters;
  const auto number = [&settings](const char* key) {
    return settings.value(key).toDouble();
  };
  const auto flag = [&settings](const char* key) {
    return settings.value(key).toBool();
  };
  parameters.m_isOutline = settings.value("mode") == "outline";
  if (!parameters.m_isOutline) {
    parameters.m_cThreshold           = int(number("threshold"));
    parameters.m_cAccuracy            = int(number("accuracy"));
    parameters.m_cDespeckling         = int(number("despeckling"));
    parameters.m_cMaxThickness        = int(number("max_thickness"));
    parameters.m_cThicknessRatioFirst = number("thickness_ratio_first");
    parameters.m_cThicknessRatioLast  = number("thickness_ratio_last");
    parameters.m_cMakeFrame           = flag("make_frame");
    parameters.m_cPaintFill           = flag("paint_fill");
    parameters.m_cAlignBoundaryStrokesDirection =
        flag("align_boundary_strokes");
    parameters.m_cNaaSource = false;
    return parameters;
  }
  parameters.m_oDespeckling                   = int(number("despeckling"));
  parameters.m_oAccuracy                      = int(number("accuracy"));
  parameters.m_oAdherence                     = int(number("adherence"));
  parameters.m_oAngle                         = int(number("angle"));
  parameters.m_oRelative                      = int(number("relative"));
  parameters.m_oMaxColors                     = int(number("max_colors"));
  parameters.m_oToneThreshold                 = int(number("tone_threshold"));
  parameters.m_oPaintFill                     = flag("paint_fill");
  parameters.m_oAlignBoundaryStrokesDirection = flag("align_boundary_strokes");
  const QJsonArray color = settings.value("transparent_color").toArray();
  parameters.m_oTransparentColor =
      TPixel32(color.at(0).toInt(), color.at(1).toInt(), color.at(2).toInt(),
               color.at(3).toInt());
  return parameters;
}

// Each drawing's place in the requested range, as the editor weights the
// thickness ratio from the first to the last drawing.
double drawingWeight(const QJsonArray& drawings, const TFrameId& frame) {
  const double first = drawings.first().toObject().value("number").toInt() - 1;
  const double last  = drawings.last().toObject().value("number").toInt() - 1;
  const double weight =
      (frame.getNumber() - 1 - first) / std::max(last - first, 1.0);
  return std::min(1.0, std::max(0.0, weight));
}

TVectorImageP vectorizeDrawing(const TImageP& image, const QJsonObject& entry,
                               const VectorizerParameters& parameters,
                               double weight, TPalette* palette) {
  CenterlineConfiguration centerline;
  NewOutlineConfiguration outline;
  VectorizerConfiguration* configuration = &centerline;
  if (parameters.m_isOutline) {
    outline       = parameters.getOutlineConfiguration(weight);
    configuration = &outline;
  } else {
    centerline = parameters.getCenterlineConfiguration(weight);
  }
  const double dpiX = entry.value("dpi_x").toDouble();
  const double dpiY = entry.value("dpi_y").toDouble();
  TAffine dpi;
  if (dpiX > 0 && dpiY > 0)
    dpi = TScale(Stage::inch / dpiX, Stage::inch / dpiY);
  TPointD center;
  if (const TToonzImageP indexed = image)
    center = indexed->getRaster()->getCenterD();
  else if (const TRasterImageP fullcolor = image)
    center = fullcolor->getRaster()->getCenterD();
  configuration->m_affine     = dpi * TTranslation(-center);
  configuration->m_thickScale = norm(dpi * TPointD(1, 0));
  VectorizerCore core;
  TVectorImageP result = core.vectorize(image, *configuration, palette);
  if (result) result->setPalette(palette);
  return result;
}

// What the requested mode cannot keep of this source, named per drawing.
QJsonArray vectorizeLosses(const QString& sourceFormat, bool outline) {
  QJsonArray losses;
  if (sourceFormat == "rgba8" && !outline)
    losses.append(
        "ink_colors: centerline mode maps every stroke of a full-colour "
        "drawing to the style closest to black");
  if (sourceFormat == "rgba8" && outline)
    losses.append(
        "color_quantization: outline mode reduces the drawing to at most "
        "max_colors colours");
  if (sourceFormat == "toonzRaster")
    losses.append(
        "antialiasing: tones become stroke outlines; partial ink coverage is "
        "not kept");
  return losses;
}

// The palette the vector level gets: a clone of a Toonz raster source's, so
// every style id is kept, or a new one.
TPaletteP vectorPalette(const TPalette* source, const QString& sourceFormat) {
  if (sourceFormat == "toonzRaster" && source)
    return TPaletteP(source->clone());
  return TPaletteP(new TPalette());
}

struct Converted final {
  QJsonObject line;
  TImageP image;
};

Converted failedDrawing(const TFrameId& frame, const QString& code,
                        const QString& message) {
  return {{{"drawing", drawingOf(frame)},
           {"outcome", "failed"},
           {"failure",
            QJsonObject{{"code", code}, {"message", message.left(2048)}}}},
          TImageP()};
}

QJsonObject sourceFacts(const TImageP& image, const QJsonObject& entry) {
  QJsonObject facts{{"dpi", entry.value("dpi_x").toDouble()},
                    {"width", 0},
                    {"height", 0},
                    {"content_digest", entry.value("content_digest")}};
  if (const TRasterP raster = image ? image->raster() : TRasterP()) {
    facts.insert("width", raster->getLx());
    facts.insert("height", raster->getLy());
  }
  return facts;
}

// One drawing of a vectorize job: the native vectorizer, then the profile.
Converted convertVectorize(const QJsonObject& request, const TImageP& image,
                           const QJsonObject& entry, TPalette* palette) {
  const TFrameId frame                  = frameOf(entry);
  const QJsonObject settings            = request.value("settings").toObject();
  const VectorizerParameters parameters = vectorizerParameters(settings);
  const QJsonArray drawings             = request.value("drawings").toArray();
  const TVectorImageP result            = vectorizeDrawing(
      image, entry, parameters, drawingWeight(drawings, frame), palette);
  if (!result)
    return failedDrawing(frame, "native_error",
                         "The native vectorizer returned no drawing.");
  requireDrawingProfile("vector", palette, frame, result.getPointer());
  QJsonObject output = vectorCounts(result);
  output.insert("format", "vector");
  return {{{"drawing", drawingOf(frame)},
           {"outcome", "converted"},
           {"output", output},
           {"losses", vectorizeLosses(request.value("source_format").toString(),
                                      parameters.m_isOutline)}},
          TImageP(result.getPointer())};
}

TCamera rasterCamera(const QJsonObject& camera) {
  const int width  = camera.value("width").toInt();
  const int height = camera.value("height").toInt();
  const double dpi = camera.value("dpi").toDouble();
  TCamera result;
  result.setRes(TDimension(width, height));
  result.setSize(TDimensionD(width / dpi, height / dpi));
  return result;
}

// One drawing of a rasterize job through IoCmd::exportedImage: OpenGL over
// an explicit opaque colour for RGBA, the software rasterizer for Toonz
// raster, which then gets the camera DPI the native call leaves unset.
Converted convertRasterize(const QJsonObject& request, const TImageP& image,
                           const QJsonObject& entry, TPalette* palette) {
  const TFrameId frame         = frameOf(entry);
  const QString format         = request.value("output_format").toString();
  const QJsonObject camera     = request.value("camera").toObject();
  const QJsonObject background = request.value("background").toObject();
  TXshSimpleLevelP source      = helperLevel("vector", palette);
  source->setFrame(frame, image);
  IoCmd::ExportLevelOptions options;
  options.m_camera       = rasterCamera(camera);
  options.m_noAntialias  = !request.value("antialias").toBool();
  const QJsonArray color = background.value("color").toArray();
  options.m_bgColor = background.value("kind") == "opaque"
                          ? TPixel32(color.at(0).toInt(), color.at(1).toInt(),
                                     color.at(2).toInt(), 255)
                          : TPixel32::Transparent;
  const TImageP result = IoCmd::exportedImage(
      format == "toonzRaster" ? "tlv" : "png", *source, frame, options);
  if (!result || !result->raster())
    return failedDrawing(frame, "native_error",
                         "The native rasterizer returned no drawing.");
  const double dpi = camera.value("dpi").toDouble();
  if (const TToonzImageP indexed = result) indexed->setDpi(dpi, dpi);
  if (const TRasterImageP fullcolor = result) fullcolor->setDpi(dpi, dpi);
  requireDrawingProfile(format, palette, frame, result);
  return {{{"drawing", drawingOf(frame)},
           {"outcome", "converted"},
           {"output", QJsonObject{{"format", format},
                                  {"width", result->raster()->getLx()},
                                  {"height", result->raster()->getLy()},
                                  {"dpi", dpi}}},
           {"losses", QJsonArray{"vector_editability: strokes become pixels"}}},
          result};
}

// The source drawings of a job: the level snapshot, or the copies of the
// scan files the worker checked and hashed.
class SourceDrawings final {
public:
  explicit SourceDrawings(const QJsonObject& request)
      : m_files(request.value("source_kind") == "files" &&
                request.value("source_format") != "svg") {
    if (m_files) return;
    m_reader = TLevelReaderP(levelFile(
        ConversionFiles::Input, request.value("source_format").toString()));
    m_info   = m_reader ? m_reader->loadInfo() : TLevelP();
    if (!m_info) throw Error("rejected", "The input snapshot cannot be read.");
  }

  TPalette* palette() const { return m_info ? m_info->getPalette() : nullptr; }

  // The decoded drawing, or null when it cannot be decoded or a scan's
  // pixels disagree with the header the worker read.
  TImageP load(const QJsonObject& entry) {
    try {
      return m_files ? loadScan(entry) : loadFrame(entry);
    } catch (...) {
      return TImageP();
    }
  }

private:
  TImageP loadFrame(const QJsonObject& entry) {
    const TImageReaderP reader = m_reader->getFrameReader(frameOf(entry));
    return reader ? reader->load() : TImageP();
  }

  // A TIFF scan through the native TIFF reader; its pixels must have the
  // header's size.
  static TImageP loadTiff(const QJsonObject& entry) {
    const QString path = jobPath(QString(ConversionFiles::Input) + "/" +
                                 entry.value("file").toString());
    const TImageReaderP reader(TFilePath(path.toStdWString()));
    const TRasterImageP decoded = reader ? reader->load() : TImageP();
    const TRasterP pixels       = decoded ? decoded->getRaster() : TRasterP();
    if (!pixels || pixels->getLx() != entry.value("width").toInt() ||
        pixels->getLy() != entry.value("height").toInt())
      return TImageP();
    TRaster32P raster = pixels;
    if (!raster) {
      raster = TRaster32P(pixels->getSize());
      TRop::convert(raster, pixels);
    }
    TRasterImageP image(raster);
    image->setDpi(entry.value("dpi_x").toDouble(),
                  entry.value("dpi_y").toDouble());
    return image;
  }

  static TImageP loadScan(const QJsonObject& entry) {
    if (entry.value("file").toString().endsWith(".tif")) return loadTiff(entry);
    QImageReader reader(jobPath(QString(ConversionFiles::Input) + "/" +
                                entry.value("file").toString()),
                        "png");
    reader.setAutoDetectImageFormat(false);
    const QSize header(entry.value("width").toInt(),
                       entry.value("height").toInt());
    if (reader.size() != header) return TImageP();
    const QImage decoded = reader.read();
    if (decoded.isNull() || decoded.size() != header) return TImageP();
    const QImage image =
        decoded.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    TRaster32P raster(image.width(), image.height());
    for (int y = 0; y < image.height(); ++y) {
      TPixel32* row  = raster->pixels(image.height() - 1 - y);
      const auto* in = reinterpret_cast<const QRgb*>(image.constScanLine(y));
      for (int x = 0; x < image.width(); ++x)
        row[x] =
            TPixel32(qRed(in[x]), qGreen(in[x]), qBlue(in[x]), qAlpha(in[x]));
    }
    TRasterImageP result(raster);
    result->setDpi(entry.value("dpi_x").toDouble(),
                   entry.value("dpi_y").toDouble());
    return result;
  }

  bool m_files;
  TLevelReaderP m_reader;
  TLevelP m_info;
};

bool cleanupKind(const QJsonObject& request) {
  const QString kind = request.value("kind").toString();
  return kind == "cleanup" || kind == "cleanup_preview";
}

QString previewName(const TFrameId& frame) {
  return QString("preview_%1%2.png")
      .arg(frame.getNumber())
      .arg(frame.getLetter());
}

// One drawing of a cleanup job: the captured settings in this helper's
// cleanup parameters; a preview job writes the preview image instead of a
// staged drawing.
Converted convertCleanup(const QJsonObject& request, const TImageP& image,
                         const QJsonObject& entry, TPalette* palette,
                         bool first) {
  const TFrameId frame = frameOf(entry);
  QJsonObject settings = request.value("settings").toObject();
  settings.insert("view", request.value("view"));
  const TRasterImageP source = image;
  if (!source)
    return failedDrawing(frame, "unsupported_type",
                         "Cleanup reads RGBA drawings and scans.");
  CleanedDrawing cleaned = cleanDrawing(
      settings, TRasterImageP(source->cloneImage()),
      TPointD(entry.value("dpi_x").toDouble(), entry.value("dpi_y").toDouble()),
      first, palette);
  const QJsonObject autocenter = settings.value("autocenter").toObject();
  if (cleaned.autocenterFailed &&
      autocenter.value("on_failure") == "fail_drawing")
    return failedDrawing(frame, "autocenter_failed",
                         "The peg holes of the field guide were not found.");
  if (cleaned.empty && settings.value("on_empty_drawing") == "fail_drawing")
    return failedDrawing(frame, "empty_output",
                         "The cleaned drawing holds no line.");
  const TRasterP raster = cleaned.image->raster();
  QJsonObject line{
      {"drawing", drawingOf(frame)},
      {"outcome", "converted"},
      {"registration", cleaned.registration},
      {"output", QJsonObject{{"format", raster && TToonzImageP(cleaned.image)
                                            ? "toonzRaster"
                                            : "rgba8"},
                             {"width", raster ? raster->getLx() : 0},
                             {"height", raster ? raster->getLy() : 0}}},
      {"losses", QJsonArray()}};
  if (request.value("kind") == "cleanup_preview") {
    const QString name = previewName(frame);
    if (!cleaned.preview.save(
            jobPath(QString(ConversionFiles::Output) + "/" + name), "PNG"))
      return failedDrawing(frame, "io_error", "The preview cannot be written.");
    line.insert("preview", name);
    return {line, TImageP()};
  }
  return {line, cleaned.image};
}

// One SVG file as a drawing of the staged vector level, with the losses the
// worker's pre-scan found.
Converted convertSvgImport(const TImageP& image, const QJsonObject& entry,
                           TPalette* palette) {
  const TFrameId frame       = frameOf(entry);
  const TVectorImageP vector = image;
  if (!vector)
    return failedDrawing(frame, "invalid_asset",
                         "The SVG reader returned no vector drawing.");
  vector->setPalette(palette);
  requireDrawingProfile("vector", palette, frame, image);
  QJsonObject output = vectorCounts(vector);
  output.insert("format", "vector");
  return {{{"drawing", drawingOf(frame)},
           {"outcome", "converted"},
           {"output", output},
           {"losses", entry.value("losses").toArray()}},
          image};
}

Converted convertOne(const QJsonObject& request, SourceDrawings& sources,
                     const QJsonObject& entry, TPalette* palette, bool first) {
  const TFrameId frame = frameOf(entry);
  const TImageP image  = sources.load(entry);
  if (!image)
    return failedDrawing(frame, "invalid_asset",
                         "The source drawing cannot be decoded.");
  Converted converted;
  const QString kind = request.value("kind").toString();
  try {
    if (cleanupKind(request))
      converted = convertCleanup(request, image, entry, palette, first);
    else if (kind == "svg_import")
      converted = convertSvgImport(image, entry, palette);
    else if (kind == "vectorize")
      converted = convertVectorize(request, image, entry, palette);
    else
      converted = convertRasterize(request, image, entry, palette);
  } catch (const Error& error) {
    const QString code =
        error.code == "resource_limit" ? error.code : "unsupported_geometry";
    converted = failedDrawing(frame, code, error.message);
  } catch (const TException& error) {
    converted = failedDrawing(frame, "native_error",
                              QString::fromStdWString(error.getMessage()));
  }
  converted.line.insert("source", sourceFacts(image, entry));
  return converted;
}

QJsonObject paletteSummary(const TPalette* palette, int before,
                           const QString& source) {
  if (!palette) return {};
  return {{"source", source},
          {"styles", palette->getStyleCount()},
          {"added", std::max(0, palette->getStyleCount() - before)}};
}

// The palette of the job's output: a clone or a new one for vectorization,
// the source's for rasterization, the cleanup palette's for cleanup, the
// colours the SVG reader collected for SVG import.
TPaletteP outputPalette(const QJsonObject& request, TPalette* source) {
  const QString kind = request.value("kind").toString();
  if (kind == "svg_import")
    return TPaletteP(source ? source->clone() : new TPalette());
  if (kind == "vectorize")
    return vectorPalette(source, request.value("source_format").toString());
  if (cleanupKind(request)) {
    prepareCleanupHelper(request.value("settings").toObject());
    return request.value("output_format") == "rgba8" ? TPaletteP()
                                                     : cleanupOutputPalette();
  }
  return TPaletteP(source);
}

QJsonValue paletteRecord(const QJsonObject& request, const TPaletteP& palette,
                         int stylesBefore) {
  const QString kind = request.value("kind").toString();
  if (kind == "vectorize")
    return paletteSummary(palette.getPointer(), stylesBefore,
                          request.value("source_format") == "toonzRaster"
                              ? "source_clone"
                              : "new");
  if (cleanupKind(request) && palette)
    return paletteSummary(palette.getPointer(), palette->getStyleCount(),
                          "cleanup_palette");
  return QJsonValue();
}

// The snapshot drawings as one PNG level, which Convert2Tlv reads: the
// snapshot itself, or the decoded scans written into a work folder.
TFilePath convertibleLevel(const QJsonObject& request, SourceDrawings& sources,
                           QJsonArray& order) {
  QJsonArray entries = request.value("drawings").toArray();
  std::vector<QJsonObject> sorted;
  for (const QJsonValue& value : entries) sorted.push_back(value.toObject());
  std::sort(sorted.begin(), sorted.end(),
            [](const QJsonObject& a, const QJsonObject& b) {
              return frameOf(a) < frameOf(b);
            });
  for (const QJsonObject& entry : sorted) order.append(entry);
  if (request.value("source_kind") != "files")
    return levelFile(ConversionFiles::Input, "rgba8");
  if (!QDir().mkpath(jobPath("work")))
    throw Error("rejected", "The work folder cannot be created.");
  const TFilePath work = levelFile("work", "rgba8");
  TLevelWriterP writer(work);
  for (const QJsonObject& entry : sorted) {
    const TImageP image = sources.load(entry);
    if (!image) throw Error("rejected", "A scan cannot be decoded.");
    writer->getFrameWriter(frameOf(entry))->save(image);
  }
  return work;
}

int antialiasType(const QString& mode) {
  if (mode == "add") return 1;
  return mode == "remove" ? 2 : 0;
}

// RGBA line drawings to an unpainted Toonz raster level through the
// native Convert2Tlv, one line per drawing in drawing-id order.
QJsonObject convertToToonzRaster(const QJsonObject& request, Lines& lines) {
  SourceDrawings sources(request);
  QJsonArray order;
  const TFilePath input      = convertibleLevel(request, sources, order);
  const QJsonObject settings = request.value("settings").toObject();
  int converted = 0, failed = 0;
  {
    Convert2Tlv converter(
        input, TFilePath(),
        TFilePath(jobPath(ConversionFiles::Output).toStdWString()), "level", -1,
        -1, settings.value("autoclose").toBool(), TFilePath(),
        settings.value("color_tolerance").toInt(),
        antialiasType(settings.value("antialias").toString()),
        settings.value("antialias_value").toInt(), false, false,
        settings.value("dpi").toDouble());
    std::string message;
    if (!converter.init(message))
      throw Error("rejected", QString::fromStdString(message));
    const int count = converter.getFramesToConvertCount();
    for (int index = 0; index < count && index < order.size(); ++index) {
      const QJsonObject entry = order.at(index).toObject();
      const TFrameId frame    = frameOf(entry);
      if (!converter.convertNext(message)) {
        Converted result = failedDrawing(frame, "native_error",
                                         QString::fromStdString(message));
        lines.write(result.line);
        ++failed;
        break;
      }
      lines.write(QJsonObject{
          {"drawing", drawingOf(frame)},
          {"outcome", "converted"},
          {"output", QJsonObject{{"format", "toonzRaster"}}},
          {"losses",
           QJsonArray{"painted_areas: the level is unpainted; paint 0 "
                      "everywhere"}},
          {"source",
           QJsonObject{{"dpi", entry.value("dpi_x").toDouble()},
                       {"width", entry.value("width").toInt()},
                       {"height", entry.value("height").toInt()},
                       {"content_digest", entry.value("content_digest")}}}});
      ++converted;
    }
  }
  return {{"status", "converted"},
          {"converted", converted},
          {"failed", failed},
          {"gl_used", false},
          {"palette", QJsonValue()}};
}

int envelopeStrokes(const TVectorImageP& image) {
  int count = 0;
  for (UINT index = 0; index < image->getStrokeCount(); ++index)
    if (!image->getStroke(index)->getOpacityProfile().empty()) ++count;
  return count;
}

std::unique_ptr<TPropertyGroup> svgProperties(const QJsonObject& settings) {
  std::unique_ptr<TPropertyGroup> properties(Tiio::makeWriterProperties("svg"));
  auto* mode =
      dynamic_cast<TEnumProperty*>(properties->getProperty("Stroke Mode"));
  auto* quality =
      dynamic_cast<TEnumProperty*>(properties->getProperty("Outline Quality"));
  auto* scale = dynamic_cast<TIntProperty*>(
      properties->getProperty("Opacity Raster Scale"));
  if (!mode || !quality || !scale)
    throw Error("rejected", "The native SVG writer is unavailable.");
  mode->setValue(settings.value("stroke_mode") == "outline" ? L"Outline"
                                                            : L"Centerline");
  quality->setValue(L"High");
  scale->setValue(settings.value("opacity_raster_scale").toInt());
  return properties;
}

// One SVG file per vector drawing with the native writer; strokes with an
// opacity envelope are rasterized by it and listed per drawing.
QJsonObject convertSvgExport(const QJsonObject& request, Lines& lines) {
  SourceDrawings sources(request);
  const auto properties = svgProperties(request.value("settings").toObject());
  int converted = 0, failed = 0;
  {
    TLevelWriterP writer(levelFile(ConversionFiles::Output, "svg"),
                         properties.get());
    for (const QJsonValue& value : request.value("drawings").toArray()) {
      const QJsonObject entry    = value.toObject();
      const TFrameId frame       = frameOf(entry);
      const TVectorImageP vector = sources.load(entry);
      if (!vector) {
        lines.write(failedDrawing(frame, "invalid_asset",
                                  "The snapshot drawing cannot be decoded.")
                        .line);
        ++failed;
        continue;
      }
      vector->setPalette(sources.palette());
      const int rasterized = envelopeStrokes(vector);
      writer->getFrameWriter(frame)->save(TImageP(vector.getPointer()));
      QJsonArray losses;
      if (rasterized > 0)
        losses.append(QString("opacity_envelopes_rasterized: %1 strokes "
                              "written as images")
                          .arg(rasterized));
      lines.write(QJsonObject{
          {"drawing", drawingOf(frame)},
          {"outcome", "converted"},
          {"output", QJsonObject{{"format", "svg"},
                                 {"strokes", int(vector->getStrokeCount())}}},
          {"losses", losses},
          {"source", sourceFacts(TImageP(vector.getPointer()), entry)}});
      ++converted;
    }
  }
  return {{"status", "converted"},
          {"converted", converted},
          {"failed", failed},
          {"gl_used", true},
          {"palette", QJsonValue()}};
}

// The convert step: decode the source, convert each drawing, write the
// staged level with the native writer (a preview job writes preview images)
// and report one line per drawing.
QJsonObject convert(const QJsonObject& request, Lines& lines) {
  if (request.value("kind") == "to_toonz_raster")
    return convertToToonzRaster(request, lines);
  if (request.value("kind") == "svg_export")
    return convertSvgExport(request, lines);
  const QString outputFormat = request.value("output_format").toString();
  SourceDrawings sources(request);
  TPaletteP palette      = outputPalette(request, sources.palette());
  const int stylesBefore = palette ? palette->getStyleCount() : 0;
  Preferences::instance()->setValue(rasterizeAntialias,
                                    request.value("antialias").toBool(), false);
  const bool staging = request.value("kind") != "cleanup_preview";
  TLevelWriterP writer;
  if (staging) {
    writer = TLevelWriterP(levelFile(ConversionFiles::Output, outputFormat));
    if (!writer) throw Error("rejected", "The native level writer is missing.");
    if (outputFormat != "rgba8") writer->setPalette(palette.getPointer());
  }
  int converted = 0, failed = 0;
  for (const QJsonValue& value : request.value("drawings").toArray()) {
    Converted result =
        convertOne(request, sources, value.toObject(), palette.getPointer(),
                   converted + failed == 0);
    lines.write(result.line);
    if (result.line.value("outcome") != "converted") {
      ++failed;
      if (request.value("on_drawing_failure") == "fail_job") break;
      continue;
    }
    if (staging)
      writer->getFrameWriter(frameOf(value.toObject()))->save(result.image);
    ++converted;
  }
  writer = TLevelWriterP();
  return {{"status", "converted"},
          {"converted", converted},
          {"failed", failed},
          {"gl_used",
           request.value("kind") == "rasterize" && outputFormat == "rgba8"},
          {"palette", paletteRecord(request, palette, stylesBefore)}};
}

// ------------------------------------------------------------------ verify

QString fileDigest(const QString& path, qint64& size) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly))
    throw Error("unverified", "A staged file cannot be read.");
  QCryptographicHash hash(QCryptographicHash::Sha256);
  if (!hash.addData(&file))
    throw Error("unverified", "A staged file cannot be read.");
  size = file.size();
  return QString::fromLatin1(hash.result().toHex());
}

QJsonArray stagedFiles() {
  QDir folder(jobPath(ConversionFiles::Output));
  QJsonArray files;
  for (const QFileInfo& info :
       folder.entryInfoList(QDir::Files | QDir::NoDotAndDotDot, QDir::Name)) {
    qint64 size          = 0;
    const QString digest = fileDigest(info.absoluteFilePath(), size);
    files.append(QJsonObject{
        {"name", info.fileName()}, {"sha256", digest}, {"size_bytes", size}});
  }
  return files;
}

QJsonObject verifiedDrawing(const TFrameId& frame, const TImageP& image) {
  QJsonObject row{{"drawing", drawingOf(frame)},
                  {"content_digest", drawingContentDigest(image)},
                  {"strokes", QJsonValue()},
                  {"control_points", QJsonValue()},
                  {"width", QJsonValue()},
                  {"height", QJsonValue()},
                  {"dpi", QJsonValue()}};
  if (const TVectorImageP vector = image) {
    const QJsonObject counts = vectorCounts(vector);
    row.insert("strokes", counts.value("strokes"));
    row.insert("control_points", counts.value("control_points"));
  } else if (const TRasterP raster = image->raster()) {
    double dpiX = 0, dpiY = 0;
    if (const TToonzImageP indexed = image) indexed->getDpi(dpiX, dpiY);
    if (const TRasterImageP fullcolor = image) fullcolor->getDpi(dpiX, dpiY);
    row.insert("width", raster->getLx());
    row.insert("height", raster->getLy());
    row.insert("dpi", dpiX);
  }
  return row;
}

// The verify step, in a fresh process: decode every staged drawing, require
// the expected drawing ids and the worker's persistence profile for the
// whole level, and record each file's and each drawing's digest.
// A preview job's verification: every preview the convert step named
// decodes as a PNG within the preview bound.
QJsonObject verifyPreviews() {
  const QJsonArray expected =
      readJson(ConversionFiles::Verify).value("drawings").toArray();
  QJsonArray drawings;
  for (const QJsonValue& value : expected) {
    const QString name = value.toObject().value("preview").toString();
    const QImage image(jobPath(QString(ConversionFiles::Output) + "/" + name),
                       "PNG");
    if (image.isNull() ||
        std::max(image.width(), image.height()) > CleanupPreviewSide)
      throw Error("unverified", "A preview cannot be decoded.");
    drawings.append(QJsonObject{{"drawing", value.toObject().value("drawing")},
                                {"preview", name},
                                {"width", image.width()},
                                {"height", image.height()}});
  }
  return {{"status", "verified"},
          {"files", stagedFiles()},
          {"drawings", drawings},
          {"palette_styles", 0}};
}

// An SVG export's verification: every staged SVG file is well-formed XML
// with an svg root.
QJsonObject verifySvgFiles() {
  const QJsonArray files = stagedFiles();
  QJsonArray drawings =
      readJson(ConversionFiles::Verify).value("drawings").toArray();
  for (const QJsonValue& value : files) {
    QFile file(jobPath(QString(ConversionFiles::Output) + "/" +
                       value.toObject().value("name").toString()));
    if (!file.open(QIODevice::ReadOnly))
      throw Error("unverified", "A staged SVG cannot be read.");
    QXmlStreamReader xml(&file);
    if (!xml.readNextStartElement() || xml.name() != QLatin1String("svg"))
      throw Error("unverified", "A staged SVG has no svg root.");
    while (!xml.atEnd()) xml.readNext();
    if (xml.hasError())
      throw Error("unverified", "A staged SVG is not well-formed XML.");
  }
  if (files.size() != drawings.size())
    throw Error("unverified",
                "The staged SVG files do not match the drawings.");
  QJsonArray rows;
  for (const QJsonValue& drawing : drawings)
    rows.append(QJsonObject{{"drawing", drawing}});
  return {{"status", "verified"},
          {"files", files},
          {"drawings", rows},
          {"palette_styles", 0}};
}

QJsonObject verify(const QJsonObject& request) {
  if (request.value("kind") == "cleanup_preview") return verifyPreviews();
  if (request.value("kind") == "svg_export") return verifySvgFiles();
  const QString format = request.value("output_format").toString();
  const QJsonArray expected =
      readJson(ConversionFiles::Verify).value("drawings").toArray();
  const QJsonArray files = stagedFiles();
  TLevelReaderP reader(levelFile(ConversionFiles::Output, format));
  const TLevelP info = reader ? reader->loadInfo() : TLevelP();
  if (!info || info->getFrameCount() != expected.size())
    throw Error("unverified",
                "The staged level does not hold the converted drawings.");
  TXshSimpleLevelP level = helperLevel(format, info->getPalette());
  QJsonArray drawings;
  for (const QJsonValue& value : expected) {
    const TFrameId frame            = frameOf(value.toObject());
    const TImageReaderP frameReader = reader->getFrameReader(frame);
    const TImageP image = frameReader ? frameReader->load() : TImageP();
    if (!image)
      throw Error("unverified", "A staged drawing cannot be decoded.");
    if (format != "rgba8") image->setPalette(info->getPalette());
    level->setFrame(frame, image);
    drawings.append(verifiedDrawing(frame, image));
  }
  validateDrawingProfile(level.getPointer());
  const TPalette* palette = info->getPalette();
  return {{"status", "verified"},
          {"files", files},
          {"drawings", drawings},
          {"palette_styles", palette ? palette->getStyleCount() : 0}};
}

// Test faults of the convert and verify steps: crash and hang reach the
// worker's bounds, bad-output changes a staged file after it was written.
void conversionFault(const QString& fault, const QString& role) {
#ifdef BUILD_UI_PORT_TESTS
  if (fault == role + "-crash") std::abort();
  if (fault == role + "-hang")
    for (;;) std::this_thread::sleep_for(std::chrono::seconds(1));
#else
  Q_UNUSED(fault);
  Q_UNUSED(role);
#endif
}

void corruptOutput(const QString& fault) {
#ifdef BUILD_UI_PORT_TESTS
  if (fault != "bad-output") return;
  QDir folder(jobPath(ConversionFiles::Output));
  for (const QFileInfo& info : folder.entryInfoList(QDir::Files)) {
    QFile file(info.absoluteFilePath());
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate))
      file.write("not a level");
  }
#else
  Q_UNUSED(fault);
#endif
}

}  // namespace

QJsonObject conversionHelperRefusal(const QString& code,
                                    const QString& message) {
  return {
      {"status", "refused"}, {"code", code}, {"message", message.left(512)}};
}

int runConversionHelper(Context& context, const QString& role, QFile& output) {
  Lines lines(output);
  jobDirectory() = context.workspace();
  helperScene().setProject(context.project());
  QJsonObject request;
  try {
    request = readJson(ConversionFiles::Request);
  } catch (const Error& error) {
    lines.write(conversionHelperRefusal(error.code, error.message));
    return 0;
  }
  startWatchdog(request.value("deadline_ms").toInt(ConversionMaxDeadlineMs));
  QString fault;
#ifdef BUILD_UI_PORT_TESTS
  fault = context.childFault;
  if (role == "convert") injectChildFault(fault);
#else
  Q_UNUSED(context);
#endif
  conversionFault(fault, role);
  try {
    if (role == "convert") {
      const QJsonObject summary = convert(request, lines);
      corruptOutput(fault);
      lines.write(summary);
    } else {
      lines.write(verify(request));
    }
  } catch (const Error& error) {
    lines.write(conversionHelperRefusal(error.code, error.message));
  } catch (const TException& error) {
    lines.write(conversionHelperRefusal(
        "native", QString::fromStdWString(error.getMessage())));
  } catch (const std::exception& error) {
    lines.write(conversionHelperRefusal("native", error.what()));
  } catch (...) {
    lines.write(
        conversionHelperRefusal("native", "Unrecognized native error."));
  }
  return 0;
}

}  // namespace GroundzeroAutomation
