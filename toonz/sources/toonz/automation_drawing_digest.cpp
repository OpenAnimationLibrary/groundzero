#include "automation_drawing_digest.h"
#include "automation_files.h"
#include "automation_vector_opacity.h"

#include "texception.h"
#include "tlevel_io.h"
#include "tmetaimage.h"
#include "tpalette.h"
#include "tregion.h"
#include "trasterimage.h"
#include "tstroke.h"
#include "ttoonzimage.h"
#include "tvectorimage.h"
#include "toonz/txshsimplelevel.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <vector>

namespace GroundzeroAutomation {
namespace {

QString decimal(double value) { return QString::number(value, 'g', 17); }

QString sha256(const QByteArray& bytes) {
  return "sha256:" + QString::fromLatin1(QCryptographicHash::hash(
                                             bytes, QCryptographicHash::Sha256)
                                             .toHex());
}

QString recordDigest(const QJsonObject& record) {
  return sha256(QJsonDocument(record).toJson(QJsonDocument::Compact));
}

// A TVariant as JSON with its map keys sorted (QJsonObject sorts them), so the
// interning order of TStringId, which orders TVariantMap and the bytes of a
// .tzm file, drops out. Scalars are tagged strings, so a string "1" and the
// number 1 stay apart.
QJsonValue canonicalVariant(const TVariant& value) {
  switch (value.getType()) {
  case TVariant::Bool:
    return value.getBool();
  case TVariant::Double:
    return "n:" + decimal(value.getDouble());
  case TVariant::String:
    return "s:" + QString::fromStdString(value.getString());
  case TVariant::List: {
    QJsonArray items;
    for (const TVariant& item : value.getList())
      items.append(canonicalVariant(item));
    return items;
  }
  case TVariant::Map: {
    QJsonObject fields;
    for (const auto& field : value.getMap())
      fields.insert(QString::fromStdString(field.first.str()),
                    canonicalVariant(field.second));
    return fields;
  }
  case TVariant::None:
  default:
    return QJsonValue::Null;
  }
}

QJsonObject metaRecord(const TMetaImage& image) {
  QJsonArray objects;
  TMetaImage::Reader reader(image);
  for (TMetaObjectListCW::iterator object = reader->begin();
       object != reader->end(); ++object)
    if (*object) objects.append(metaObjectRecord(**object));
  return {{"format", "meta"}, {"objects", objects}};
}

// The first stroke index of every group enclosing each stroke, outermost
// first, as the native group ids nest (TVectorImage::getCommonGroupDepth).
std::vector<std::vector<int>> groupPaths(const TVectorImage& image) {
  std::vector<std::vector<int>> paths;
  std::vector<int> stack;
  for (UINT index = 0; index < image.getStrokeCount(); ++index) {
    const int depth = image.getGroupDepth(index);
    const int common =
        index == 0 ? 0
                   : std::min({depth, int(stack.size()),
                               image.getCommonGroupDepth(index - 1, index)});
    stack.resize(std::max(common, 0));
    while (int(stack.size()) < depth) stack.push_back(int(index));
    paths.push_back(stack);
  }
  return paths;
}

// A name for each native enum value; a value native does not define keeps its
// number, so it still changes the digest.
QString enumName(int value, const QStringList& names) {
  return value >= 0 && value < names.size() ? names[value]
                                            : QString::number(value);
}

QJsonObject outlineRecord(const TStroke::OutlineOptions& options) {
  return {
      {"cap", enumName(options.m_capStyle, {"butt", "round", "projecting"})},
      {"join", enumName(options.m_joinStyle, {"miter", "round", "bevel"})},
      {"miter_lower", decimal(options.m_miterLower)},
      {"miter_upper", decimal(options.m_miterUpper)},
      {"pattern_frame_offset", options.m_patternFrameOffset},
      {"pattern_frame_step", options.m_patternFrameStep}};
}

QJsonObject strokeRecord(const TStroke& stroke, const QJsonArray& groupPath) {
  QJsonArray points;
  for (int index = 0; index < stroke.getControlPointCount(); ++index) {
    const TThickPoint point = stroke.getControlPoint(index);
    points.append(
        QJsonArray{decimal(point.x), decimal(point.y), decimal(point.thick)});
  }
  QJsonArray knots;
  for (const TPointD& knot : stroke.getOpacityProfile())
    knots.append(QJsonArray{decimal(knot.x), decimal(knot.y)});
  return {{"points", points},
          {"style", stroke.getStyle()},
          {"closed", stroke.isSelfLoop()},
          {"opacity", decimal(stroke.getOpacity())},
          {"opacity_knots", knots},
          {"outline", outlineRecord(stroke.outlineOptions())},
          {"group_path", groupPath}};
}

QJsonArray strokeRecords(const TVectorImage& image, int first, int count,
                         int outerDepth) {
  const auto paths = groupPaths(image);
  QJsonArray strokes;
  for (int index = first; index < first + count; ++index) {
    QJsonArray path;
    const auto& groups = paths[index];
    for (size_t level = size_t(std::max(outerDepth, 0)); level < groups.size();
         ++level)
      path.append(groups[level] - first);
    strokes.append(strokeRecord(*image.getStroke(index), path));
  }
  return strokes;
}

void appendRegion(QJsonArray& regions, TRegion* region, int depth,
                  const QHash<const TStroke*, int>& indices) {
  std::vector<int> boundary;
  for (UINT edge = 0; edge < region->getEdgeCount(); ++edge)
    boundary.push_back(indices.value(region->getEdge(edge)->m_s, -1));
  std::sort(boundary.begin(), boundary.end());
  QJsonArray edges;
  for (int index : boundary) edges.append(index);
  regions.append(QJsonObject{
      {"style", region->getStyle()}, {"depth", depth}, {"edges", edges}});
  for (UINT child = 0; child < region->getSubregionCount(); ++child)
    appendRegion(regions, region->getSubregion(child), depth + 1, indices);
}

QJsonArray regionRecords(const TVectorImage& image) {
  const TVectorImageP clone = image.clone();
  clone->findRegions();
  QHash<const TStroke*, int> indices;
  for (UINT index = 0; index < clone->getStrokeCount(); ++index)
    indices.insert(clone->getStroke(index), int(index));
  QJsonArray regions;
  for (UINT index = 0; index < clone->getRegionCount(); ++index)
    appendRegion(regions, clone->getRegion(index), 0, indices);
  return regions;
}

QJsonObject vectorRecord(const TVectorImage& image) {
  return {{"format", "vector"},
          {"gap_tolerance_centi", gapToleranceCenti(image)},
          {"strokes", strokeRecords(image, 0, int(image.getStrokeCount()), 0)},
          {"regions", regionRecords(image)}};
}

QJsonArray rectRecord(const TRect& rect) {
  return {rect.x0, rect.y0, rect.x1, rect.y1};
}

QString rgbaPixels(const TRaster32P& raster) {
  QCryptographicHash hash(QCryptographicHash::Sha256);
  QByteArray row(raster->getLx() * 4, Qt::Uninitialized);
  raster->lock();
  for (int y = 0; y < raster->getLy(); ++y) {
    const TPixel32* pixel = raster->pixels(y);
    for (int x = 0; x < raster->getLx(); ++x, ++pixel) {
      row[4 * x]     = char(pixel->r);
      row[4 * x + 1] = char(pixel->g);
      row[4 * x + 2] = char(pixel->b);
      row[4 * x + 3] = char(pixel->m);
    }
    hash.addData(row);
  }
  raster->unlock();
  return QString::fromLatin1(hash.result().toHex());
}

QString toonzPixels(const TRasterCM32P& raster) {
  QCryptographicHash hash(QCryptographicHash::Sha256);
  QByteArray row(raster->getLx() * 5, Qt::Uninitialized);
  raster->lock();
  for (int y = 0; y < raster->getLy(); ++y) {
    const TPixelCM32* pixel = raster->pixels(y);
    for (int x = 0; x < raster->getLx(); ++x, ++pixel) {
      const int ink = pixel->getInk(), paint = pixel->getPaint();
      row[5 * x]     = char(ink >> 8);
      row[5 * x + 1] = char(ink & 0xff);
      row[5 * x + 2] = char(paint >> 8);
      row[5 * x + 3] = char(paint & 0xff);
      row[5 * x + 4] = char(pixel->getTone());
    }
    hash.addData(row);
  }
  raster->unlock();
  return QString::fromLatin1(hash.result().toHex());
}

QJsonObject rasterRecord(const QString& format, const TRasterP& raster,
                         const TRect& savebox, const QString& pixels) {
  return {{"format", format},
          {"width", raster->getLx()},
          {"height", raster->getLy()},
          {"savebox", rectRecord(savebox)},
          {"pixels_sha256", pixels}};
}

// A quantized drawing is a fixed point after one trip; a vector stroke whose
// first or last chunk the PLI reader nudges (readThickQuadraticChainTag)
// needs a second. More than this is a native defect, not a drawing.
constexpr int kMaxRoundTrips = 4;

[[noreturn]] void refuseRoundTrip(const QString& message) {
  throw Error("native_error",
              "The drawing does not survive its native file format; nothing "
              "changed. " +
                  message,
              {{"reason", "canonical_round_trip"}});
}

// The level file name the package save uses for the drawing's format.
QString levelFile(const TImageP& image) {
  if (TVectorImageP(image)) return "drawing.pli";
  if (dynamic_cast<const TMetaImage*>(image.getPointer())) return "drawing.tzm";
  throw Error("unsupported_type",
              "Only vector and META drawings are made canonical by a native "
              "round trip");
}

// A META drawing has no palette: palette is then null and nothing is set.
TImageP withPalette(const TImageP& image, TPalette* palette) {
  TImageP copy(image->cloneImage());
  if (palette) copy->setPalette(palette);
  return copy;
}

// The bytes of one drawing as the package save writes it: a one-frame level
// through the native level writer of its format.
QByteArray encode(const TImageP& image, TPalette* palette,
                  const TFrameId& frame, const QString& path) {
  {
    TLevelWriterP writer(TFilePath(path.toStdWString()));
    if (!writer) refuseRoundTrip("The native level writer is unavailable.");
    if (palette) writer->setPalette(palette);
    const TImageWriterP frameWriter = writer->getFrameWriter(frame);
    if (!frameWriter)
      refuseRoundTrip("The native frame writer is unavailable.");
    frameWriter->save(withPalette(image, palette));
    writer->finalize();
  }
  const TFilePath written =
      TFilePath(path.toStdWString()).getDots() == ".."
          ? TFilePath(path.toStdWString()).withFrame(frame)
          : TFilePath(path.toStdWString());
  QFile file;
  if (openApprovedFile(file, written.getQString()) != OpenResult::Opened)
    refuseRoundTrip("The native level writer wrote nothing.");
  const QByteArray bytes = file.readAll();
  if (bytes.isEmpty())
    refuseRoundTrip("The native level writer wrote nothing.");
  return bytes;
}

// The drawing as the package reopen restores it: decoded by the level
// reader, with the level palette.
TImageP decode(const QString& path, const TFrameId& frame, TPalette* palette) {
  TLevelReaderP reader(TFilePath(path.toStdWString()));
  if (!reader) refuseRoundTrip("The native level reader is unavailable.");
  const TLevelP info = reader->loadInfo();
  if (!info || info->getFrameCount() != 1)
    refuseRoundTrip("The native level reader found no single drawing.");
  const TImageReaderP frameReader = reader->getFrameReader(frame);
  const TImageP image = frameReader ? frameReader->load() : TImageP();
  if (!image) refuseRoundTrip("The native level reader decoded no drawing.");
  if (palette) image->setPalette(palette);
  return image;
}

}  // namespace

CanonicalDrawing canonicalDrawing(const Context& context,
                                  const TImageP& candidate, TPalette* palette,
                                  const TFrameId& frame) {
  if (!candidate) refuseRoundTrip("A drawing is required.");
  const QString name = levelFile(candidate);
  if (!palette && TVectorImageP(candidate))
    refuseRoundTrip("A vector drawing needs its level palette.");
  PrivateDirectory scratch(context.scratchDirectory() + "/canonical-XXXXXX");
  if (!scratch.isValid())
    refuseRoundTrip("Cannot create a private round-trip folder.");
  try {
    QString path = scratch.filePath("0/" + name);
    QDir().mkpath(scratch.filePath("0"));
    QByteArray bytes = encode(candidate, palette, frame, path);
    for (int trip = 1; trip <= kMaxRoundTrips; ++trip) {
      const TImageP decoded = decode(path, frame, palette);
      path = scratch.filePath(QString::number(trip) + "/" + name);
      QDir().mkpath(scratch.filePath(QString::number(trip)));
      const QByteArray again = encode(decoded, palette, frame, path);
      if (again == bytes) return {decoded, trip};
      bytes = again;
    }
  } catch (const Error&) {
    throw;
  } catch (const TException& error) {
    refuseRoundTrip(QString::fromStdWString(error.getMessage()));
  } catch (const std::exception& error) {
    refuseRoundTrip(QString::fromLocal8Bit(error.what()));
  }
  refuseRoundTrip("The native encoding did not reach a fixed point.");
}

int gapToleranceCenti(const TVectorImage& image) {
  return int(std::lround(image.getAutocloseTolerance() * 100));
}

QString drawingContentDigest(const TImageP& image) {
  if (const TVectorImageP vector = image)
    return recordDigest(vectorRecord(*vector));
  if (const TToonzImageP toonz = image) {
    double dpiX = 0, dpiY = 0;
    toonz->getDpi(dpiX, dpiY);
    QJsonObject record =
        rasterRecord("toonzRaster", toonz->getRaster(), toonz->getSavebox(),
                     toonzPixels(toonz->getRaster()));
    record.insert("dpi", QJsonArray{decimal(dpiX), decimal(dpiY)});
    return recordDigest(record);
  }
  if (const TRasterImageP fullcolor = image) {
    const TRaster32P raster = fullcolor->getRaster();
    if (raster)
      return recordDigest(rasterRecord("rgba8", raster, fullcolor->getSavebox(),
                                       rgbaPixels(raster)));
  }
  if (const auto* meta = dynamic_cast<const TMetaImage*>(image.getPointer()))
    return recordDigest(metaRecord(*meta));
  throw Error("unsupported_type",
              "Only vector, RGBA8, Toonz raster and META drawings have a "
              "content digest");
}

QJsonObject metaObjectRecord(const TMetaObject& object) {
  return {{"type", QString::fromStdString(object.getTypeName())},
          {"data", canonicalVariant(object.data())}};
}

void limitColoursToAlpha(const TRaster32P& raster) {
  raster->lock();
  for (int y = 0; y < raster->getLy(); ++y) {
    TPixel32* pixel = raster->pixels(y);
    for (int x = 0; x < raster->getLx(); ++x, ++pixel) {
      pixel->r = std::min(pixel->r, pixel->m);
      pixel->g = std::min(pixel->g, pixel->m);
      pixel->b = std::min(pixel->b, pixel->m);
    }
  }
  raster->unlock();
}

void requireReopenedDrawings(TXshSimpleLevel& level, const QJsonObject& entry) {
  const QJsonObject where{{"section", "drawings"},
                          {"level", entry.value("name")}};
  const QJsonValue opacity = entry.value("stroke_opacity_sha256");
  if (opacity.isString() &&
      vectorLevelOpacityDigest(level) != opacity.toString())
    throw Error("invalid_package",
                "Reopened stroke opacity differs from the source level.",
                where);
  for (const QJsonValue& value : entry.value("drawings").toArray()) {
    const QJsonObject drawing = value.toObject();
    const QJsonValue recorded = drawing.value("content_digest");
    if (recorded.isUndefined()) continue;
    const TFrameId frame(drawing.value("number").toInt(),
                         drawing.value("suffix").toString());
    const TImageP image = level.getFrame(frame, false);
    if (image && drawingContentDigest(image) == recorded.toString()) continue;
    QJsonObject details = where;
    details.insert("drawing", QJsonObject{{"number", frame.getNumber()},
                                          {"suffix", frame.getLetter()}});
    throw Error("invalid_package",
                "A reopened drawing differs from the drawing that was saved.",
                details);
  }
}

QString vectorStrokesDigest(const TVectorImage& image, int first, int count,
                            int outerDepth) {
  return recordDigest(
      {{"format", "vector_strokes"},
       {"strokes", strokeRecords(image, first, count, outerDepth)}});
}

}  // namespace GroundzeroAutomation
