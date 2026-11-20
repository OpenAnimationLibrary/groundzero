// The helper side of a conversion job: one process per step, started by the
// worker as `--conversion-helper convert` and then, on a fresh process,
// `--conversion-helper verify`, in the job directory (its workspace). It
// reads only that directory and answers with bounded JSON lines; its crash,
// hang or memory growth ends only the helper.

#include "automation_conversion.h"

#include "automation_drawing.h"
#include "automation_drawing_digest.h"
#include "automation_shared_parse.h"
#include "exportlevelcommand.h"

#include "tcolorstyles.h"
#include "texception.h"
#include "tlevel_io.h"
#include "tpalette.h"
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
#include <QJsonDocument>

#include <chrono>
#include <cmath>
#include <cstdlib>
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
  return "png";
}

// A level's file inside the job directory; PNG levels are frame sequences.
TFilePath levelFile(const QString& folder, const QString& format) {
  const QString separator = format == "rgba8" ? ".." : ".";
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

Converted convertOne(const QJsonObject& request, TLevelReaderP& reader,
                     const QJsonObject& entry, TPalette* palette) {
  const TFrameId frame = frameOf(entry);
  TImageP image;
  try {
    const TImageReaderP frameReader = reader->getFrameReader(frame);
    if (frameReader) image = frameReader->load();
  } catch (...) {
    image = TImageP();
  }
  if (!image)
    return failedDrawing(frame, "invalid_asset",
                         "The snapshot drawing cannot be decoded.");
  Converted converted;
  try {
    converted = request.value("kind") == "vectorize"
                    ? convertVectorize(request, image, entry, palette)
                    : convertRasterize(request, image, entry, palette);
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

// The convert step: decode the snapshot, convert each drawing, write the
// staged level with the native writer and report one line per drawing.
QJsonObject convert(const QJsonObject& request, Lines& lines) {
  const QString sourceFormat = request.value("source_format").toString();
  const QString outputFormat = request.value("output_format").toString();
  TLevelReaderP reader(levelFile(ConversionFiles::Input, sourceFormat));
  const TLevelP info = reader ? reader->loadInfo() : TLevelP();
  if (!info) throw Error("rejected", "The input snapshot cannot be read.");
  const bool vectorize   = request.value("kind") == "vectorize";
  TPaletteP palette      = vectorize
                               ? vectorPalette(info->getPalette(), sourceFormat)
                               : TPaletteP(info->getPalette());
  const int stylesBefore = palette ? palette->getStyleCount() : 0;
  Preferences::instance()->setValue(rasterizeAntialias,
                                    request.value("antialias").toBool(), false);
  TLevelWriterP writer(levelFile(ConversionFiles::Output, outputFormat));
  if (!writer) throw Error("rejected", "The native level writer is missing.");
  if (outputFormat != "rgba8") writer->setPalette(palette.getPointer());
  int converted = 0, failed = 0;
  for (const QJsonValue& value : request.value("drawings").toArray()) {
    Converted result =
        convertOne(request, reader, value.toObject(), palette.getPointer());
    lines.write(result.line);
    if (!result.image) {
      ++failed;
      if (request.value("on_drawing_failure") == "fail_job") break;
      continue;
    }
    writer->getFrameWriter(frameOf(value.toObject()))->save(result.image);
    ++converted;
  }
  writer = TLevelWriterP();
  return {
      {"status", "converted"},
      {"converted", converted},
      {"failed", failed},
      {"gl_used", !vectorize && outputFormat == "rgba8"},
      {"palette",
       vectorize ? QJsonValue(paletteSummary(
                       palette.getPointer(), stylesBefore,
                       sourceFormat == "toonzRaster" ? "source_clone" : "new"))
                 : QJsonValue()}};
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
QJsonObject verify(const QJsonObject& request) {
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
