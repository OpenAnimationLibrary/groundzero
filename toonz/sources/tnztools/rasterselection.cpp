

#include "tools/rasterselection.h"
#include <QPainterPath>
#include <type_traits>
#include "tcolorstyles.h"
#include "rasterselectionrestore.h"
#include "rasterselectionmask.h"
#include "rasterselectionplacement.h"
#include "selectioncanvas.h"
#include "tdoubleparam.h"
#include "toonz/levelproperties.h"
#include "toonz/levelset.h"
#include "toonz/tscenehandle.h"
#include "toonz/txshleveltypes.h"
#include <memory>
#include "tools/tool.h"
#include "tools/toolutils.h"
#include "tools/toolhandle.h"
#include "tpaletteutil.h"
#include "trop.h"
#include "drawutil.h"
#include "tconvert.h"
#include "timagecache.h"
#include "tpixelutils.h"
#include "toonzqt/rasterimagedata.h"
#include "toonzqt/strokesdata.h"
#include "toonzqt/selectioncommandids.h"
#include "toonzqt/tselectionhandle.h"
#include "toonzqt/dvdialog.h"
#include "toonz/stage.h"
#include "toonz/toonzimageutils.h"
#include "toonz/txshlevelhandle.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/tpalettehandle.h"
#include "toonz/palettecontroller.h"
#include "toonz/toonzscene.h"
#include "toonz/tcamera.h"
#include "toonz/trasterimageutils.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/tframehandle.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "tundo.h"
#include "toonz/tstageobject.h"
#include "toonzqt/gutil.h"

#include <algorithm>
#include <set>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QSpinBox>
#include <mutex>
#include <utility>
#include <QApplication>
#include <QClipboard>
#include <QDataStream>
#include <QFile>
#include <QTemporaryDir>

#include "timage_io.h"
#include "tropcm.h"
#include "tstream.h"

//=============================================================================
namespace {
TStroke getStrokeByRect(TRectD r);

const char *const DrawingClipboardFormat =
    "application/x-opentoonz-raster-selection-v1";

using SelectionInkMask          = TToonzImage::InkMask;
const char *const InkMaskFormat = "application/x-groundzero-selection-ink-v1";

// Keep the v1 drawing and its external preview readable by older clients.
// The CM pixels carry the ink IDs, so palette remapping on paste applies to
// the masks as well. The extra stream holds only position, tone and mode.
QByteArray encodeInkMask(const SelectionInkMask &mask) {
  QByteArray bytes;
  QDataStream stream(&bytes, QIODevice::WriteOnly);
  for (const auto &s : mask)
    stream << qint32(s.x) << qint32(s.y) << quint8(s.tone)
           << quint8(s.invisible);
  return stream.status() == QDataStream::Ok ? bytes : QByteArray();
}

SelectionInkMask decodeInkMask(const QMimeData *mime, const TRasterCM32P &ras) {
  SelectionInkMask mask;
  if (!ras || !mime || !mime->hasFormat(InkMaskFormat)) return mask;
  QByteArray bytes         = mime->data(InkMaskFormat);
  constexpr int recordSize = 10;
  if (bytes.size() > 256 * 1024 * 1024 || bytes.size() % recordSize ||
      bytes.size() / recordSize > qint64(ras->getLx()) * ras->getLy())
    return {};
  QDataStream stream(&bytes, QIODevice::ReadOnly);
  std::lock_guard<TRaster> lock(*ras.getPointer());
  while (!stream.atEnd()) {
    qint32 x, y;
    quint8 tone, mode;
    stream >> x >> y >> tone >> mode;
    if (stream.status() != QDataStream::Ok || tone == 255 || mode > 1 ||
        !ras->getBounds().contains(TPoint(x, y)))
      return {};
    const auto &pixel = ras->pixels(y)[x];
    TToonzImage::MaskedInk sample{
        x, y, static_cast<unsigned short>(pixel.getInk()), tone, mode != 0};
    if (!pixel.isPurePaint() || !pixel.getInk() ||
        (!mask.empty() && !(mask.back() < sample)))
      return {};
    mask.push_back(sample);
  }
  return mask;
}

// Keep the palette in the payload, so a Toonz raster selection can be pasted
// into another process without relying on pointers owned by the first one.
QByteArray paletteBytes(const TPaletteP &palette) {
  if (!palette) return QByteArray();
  QTemporaryDir dir;
  if (!dir.isValid()) return QByteArray();
  QString name = dir.filePath("selection.tpl");
  {
    TOStream os(TFilePath(name.toStdWString()));
    os << palette.getPointer();
  }
  QFile file(name);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

TPaletteP paletteFromBytes(const QByteArray &bytes) {
  if (bytes.isEmpty()) return TPaletteP();
  QTemporaryDir dir;
  if (!dir.isValid()) return TPaletteP();
  QString name = dir.filePath("selection.tpl");
  QFile file(name);
  if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size())
    return TPaletteP();
  file.close();
  TPersist *persist = nullptr;
  try {
    TIStream is(TFilePath(name.toStdWString()));
    is >> persist;
  } catch (...) {
    delete persist;
    return TPaletteP();
  }
  TPalette *palette = dynamic_cast<TPalette *>(persist);
  if (!palette) delete persist;
  return TPaletteP(palette);
}

QImage clipboardImage(const TRasterP &raster, const TPaletteP &palette) {
  if (!raster) return QImage();
  TRaster32P rgba = raster;
  if (!rgba) {
    rgba = TRaster32P(raster->getSize());
    if (TRasterCM32P cm = raster)
      TRop::convert(rgba, cm, palette);
    else
      TRop::convert(rgba, raster);
  }
  // The QImage returned by rasterToQImage borrows the raster's storage.
  return rasterToQImage(rgba).copy();
}

QByteArray encodeDrawing(const TRasterP &raster, const TPaletteP &palette,
                         double dpiX, double dpiY, const TRectD &bounds,
                         const TAffine &affine) {
  if (!raster || raster->getLx() <= 0 || raster->getLy() <= 0)
    return QByteArray();
  const bool cm          = (TRasterCM32P)raster;
  QByteArray paletteData = cm ? paletteBytes(palette) : QByteArray();
  if (cm && paletteData.isEmpty()) return QByteArray();
  QByteArray bytes;
  QDataStream stream(&bytes, QIODevice::WriteOnly);
  stream.setVersion(QDataStream::Qt_5_15);
  stream << quint32(1) << cm << dpiX << dpiY << bounds.x0 << bounds.y0
         << bounds.x1 << bounds.y1 << affine.a11 << affine.a12 << affine.a13
         << affine.a21 << affine.a22 << affine.a23 << paletteData;
  if (cm) {
    TRasterCM32P ras = raster;
    QByteArray pixels;
    QDataStream pixelStream(&pixels, QIODevice::WriteOnly);
    for (int y = 0; y < ras->getLy(); ++y)
      for (int x = 0; x < ras->getLx(); ++x)
        pixelStream << quint32(ras->pixels(y)[x].getValue());
    stream << ras->getLx() << ras->getLy() << qCompress(pixels);
  } else {
    stream << clipboardImage(raster, palette);
  }
  return stream.status() == QDataStream::Ok ? bytes : QByteArray();
}

std::unique_ptr<RasterImageData> decodeDrawing(const QMimeData *mime) {
  if (!mime || !mime->hasFormat(DrawingClipboardFormat)) return nullptr;
  QByteArray bytes = mime->data(DrawingClipboardFormat);
  if (bytes.isEmpty() || bytes.size() > 256 * 1024 * 1024) return nullptr;
  QDataStream stream(&bytes, QIODevice::ReadOnly);
  stream.setVersion(QDataStream::Qt_5_15);
  quint32 version;
  bool cm;
  double dpiX, dpiY, x0, y0, x1, y1, a11, a12, a13, a21, a22, a23;
  QByteArray paletteData;
  stream >> version >> cm >> dpiX >> dpiY >> x0 >> y0 >> x1 >> y1 >> a11 >>
      a12 >> a13 >> a21 >> a22 >> a23 >> paletteData;
  if (stream.status() != QDataStream::Ok || version != 1) return nullptr;
  TPaletteP palette =
      cm ? paletteFromBytes(paletteData) : TPaletteP(new TPalette);
  if (!palette) return nullptr;
  TRasterP raster;
  if (cm) {
    int width, height;
    QByteArray compressed;
    stream >> width >> height >> compressed;
    if (stream.status() != QDataStream::Ok || width <= 0 || height <= 0 ||
        width > 16384 || height > 16384 ||
        qint64(width) * height * 4 > 256 * 1024 * 1024)
      return nullptr;
    if (compressed.size() < 4) return nullptr;
    const auto *header =
        reinterpret_cast<const unsigned char *>(compressed.constData());
    const quint32 expandedSize = (quint32(header[0]) << 24) |
                                 (quint32(header[1]) << 16) |
                                 (quint32(header[2]) << 8) | header[3];
    if (expandedSize != qint64(width) * height * 4) return nullptr;
    QByteArray pixels = qUncompress(compressed);
    if (pixels.size() != qint64(width) * height * 4) return nullptr;
    QDataStream pixelStream(&pixels, QIODevice::ReadOnly);
    TRasterCM32P cmRaster(width, height);
    for (int y = 0; y < height; ++y)
      for (int x = 0; x < width; ++x) {
        quint32 value;
        pixelStream >> value;
        cmRaster->pixels(y)[x] = TPixelCM32(value);
      }
    raster = cmRaster;
  } else {
    QImage image;
    stream >> image;
    if (image.isNull() || image.width() > 16384 || image.height() > 16384 ||
        qint64(image.width()) * image.height() * 4 > 256 * 1024 * 1024)
      return nullptr;
    raster = rasterFromQImage(image.convertToFormat(QImage::Format_ARGB32));
  }
  if (stream.status() != QDataStream::Ok || !raster) return nullptr;
  TRectD bounds(x0, y0, x1, y1);
  if (bounds.isEmpty()) return nullptr;
  std::vector<TStroke> strokes(1, getStrokeByRect(bounds));
  std::vector<TRectD> rects;
  TAffine affine(a11, a12, a13, a21, a22, a23);
  std::unique_ptr<RasterImageData> result(
      cm ? static_cast<RasterImageData *>(new ToonzImageData)
         : static_cast<RasterImageData *>(new FullColorImageData));
  result->setData(raster, palette, dpiX, dpiY, raster->getSize(), rects,
                  strokes, strokes, affine);
  if (cm && mime->hasFormat(InkMaskFormat))
    result->QMimeData::setData(InkMaskFormat, mime->data(InkMaskFormat));
  return result;
}
//-----------------------------------------------------------------------------

TRasterP getRaster(const TImageP image) {
  if (TToonzImageP ti = (TToonzImageP)(image)) return ti->getRaster();
  if (TRasterImageP ri = (TRasterImageP)(image)) return ri->getRaster();
  return (TRasterP)(0);
}

//-----------------------------------------------------------------------------

TRect convertWorldToRaster(const TRectD area, const TRasterP ras) {
  if (area.isEmpty()) return TRect();
  if (!ras)
    return TRect(tfloor(area.x0), tfloor(area.y0), tfloor(area.x1) - 1,
                 tfloor(area.y1) - 1);
  TRectD rect(area + ras->getCenterD());
  return TRect(tfloor(rect.x0), tfloor(rect.y0), tceil(rect.x1) - 1,
               tceil(rect.y1) - 1);
}

//-----------------------------------------------------------------------------

TRect convertWorldToRaster(const TRectD area, const TImageP image) {
  TRasterImageP ri(image);
  TToonzImageP ti(image);

  // Watch out! TToonzImage::getRaster() returns a TRasterCM32P, while
  // TRasterImage::getRaster() returns a TRasterP!
  TRasterP ras = (ri) ? ri->getRaster() : (TRasterP)ti->getRaster();
  return convertWorldToRaster(area, ras);
}

//-----------------------------------------------------------------------------

TRectD convertRasterToWorld(const TRect area, const TImageP image) {
  TToonzImageP ti(image);
  if (ti) return ToonzImageUtils::convertRasterToWorld(area, image);
  return TRasterImageUtils::convertRasterToWorld(area, image);
}

//-----------------------------------------------------------------------------

TRectD intersection(const TRectD &area, const TImageP image) {
  TToonzImageP ti(image);
  if (ti)
    return area * ToonzImageUtils::convertRasterToWorld(
                      ti->getRaster()->getBounds(), image);

  TRasterImageP ri(image);
  if (ri)
    return area * TRasterImageUtils::convertRasterToWorld(
                      ri->getRaster()->getBounds(), ri);

  return area;
}

//-----------------------------------------------------------------------------

// The stroke is in raster coordinates
template <class PIXEL1, class PIXEL2>
TRasterPT<PIXEL1> getImageFromStroke(TRasterPT<PIXEL2> ras,
                                     const TStroke &stroke) {
  TRectD regionsBoxD = stroke.getBBox();
  // E' volutamente allargato di un pixel!
  TRect regionsBox(tfloor(regionsBoxD.x0), tfloor(regionsBoxD.y0),
                   tceil(regionsBoxD.x1), tceil(regionsBoxD.y1));
  regionsBox *= ras->getBounds();
  if (regionsBox.isEmpty()) return (TRasterPT<PIXEL1>)0;
  TRasterPT<PIXEL1> buffer(regionsBox.getSize());
  buffer->clear();

  // Compute regions created by the std::vector
  TVectorImage app;
  app.addStroke(new TStroke(stroke));
  app.findRegions();
  int reg, j, k, y;
  ras->lock();
  for (reg = 0; reg < (int)app.getRegionCount(); reg++) {
    // For each region, pixels inside the region are copied in buffer!
    TRectD bBoxD = stroke.getBBox();
    TRect bBox(tfloor(bBoxD.x0), tfloor(bBoxD.y0), tceil(bBoxD.x1) - 1,
               tceil(bBoxD.y1) - 1);
    bBox *= ras->getBounds();
    for (y = bBox.y0; y <= bBox.y1; y++) {
      PIXEL2 *selectedLine = ras->pixels(y);
      int startY           = y - regionsBox.y0;
      PIXEL1 *bufferLine   = buffer->pixels(startY >= 0 ? startY : 0);
      std::vector<double> intersections;
      app.getRegion(reg)->computeScanlineIntersections(y, intersections);
      if (intersections.empty())
        app.getRegion(reg)->computeScanlineIntersections(y + 0.9,
                                                         intersections);
      for (j = 0; j < (int)intersections.size(); j += 2) {
        if (intersections[j] == intersections[j + 1]) continue;
        int from = std::max(tfloor(intersections[j]), bBox.x0);
        int to   = std::min(tceil(intersections[j + 1]), bBox.x1);
        for (k = from; k <= to; k++) {
          TRasterCM32P bufferCM(buffer);
          TRaster32P buffer32(buffer);
          TRasterCM32P rasCM(ras);
          TRaster32P ras32(ras);
          TRasterGR8P rasGR8(ras);
          if (bufferCM && rasCM) {
            TPixelCM32 *bottomPix =
                (TPixelCM32 *)bufferLine + k - regionsBox.x0;
            TPixelCM32 *topPix = (TPixelCM32 *)selectedLine + k;
            *bottomPix         = *topPix;
          } else if (buffer32 && ras32) {
            TPixel32 *bottomPix = (TPixel32 *)bufferLine + k - regionsBox.x0;
            TPixel32 *topPix    = (TPixel32 *)selectedLine + k;
            *bottomPix          = *topPix;
          } else if (buffer32 && rasGR8) {
            TPixel32 *bottomPix = (TPixel32 *)bufferLine + k - regionsBox.x0;
            TPixelGR8 *topPix   = (TPixelGR8 *)selectedLine + k;
            *bottomPix =
                TPixel32(topPix->value, topPix->value, topPix->value, 255);
          } else
            assert(0);
        }
      }
    }
  }
  ras->unlock();
  return buffer;
}

//-----------------------------------------------------------------------------

// Curves are quadratic triples with a shared endpoint between chunks.
QPainterPath selectionPath(const std::vector<TStroke> &strokes) {
  QPainterPath path;
  path.setFillRule(Qt::OddEvenFill);
  for (const auto &stroke : strokes) {
    if (stroke.getControlPointCount() < 3) continue;
    auto first = stroke.getControlPoint(0);
    path.moveTo(first.x, first.y);
    for (int i = 2; i < stroke.getControlPointCount(); i += 2) {
      auto c = stroke.getControlPoint(i - 1);
      auto p = stroke.getControlPoint(i);
      path.quadTo(c.x, c.y, p.x, p.y);
    }
    path.closeSubpath();
  }
  return path;
}

// Keep subpaths separate. Rewinding them into one polygon introduces
// visible bridge segments between disconnected islands.
std::vector<TStroke> selectionContours(const QPainterPath &path) {
  std::vector<TStroke> result;
  for (auto poly : path.simplified().toSubpathPolygons()) {
    if (poly.size() < 3) continue;
    if (!poly.isClosed()) poly.append(poly.first());
    std::vector<TThickPoint> points;
    TPointD prev(poly.first().x(), poly.first().y());
    points.push_back(prev);
    for (int i = 1; i < poly.size(); ++i) {
      TPointD next(poly[i].x(), poly[i].y());
      if (next == prev) continue;
      points.push_back((next + prev) * 0.5);
      points.push_back(next);
      prev = next;
    }
    if (points.size() < 7) continue;
    result.emplace_back();
    result.back().reshape(points.data(), (int)points.size());
    result.back().setSelfLoop(true);
  }
  return result;
}

// Visit half-open spans at pixel centers. Pair crossings across ALL
// contours so that holes and islands agree for lifting, erasing and ink.
template <typename Visit>
void compoundSpans(const std::vector<TStroke> &strokes, const TPointD &center,
                   TRect clip, Visit visit) {
  if (clip.isEmpty()) return;
  const auto path = selectionPath(strokes).translated(center.x, center.y);
  const auto bounds = path.boundingRect();
  const int top = std::max(clip.y0, tceil(bounds.top() - 0.5));
  const int end = std::min(clip.y1 + 1, tceil(bounds.bottom() - 0.5));
  if (end <= top) return;
  std::vector<std::vector<double>> rows(end - top);
  for (const auto &poly : path.toSubpathPolygons()) {
    for (int i = 1; i < poly.size(); ++i) {
      auto a = poly[i - 1], b = poly[i];
      if (a.y() > b.y()) std::swap(a, b);
      const int first = std::max(top, tceil(a.y() - 0.5));
      const int last = std::min(end, tceil(b.y() - 0.5));
      for (int y = first; y < last; ++y)
        rows[y - top].push_back(a.x() + (y + 0.5 - a.y()) * (b.x() - a.x()) /
                                            (b.y() - a.y()));
    }
  }
  for (int y = top; y < end; ++y) {
    auto &xs = rows[y - top];
    std::sort(xs.begin(), xs.end());
    for (size_t i = 1; i < xs.size(); i += 2) {
      int left = std::max(clip.x0, tceil(xs[i - 1] - 0.5));
      int right = std::min(clip.x1 + 1, tceil(xs[i] - 0.5));
      if (left < right) visit(y, left, right);
    }
  }
}

template <class Pixel>
Pixel liftedPixel(const Pixel &p) {
  return p;
}

TPixel32 liftedPixel(const TPixelGR8 &p) {
  return TPixel32(p.value, p.value, p.value, 255);
}

template <class PIXEL1, class PIXEL2>
TRasterPT<PIXEL1> getImageFromSelection(TRasterPT<PIXEL2> &ras,
                                        RasterSelection &selection) {
  if (selection.isEmpty()) return (TRasterPT<PIXEL1>)0;
  TRectD wSelectionBound = selection.getSelectionBbox();
  TRect rSelectionBound  = convertWorldToRaster(wSelectionBound, ras);
  rSelectionBound *= ras->getBounds();
  TRasterPT<PIXEL1> selectedRaster(rSelectionBound.getSize());
  selectedRaster->clear();
  std::vector<TStroke> strokes = selection.getStrokes();
  TPoint startPosition = rSelectionBound.getP00();
  if (strokes.size() > 1) {
    std::lock_guard<TRaster> src(*ras.getPointer());
    std::lock_guard<TRaster> dst(*selectedRaster.getPointer());
    compoundSpans(strokes, ras->getCenterD(), rSelectionBound,
                  [&](int y, int left, int right) {
                    auto *out = selectedRaster->pixels(y - startPosition.y);
                    const auto *in = ras->pixels(y);
                    for (int x = left; x < right; ++x)
                      out[x - startPosition.x] = liftedPixel(in[x]);
                  });
    selection.setStartPosition(startPosition);
    return selectedRaster;
  }
  unsigned int i;
  for (i = 0; i < strokes.size(); i++) {
    TStroke stroke = strokes[i];
    stroke.transform(TTranslation(ras->getCenterD()));
    TRasterPT<PIXEL1> app = getImageFromStroke<PIXEL1, PIXEL2>(ras, stroke);
    if (!app) continue;
    TRectD strokeRectD = stroke.getBBox();
    TRect strokeRect(tfloor(strokeRectD.x0), tfloor(strokeRectD.y0),
                     tceil(strokeRectD.x1) - 1, tceil(strokeRectD.y1) - 1);
    TPoint offset((strokeRect * rSelectionBound).getP00() -
                  rSelectionBound.getP00());
    TPoint startP = rSelectionBound.getP00() + offset;
    startPosition = TPoint(std::min(startPosition.x, startP.x),
                           std::min(startPosition.y, startP.y));
    TRop::over(selectedRaster, app, offset);
  }

  selection.setStartPosition(startPosition);
  return selectedRaster;
}

//-----------------------------------------------------------------------------

TRasterP getImageFromSelection(const TImageP &image, RasterSelection &selection,
                               SelectionInkMask *mask = nullptr) {
  if (TToonzImageP toonzImage = (TToonzImageP)image) {
    TRasterCM32P ras = mask ? toonzImage->inkRaster() : toonzImage->getRaster();
    auto part = getImageFromSelection<TPixelCM32, TPixelCM32>(ras, selection);
    if (mask)
      *mask = RasterSelectionMask::lift(toonzImage, part,
                                        selection.getStartPosition());
    return part;
  }
  if (TRasterImageP rasterImage = (TRasterImageP)image) {
    TRasterP ras = rasterImage->getRaster();
    if (TRaster32P ras32 = (TRaster32P)ras)
      return getImageFromSelection<TPixel32, TPixel32>(ras32, selection);
    if (TRasterGR8P rasGR8 = (TRasterGR8P)ras)
      return getImageFromSelection<TPixel32, TPixelGR8>(rasGR8, selection);
  }
  return (TRasterP)0;
}

//-----------------------------------------------------------------------------

template <typename PIXEL>
void deleteSelectionWithoutUndo(TRasterPT<PIXEL> &ras,
                                const std::vector<TStroke> &strokes,
                                PIXEL emptyValue) {
  if (!ras) return;
  if (strokes.size() > 1) {
    std::lock_guard<TRaster> lock(*ras.getPointer());
    compoundSpans(strokes, ras->getCenterD(), ras->getBounds(),
                  [&](int y, int left, int right) {
                    auto *row = ras->pixels(y);
                    std::fill(row + left, row + right, emptyValue);
                  });
    return;
  }
  unsigned int i;
  for (i = 0; i < strokes.size(); i++) {
    TStroke s = strokes[i];
    s.transform(TTranslation(ras->getCenterD()));
    TRectD strokeRectD = s.getBBox();
    // E' volutamente allargato di un pixel!
    TRect strokeRect(tfloor(strokeRectD.x0), tfloor(strokeRectD.y0),
                     tceil(strokeRectD.x1), tceil(strokeRectD.y1));
    if (!strokeRect.overlaps(ras->getBounds())) continue;

    // Compute regions created by the std::vector
    TVectorImage app;
    app.addStroke(new TStroke(s));
    app.findRegions();
    int reg, j, k, y;
    ras->lock();
    TRect rasRect(ras->getBounds());
    for (reg = 0; reg < (int)app.getRegionCount(); reg++) {
      // For each region, pixels inside the region are erased!
      TRectD bBoxD = app.getRegion(reg)->getBBox();
      TRect bBox(tfloor(bBoxD.x0), tfloor(bBoxD.y0), tceil(bBoxD.x1) - 1,
                 tceil(bBoxD.y1) - 1);
      bBox *= rasRect;
      for (y = bBox.y0; y <= bBox.y1; y++) {
        PIXEL *selectedLine = ras->pixels(y);
        int startY          = y - strokeRect.y0;
        std::vector<double> intersections;
        app.getRegion(reg)->computeScanlineIntersections(y, intersections);
        if (intersections.empty())
          app.getRegion(reg)->computeScanlineIntersections(y + 0.9,
                                                           intersections);
        for (j = 0; j < (int)intersections.size(); j += 2) {
          if (intersections[j] == intersections[j + 1]) continue;
          int from = std::max(tfloor(intersections[j]), bBox.x0);
          int to   = std::min(tceil(intersections[j + 1]), bBox.x1);
          for (k = from; k <= to; k++) *(selectedLine + k) = emptyValue;
        }
      }
    }
    ras->unlock();
  }
}

//-----------------------------------------------------------------------------

void deleteSelectionWithoutUndo(const TImageP &image,
                                const std::vector<TStroke> &strokes) {
  if (TToonzImageP toonzImage = (TToonzImageP)image) {
    TRasterPT<TPixelCM32> ras = toonzImage->getRaster();
    deleteSelectionWithoutUndo<TPixelCM32>(ras, strokes, TPixelCM32());
    // Prune removed samples before a later paste can reuse their ink ID.
    if (toonzImage->hasInkMask()) toonzImage->setInkMask(toonzImage->inkMask());
  }
  if (TRasterImageP rasterImage = (TRasterImageP)image) {
    TRasterP ras = rasterImage->getRaster();
    if (TRaster32P ras32 = (TRaster32P)ras)
      deleteSelectionWithoutUndo<TPixel32>(ras32, strokes,
                                           TPixel32::Transparent);
    if (TRasterGR8P rasGR8 = (TRasterGR8P)ras)
      deleteSelectionWithoutUndo<TPixelGR8>(rasGR8, strokes, TPixelGR8::White);
  }
}

//-----------------------------------------------------------------------------

void pasteFloatingSelectionWithoutUndo(const TImageP &image,
                                       const TRasterP &floatingSelection,
                                       const TAffine &transformation,
                                       const TRectD &wSelectionBound,
                                       bool noAntialiasing,
                                       const SelectionInkMask &mask) {
  TRasterImageP ri = (TRasterImageP)image;
  TToonzImageP ti  = (TToonzImageP)image;

  TRasterP targetRaster = (ri) ? ri->getRaster() : (TRasterP)ti->getRaster();
  if (!targetRaster || !floatingSelection) return;

  TRect rSelectionBound = convertWorldToRaster(wSelectionBound, targetRaster);
  auto projected        = RasterSelectionMask::transform(
      mask, floatingSelection->getSize(), transformation,
      targetRaster->getBounds() - rSelectionBound.getP00());
  TRop::over(targetRaster, floatingSelection, rSelectionBound.getP00(),
             transformation,
             noAntialiasing ? TRop::ClosestPixel : TRop::Triangle);
  if (ti)
    RasterSelectionMask::place(ti, std::move(projected),
                               rSelectionBound.getP00());
}

//=============================================================================
// KeepSelectionUndo
//-----------------------------------------------------------------------------

// A single history item owns the lift, the cast entry and its exposure.
// The level holds the original masked pixels, never a rotated preview.
class KeepSelectionUndo final : public TUndo {
  TXsheetP m_sheet;
  TXshCell m_source, m_result;
  int m_row, m_parent, m_column;
  TRasterP m_before;
  SelectionInkMask m_beforeMask;
  TPoint m_origin;
  std::vector<TStroke> m_strokes;
  RasterSelectionPlacement::Channels m_channels;
  TINT64 m_imageBytes;
  std::vector<int> m_rows;

public:
  KeepSelectionUndo(TXsheet *sheet, int row, int parent, const TXshCell &result,
                    const TRasterP &before, RasterSelection &selection,
                    const RasterSelectionPlacement::Channels &channels)
      : m_sheet(sheet)
      , m_source(selection.getCurrentImageCell())
      , m_result(result)
      , m_row(row)
      , m_parent(parent)
      , m_column(sheet->getColumnCount())
      , m_before(before)
      , m_beforeMask(selection.beforeMask())
      , m_origin(selection.getStartPosition())
      , m_strokes(selection.getOriginalStrokes())
      , m_channels(channels)
      , m_imageBytes(getImageMemorySize(result.getImage(false).getPointer())) {
    // The cut changes the drawing, including holds and reuses in this column.
    int first, last;
    sheet->getCellRange(parent, first, last);
    for (int r = first; r <= last; ++r)
      if (sheet->getCell(r, parent) == m_source) m_rows.push_back(r);
  }

  bool expose() const {
    if (m_rows.empty()) return false;
    m_sheet->insertColumn(m_column);
    for (int row : m_rows) {
      if (!m_sheet->setCell(row, m_column, m_result)) {
        m_sheet->removeColumn(m_column);
        return false;
      }
    }
    auto *obj = m_sheet->getStageObject(TStageObjectId::ColumnId(m_column));
    obj->setParent(TStageObjectId::ColumnId(m_parent));
    obj->setCenterAndOffset(m_channels.pivot, TPointD());
    obj->getParam(TStageObject::T_X)->setDefaultValue(m_channels.x);
    obj->getParam(TStageObject::T_Y)->setDefaultValue(m_channels.y);
    obj->getParam(TStageObject::T_Angle)->setDefaultValue(m_channels.angle);
    obj->getParam(TStageObject::T_ScaleX)->setDefaultValue(m_channels.scaleX);
    obj->getParam(TStageObject::T_ScaleY)->setDefaultValue(m_channels.scaleY);
    obj->getParam(TStageObject::T_ShearX)->setDefaultValue(m_channels.shearX);
    obj->invalidate();
    return true;
  }

  void refresh(bool keep) const {
    auto *app    = TTool::getApplication();
    auto *source = m_source.getSimpleLevel();
    ToolUtils::updateSaveBox(source, m_source.m_frameId);
    app->getCurrentColumn()->setColumnIndex(keep ? m_column : m_parent);
    app->getCurrentScene()->notifyCastChange();
    app->getCurrentXsheet()->notifyXsheetChanged();
    app->getCurrentScene()->notifySceneChanged();
    if (auto *tool = app->getCurrentTool()->getTool()) {
      tool->notifyImageChanged(m_source.m_frameId, source);
      tool->invalidate();
    }
  }

  void undo() const override {
    if (m_sheet->getCell(m_row, m_column) != m_result) return;
    TImageP image   = m_source.getImage(true, 1);
    TRasterP target = getRaster(image);
    if (!target || target->getPixelSize() != m_before->getPixelSize()) return;
    const bool linear = target->isLinear();
    target->copy(m_before, m_origin);
    target->setLinear(linear);
    if (TToonzImageP ti = image) ti->setInkMask(m_beforeMask);
    m_sheet->removeColumn(m_column);
    m_sheet->getScene()->getLevelSet()->removeLevel(
        m_result.m_level.getPointer());
    refresh(false);
  }

  void redo() const override {
    TImageP image = m_source.getImage(true, 1);
    if (!image || m_sheet->getCell(m_row, m_parent) != m_source) return;
    auto *cast = m_sheet->getScene()->getLevelSet();
    if (cast->getLevel(m_result.m_level->getName()) ||
        !cast->insertLevel(m_result.m_level.getPointer()))
      return;
    if (!expose()) {
      cast->removeLevel(m_result.m_level.getPointer());
      return;
    }
    deleteSelectionWithoutUndo(image, m_strokes);
    refresh(true);
  }

  int getSize() const override {
    return clampSize(
        sizeof(*this) + getRasterMemorySize(m_before.getPointer()) +
        m_imageBytes + m_rows.size() * sizeof(int) +
        m_beforeMask.size() * sizeof(SelectionInkMask::value_type));
  }

  QString getHistoryString() override {
    return QObject::tr("Keep Selection as New Level and Column");
  }
};

//=============================================================================
// Selection line weight
//-----------------------------------------------------------------------------

struct InkChange {
  int x, y;
  TPixelCM32 before, after;
};

// Check the ring in clockwise order at the original coverage. A second
// disjoint run could be a bridge. Keep isolated dots and endpoints too.
bool canThin(const TRasterCM32P &ras, int x, int y, int tone) {
  static const int dx[] = {1, 1, 0, -1, -1, -1, 0, 1};
  static const int dy[] = {0, 1, 1, 1, 0, -1, -1, -1};
  bool ring[8];
  int count = 0, runs = 0;
  for (int i = 0; i < 8; ++i) {
    int u = x + dx[i], v = y + dy[i];
    ring[i] = ras->getBounds().contains(TPoint(u, v)) &&
              ras->pixels(v)[u].getTone() <= tone;
    if (ring[i]) ++count;
  }
  for (int i = 0; i < 8; ++i)
    if (ring[i] && !ring[(i + 7) % 8]) ++runs;
  return count > 1 && runs == 1;
}

// Sample the original drawing. Limit growth to selected sources so a
// nearby unselected line cannot bleed into the selection.
std::vector<InkChange> applyLineWeight(const TRasterCM32P &ras,
                                       const std::vector<TStroke> &strokes,
                                       TRect box, bool grow) {
  std::vector<InkChange> changes;
  box *= ras->getBounds();
  if (box.isEmpty()) return changes;
  const int width = box.getLx();
  std::vector<unsigned char> mask(size_t(width) * box.getLy());
  auto index = [&](int x, int y) {
    return size_t(y - box.y0) * width + (x - box.x0);
  };
  if (strokes.size() > 1) {
    compoundSpans(strokes, ras->getCenterD(), box,
                  [&](int y, int left, int right) {
                    for (int x = left; x < right; ++x) mask[index(x, y)] = 1;
                  });
  } else {
    for (auto stroke : strokes) {
      stroke.transform(TTranslation(ras->getCenterD()));
      TVectorImage regions;
      regions.addStroke(new TStroke(stroke));
      regions.findRegions();
      for (int r = 0; r < (int)regions.getRegionCount(); ++r) {
        auto region = regions.getRegion(r);
        auto bounds = region->getBBox();
        for (int y = std::max(box.y0, tfloor(bounds.y0));
             y <= std::min(box.y1, tceil(bounds.y1) - 1); ++y) {
          std::vector<double> xs;
          region->computeScanlineIntersections(y + 0.5, xs);
          for (size_t j = 1; j < xs.size(); j += 2) {
            int left = std::max(box.x0, tceil(xs[j - 1] - 0.5));
            int right = std::min(box.x1, tceil(xs[j] - 0.5) - 1);
            for (int x = left; x <= right; ++x) mask[index(x, y)] = 1;
          }
        }
      }
    }
  }
  std::lock_guard<TRaster> lock(*ras.getPointer());
  for (int y = box.y0; y <= box.y1; ++y) {
    for (int x = box.x0; x <= box.x1; ++x) {
      if (!mask[index(x, y)]) continue;
      const auto src = ras->pixels(y)[x];
      if (grow ? src.isPureInk() : src.isPurePaint()) continue;
      auto dst = src;
      for (const TPoint &d :
           {TPoint(-1, 0), TPoint(1, 0), TPoint(0, -1), TPoint(0, 1)}) {
        int u = x + d.x, v = y + d.y;
        if (!ras->getBounds().contains(TPoint(u, v))) continue;
        const auto p = ras->pixels(v)[u];
        if (grow) {
          if (!box.contains(TPoint(u, v)) || !mask[index(u, v)] ||
              (!src.isPurePaint() && src.getInk() != p.getInk()) ||
              p.getTone() >= dst.getTone())
            continue;
          dst.setInk(p.getInk());
          dst.setTone(p.getTone());
        } else if (p.getTone() > dst.getTone()) {
          dst.setTone(p.getTone());
          if (dst.isPurePaint()) dst.setInk(0);
        }
      }
      if (!(dst == src)) changes.push_back({x, y, src, dst});
    }
  }
  // Recheck against already accepted removals to avoid deleting both
  // sides of a two-pixel stroke in the same pass.
  size_t accepted = 0;
  for (const auto &c : changes) {
    if (!grow && !canThin(ras, c.x, c.y, c.before.getTone())) continue;
    ras->pixels(c.y)[c.x] = c.after;
    changes[accepted++]   = c;
  }
  changes.resize(accepted);

  return changes;
}

// One undo item for every island. Store the original pixels and the chosen
// fill value so redo does not depend on the current palette or selection.
template <class Pixel>
class SpaceFillUndo final : public TUndo {
  struct Span {
    int y, left, right;
    size_t offset;
  };
  TXshSimpleLevelP m_level;
  TFrameId m_fid;
  Pixel m_fill;
  std::vector<Span> m_spans;
  std::vector<Pixel> m_before;

  Pixel filled(Pixel p) const {
    if constexpr (std::is_same_v<Pixel, TPixelCM32>) {
      p.setPaint(m_fill.getPaint());
      return p;
    } else {
      return m_fill;
    }
  }

  void apply(bool forward) const {
    auto image = m_level->getFrame(m_fid, true);
    if (!image) return;
    TRasterPT<Pixel> ras = getRaster(image);
    if (!ras) return;
    {
      std::lock_guard<TRaster> lock(*ras.getPointer());
      for (const auto &s : m_spans) {
        if (s.y >= ras->getLy() || s.right > ras->getLx()) continue;
        auto *row = ras->pixels(s.y);
        for (int x = s.left; x < s.right; ++x) {
          const auto &old = m_before[s.offset + (x - s.left)];
          row[x] = forward ? filled(old) : old;
        }
      }
    }
    ToolUtils::updateSaveBox(m_level, m_fid);
    auto tool = TTool::getApplication()->getCurrentTool()->getTool();
    tool->notifyImageChanged(m_fid, m_level.getPointer());
    tool->invalidate();
  }

public:
  SpaceFillUndo(TXshSimpleLevel *level, const TFrameId &fid, Pixel fill)
      : m_level(level), m_fid(fid), m_fill(fill) {}

  bool capture(const TRasterPT<Pixel> &ras, const std::vector<TStroke> &strokes) {
    std::lock_guard<TRaster> lock(*ras.getPointer());
    compoundSpans(strokes, ras->getCenterD(), ras->getBounds(),
                  [&](int y, int left, int right) {
      const auto *row = ras->pixels(y);
      while (left < right && row[left] == filled(row[left])) ++left;
      if (left == right) return;
      while (row[right - 1] == filled(row[right - 1])) --right;
      m_spans.push_back({y, left, right, m_before.size()});
      m_before.insert(m_before.end(), row + left, row + right);
    });
    return !m_spans.empty();
  }

  void undo() const override { apply(false); }
  void redo() const override { apply(true); }
  int getSize() const override {
    return clampSize((TINT64)sizeof(*this) + m_before.capacity() * sizeof(Pixel) +
                     m_spans.capacity() * sizeof(Span));
  }
  QString getHistoryString() override { return QObject::tr("Fill Selection Space"); }
};

class LineWeightUndo final : public TUndo {
  TXshSimpleLevelP m_level;
  TFrameId m_fid;
  bool m_grow;
  std::vector<InkChange> m_changes;
  void restore(bool redo) const {
    TToonzImageP image = (TToonzImageP)m_level->getFrame(m_fid, true);
    if (!image) return;
    auto ras = image->getRaster();
    ras->lock();
    for (const auto &c : m_changes)
      if (ras->getBounds().contains(TPoint(c.x, c.y)))
        ras->pixels(c.y)[c.x] = redo ? c.after : c.before;
    ras->unlock();
    notify();
  }

public:
  LineWeightUndo(TXshSimpleLevel *level, const TFrameId &fid, bool grow,
                 std::vector<InkChange> changes)
      : m_level(level)
      , m_fid(fid)
      , m_grow(grow)
      , m_changes(std::move(changes)) {}
  void notify() const {
    ToolUtils::updateSaveBox(m_level, m_fid);
    auto tool = TTool::getApplication()->getCurrentTool()->getTool();
    tool->notifyImageChanged(m_fid, m_level.getPointer());
    tool->invalidate();
  }
  void undo() const override { restore(false); }
  void redo() const override { restore(true); }
  int getSize() const override {
    return clampSize((TINT64)sizeof(*this) +
                     m_changes.capacity() * sizeof(InkChange));
  }
  QString getHistoryString() override {
    return m_grow ? QObject::tr("Increase Line Weight")
                  : QObject::tr("Reduce Line Weight");
  }
};

class UndoDeleteSelection final : public TUndo {
  static int m_id;
  TXshSimpleLevelP m_level;
  TFrameId m_frameId;
  std::string m_erasedImageId;
  SelectionInkMask m_beforeMask;
  TPoint m_erasePoint;
  std::vector<TStroke> m_strokes;
  TTool *m_tool;
  TINT64 m_erasedSize = 0;  // bytes of the cached erased image

public:
  UndoDeleteSelection(RasterSelection *selection, TXshSimpleLevel *level)
      : TUndo()
      , m_level(level)
      , m_frameId(selection->getFrameId())
      , m_strokes(selection->getOriginalStrokes()) {
    TImageP image   = m_level->getFrame(m_frameId, true);
    m_erasedImageId = "UndoDeleteSelection" + std::to_string(m_id++);
    TRasterP ras    = getRaster(image);
    TRasterP erasedRas;
    if (!selection->isFloating())
      erasedRas = TRasterP(getImageFromSelection(image, *selection));
    else
      erasedRas = TRasterP(selection->getOriginalFloatingSelection());
    if (TToonzImageP ti = image) {
      m_beforeMask =
          selection->isFloating() ? selection->beforeMask() : ti->inkMask();
      if (erasedRas && !m_beforeMask.empty()) {
        // A transparent ink-only marker is skipped by over(). Save the raw
        // rectangle instead, including all pixels outside a freehand lasso.
        TRect rect(selection->getStartPosition(), erasedRas->getSize());
        erasedRas = selection->isFloating() ? selection->beforeLift()
                                            : ras->extract(rect)->clone();
      }
    }
    TImageP erasedImage;
    if (TRasterCM32P toonzRas = (TRasterCM32P)(erasedRas))
      erasedImage = TToonzImageP(toonzRas, toonzRas->getBounds());
    else if (TRaster32P fullColorRas = (TRaster32P)(erasedRas))
      erasedImage = TRasterImageP(fullColorRas);
    TImageCache::instance()->add(m_erasedImageId, erasedImage, false);
    m_erasedSize = getImageMemorySize(erasedImage.getPointer());
    m_erasePoint = selection->getStartPosition();
    m_tool       = TTool::getApplication()->getCurrentTool()->getTool();
  }

  ~UndoDeleteSelection() {
    if (TImageCache::instance()->isCached(m_erasedImageId))
      TImageCache::instance()->remove(m_erasedImageId);
  }

  void undo() const override {
    TImageP image = m_level->getFrame(m_frameId, true);
    if (!image) return;
    TRasterP ras = getRaster(image);
    if (!ras) return;
    TImageP erasedImage = TImageCache::instance()->get(m_erasedImageId, false);
    if (!erasedImage) return;
    TRasterP erasedRaster = getRaster(erasedImage);
    if (!m_beforeMask.empty()) {
      RasterSelectionRestore::restoreIfUnchanged(
          ras, erasedRaster, m_erasePoint, TAffine(), false);
      if (TToonzImageP ti = image) ti->setInkMask(m_beforeMask);
    } else
      TRop::over(ras, erasedRaster, m_erasePoint);

    ToolUtils::updateSaveBox(m_level, m_frameId);

    if (!m_tool) return;
    m_tool->notifyImageChanged(m_frameId);
    m_tool->invalidate();
  }

  void redo() const override {
    TImageP image       = m_level->getFrame(m_frameId, true);
    TImageP erasedImage = TImageCache::instance()->get(m_erasedImageId, false);
    if (!erasedImage) return;
    deleteSelectionWithoutUndo(image, m_strokes);

    ToolUtils::updateSaveBox(m_level, m_frameId);
    if (!m_tool) return;
    m_tool->notifyImageChanged(m_frameId);
    m_tool->invalidate();
  }

  int getSize() const override {
    return clampSize((TINT64)sizeof(*this) + m_erasedSize +
                     m_beforeMask.size() *
                         sizeof(SelectionInkMask::value_type));
  }
};

int UndoDeleteSelection::m_id = 0;

//=============================================================================
// UndoPasteSelection
//-----------------------------------------------------------------------------

class UndoPasteSelection final : public ToolUtils::TToolUndo {
  RasterSelection *m_currentSelection, m_newSelection;

public:
  UndoPasteSelection(RasterSelection *currentSelection, TXshSimpleLevel *sl,
                     const TPaletteP &oldPalette)
      : TToolUndo(sl, currentSelection->getFrameId(),
                  currentSelection->wasFrameCreated(),
                  currentSelection->wasLevelCreated(), oldPalette,
                  currentSelection->wasLevelRenumbered())
      , m_currentSelection(currentSelection)
      , m_newSelection(*currentSelection) {}

  ~UndoPasteSelection() {}

  void undo() const override {
    m_currentSelection->setFloatingSeletion(TRasterP());
    m_currentSelection->selectNone();
    m_currentSelection->notify();
    removeLevelAndFrameIfNeeded();
    if (m_createdFrame)
      TTool::getApplication()->getCurrentXsheet()->notifyXsheetChanged();
    notifyImageChanged();
  }

  void redo() const override {
    insertLevelAndFrameIfNeeded();
    if (m_createdFrame)
      TTool::getApplication()->getCurrentXsheet()->notifyXsheetChanged();
    notifyImageChanged();
    *m_currentSelection = m_newSelection;
    m_currentSelection->notify();
  }

  int getSize() const override { return sizeof(*this); }

  QString getHistoryString() override { return QObject::tr("Paste"); }
};

//=============================================================================
// UndoPasteFloatingSelection
//-----------------------------------------------------------------------------

class UndoPasteFloatingSelection final : public ToolUtils::TToolUndo {
  static int m_id;

  TXshCell m_imageCell;  //!< Level/frame pair to the pasted-to image
                         //!< (seemingly cached as m_imageId)
  TPaletteP m_oldPalette, m_newPalette;
  std::string m_imageId, m_floatingImageId, m_undoImageId, m_oldFloatingImageId;
  std::vector<TStroke> m_strokes;
  TRectD m_selectionRect;
  TAffine m_transformation;
  TPoint m_startPos;
  SelectionInkMask m_beforeMask, m_floatingMask;
  TRasterP m_beforeLift;
  bool m_isPastedSelection;
  bool m_noAntialiasing;

  TTool *m_tool;
  TFrameId m_frameId;

  // Bytes of the cached floating and "undo" images, which this undo owns.
  // m_imageId refers to the level's own frame, so it is not counted.
  TINT64 m_cachedSize = 0;

public:
  UndoPasteFloatingSelection(RasterSelection *currentSelection,
                             TXshSimpleLevel *sl, TPalette *oldPalette,
                             bool noAntialiasing)
      : TToolUndo(sl, currentSelection->getFrameId(),
                  currentSelection->wasFrameCreated(),
                  currentSelection->wasLevelCreated(), oldPalette,
                  currentSelection->wasLevelRenumbered())
      , m_imageCell(currentSelection->getCurrentImageCell())
      , m_oldPalette(oldPalette ? oldPalette->clone() : 0)
      , m_strokes(currentSelection->getOriginalStrokes())
      , m_selectionRect(currentSelection->getSelectionBbox())
      , m_transformation(currentSelection->getTransformation())
      , m_floatingMask(currentSelection->floatingMask())
      , m_isPastedSelection(currentSelection->isPastedSelection())
      , m_noAntialiasing(noAntialiasing)
      , m_undoImageId("")
      , m_frameId(currentSelection->getFrameId()) {
    TImageP image(currentSelection->getCurrentImage());
    if (!image) return;

    if (TToonzImageP ti = image) {
      m_beforeMask =
          m_isPastedSelection ? ti->inkMask() : currentSelection->beforeMask();
      if (!m_beforeMask.empty()) m_beforeLift = currentSelection->beforeLift();
    }
    m_imageId = "UndoPasteImage_" + std::to_string(m_id);
    TImageCache::instance()->add(m_imageId, image, false);

    m_floatingImageId =
        "UndoPasteFloatingSelection_floating_" + std::to_string(m_id);
    TRasterP floatingRas = currentSelection->getFloatingSelection();
    TImageP floatingImage;
    if (TRasterCM32P toonzRas = (TRasterCM32P)(floatingRas))
      floatingImage = TToonzImageP(toonzRas, toonzRas->getBounds());
    else if (TRaster32P fullColorRas = (TRaster32P)(floatingRas))
      floatingImage = TRasterImageP(fullColorRas);
    else if (TRasterGR8P grRas = (TRasterGR8P)(floatingRas))
      floatingImage = TRasterImageP(grRas);
    TImageCache::instance()->add(m_floatingImageId, floatingImage, false);
    m_cachedSize += getImageMemorySize(floatingImage.getPointer());

    m_oldFloatingImageId =
        "UndoPasteFloatingSelection_oldFloating_" + std::to_string(m_id);
    TRasterP oldFloatingRas = currentSelection->getOriginalFloatingSelection();
    TImageP olfFloatingImage;
    if (TRasterCM32P toonzRas = (TRasterCM32P)(oldFloatingRas))
      olfFloatingImage = TToonzImageP(toonzRas, toonzRas->getBounds());
    else if (TRaster32P fullColorRas = (TRaster32P)(oldFloatingRas))
      olfFloatingImage = TRasterImageP(fullColorRas);
    else if (TRasterGR8P grRas = (TRasterGR8P)(oldFloatingRas))
      olfFloatingImage = TRasterImageP(grRas);
    TImageCache::instance()->add(m_oldFloatingImageId, olfFloatingImage, false);

    TPaletteP imgPalette = image->getPalette();
    m_newPalette         = imgPalette ? imgPalette->clone() : 0;
    TRasterP rasImage    = getRaster(image);
    TRectD wRect         = m_selectionRect.enlarge(2);
    TRect rRect          = convertWorldToRaster(wRect, image);
    rRect *= rasImage->getBounds();
    if (!rRect.isEmpty()) {
      m_undoImageId = "UndoPasteFloatingSelection_undo" + std::to_string(m_id);
      TRasterP undoRas = rasImage->extract(rRect)->clone();
      TImageP undoImage;
      if (TRasterCM32P toonzRas = (TRasterCM32P)(undoRas))
        undoImage = TToonzImageP(toonzRas, toonzRas->getBounds());
      else if (TRaster32P fullColorRas = (TRaster32P)(undoRas))
        undoImage = TRasterImageP(fullColorRas);
      else if (TRasterGR8P grRas = (TRasterGR8P)(undoRas))
        undoImage = TRasterImageP(grRas);
      TImageCache::instance()->add(m_undoImageId, undoImage, false);
      m_cachedSize += getImageMemorySize(undoImage.getPointer());
    }
    m_startPos = currentSelection->getStartPosition();
    m_id++;
    m_tool = TTool::getApplication()->getCurrentTool()->getTool();
  }

  ~UndoPasteFloatingSelection() {
    if (TImageCache::instance()->isCached(m_imageId))
      TImageCache::instance()->remove(m_imageId);
    if (TImageCache::instance()->isCached(m_floatingImageId))
      TImageCache::instance()->remove(m_floatingImageId);
    if (TImageCache::instance()->isCached(m_oldFloatingImageId))
      TImageCache::instance()->remove(m_oldFloatingImageId);
    if (TImageCache::instance()->isCached(m_undoImageId))
      TImageCache::instance()->remove(m_undoImageId);
  }

  void undo() const override {
    TImageP image = TImageCache::instance()->get(m_imageId, false);
    if (!image) return;
    TRasterP rasImage = getRaster(image);
    TRectD wRect      = m_selectionRect.enlarge(2);
    TRect rRect       = convertWorldToRaster(wRect, image);
    rRect *= rasImage->getBounds();
    if (!m_undoImageId.empty()) {
      TImageP undoImage = TImageCache::instance()->get(m_undoImageId, false);
      if (!undoImage) return;
      if (TToonzImageP ti = image) ti->setInkMask({});
      rasImage->copy(getRaster(undoImage), rRect.getP00());
    }

    TXshSimpleLevelP sl(m_imageCell.getSimpleLevel());
    const TFrameId &fid = m_imageCell.m_frameId;

    if (m_beforeLift) {
      RasterSelectionRestore::restoreIfUnchanged(rasImage, m_beforeLift,
                                                 m_startPos, TAffine(), false);
    } else if (!m_isPastedSelection) {
      TImageP floatingImage =
          TImageCache::instance()->get(m_oldFloatingImageId, false);
      if (!floatingImage) return;
      TRasterP floatingRaster = getRaster(floatingImage);
      TRop::over(rasImage, floatingRaster, m_startPos);
    }
    if (TToonzImageP ti = image) ti->setInkMask(m_beforeMask);

    ToolUtils::updateSaveBox(sl, fid);

    if (m_oldPalette) image->getPalette()->assign(m_oldPalette->clone());
    TTool::Application *app = TTool::getApplication();
    app->getPaletteController()
        ->getCurrentLevelPalette()
        ->notifyPaletteChanged();

    removeLevelAndFrameIfNeeded();
    if (m_createdFrame) app->getCurrentXsheet()->notifyXsheetChanged();

    if (!m_tool) return;
    m_tool->notifyImageChanged(m_frameId);
    m_tool->invalidate();
  }

  void redo() const override {
    TImageP image = TImageCache::instance()->get(m_imageId, false);
    TImageP floatingImage =
        TImageCache::instance()->get(m_floatingImageId, false);
    if (!floatingImage || !image) return;

    TTool::Application *app = TTool::getApplication();
    insertLevelAndFrameIfNeeded();
    if (m_createdFrame) app->getCurrentXsheet()->notifyXsheetChanged();

    TRasterP floatingRas = getRaster(floatingImage);

    TXshSimpleLevelP sl(m_imageCell.getSimpleLevel());
    const TFrameId &fid = m_imageCell.m_frameId;

    if (!m_isPastedSelection) deleteSelectionWithoutUndo(image, m_strokes);

    TRasterP ras = getRaster(image);
    pasteFloatingSelectionWithoutUndo(image, floatingRas, m_transformation,
                                      m_selectionRect, m_noAntialiasing,
                                      m_floatingMask);

    ToolUtils::updateSaveBox(sl, fid);

    if (m_newPalette) image->getPalette()->assign(m_newPalette->clone());
    app->getPaletteController()
        ->getCurrentLevelPalette()
        ->notifyPaletteChanged();
    if (!m_tool) return;
    m_tool->notifyImageChanged(m_frameId);
    m_tool->invalidate();
  }

  int getSize() const override {
    return clampSize(
        (TINT64)sizeof(*this) + m_cachedSize +
        (m_beforeMask.size() + m_floatingMask.size()) *
            sizeof(SelectionInkMask::value_type) +
        (m_beforeLift ? getRasterMemorySize(m_beforeLift.getPointer()) : 0));
  }

  QString getHistoryString() override { return QObject::tr("Paste"); }
};

int UndoPasteFloatingSelection::m_id = 0;

//=============================================================================
// Next methods are used to compute intersection between selected stroke and
// image box
//-----------------------------------------------------------------------------
/*! Help function.*/
TSegment getSegmentByIndex(TRectD rect, int index) {
  if (index == 0) return TSegment(rect.getP00(), rect.getP01());
  if (index == 1) return TSegment(rect.getP01(), rect.getP11());
  if (index == 2) return TSegment(rect.getP11(), rect.getP10());
  if (index == 3) return TSegment(rect.getP10(), rect.getP00());
  return TSegment();
}

//-----------------------------------------------------------------------------
/*! Help function. precPoint -> point */
bool isClockwise(TRectD bbox, int segmentIndex, TThickPoint precPoint,
                 TThickPoint point) {
  if (segmentIndex == 0) return precPoint.y > point.y;
  if (segmentIndex == 1) return precPoint.x > point.x;
  if (segmentIndex == 2) return precPoint.y < point.y;
  if (segmentIndex == 3) return precPoint.x < point.x;
  return true;
}

//-----------------------------------------------------------------------------
/*! Help function.*/
void addPointToVector(TThickPoint point, std::vector<TThickPoint> &points,
                      bool insertMiddlePoint) {
  if (insertMiddlePoint)
    points.push_back((points[points.size() - 1] + point) * 0.5);
  points.push_back(point);
}

//-----------------------------------------------------------------------------
/*! Return intersection between \b bbox and \b chuck;
    set segmentIndex to index of segment that contains intersection. */
TThickPoint getIntersectionPoint(TRectD bbox, const TThickQuadratic *chunk,
                                 int &segmentIndex,
                                 bool secondChunkIntersection) {
  TStroke stroke;
  std::vector<TThickPoint> points;
  points.push_back(chunk->getThickP0());
  points.push_back(chunk->getThickP1());
  points.push_back(chunk->getThickP2());
  stroke.reshape(&points[0], points.size());

  std::vector<DoublePair> intersectionInfo;

  std::vector<DoublePair> intersections;
  TSegment segment0(bbox.getP00(), bbox.getP01());
  int count0 = intersect(stroke, segment0, intersections);
  if (count0 > 0) {
    DoublePair pair;
    pair.first  = intersections[0].first;
    pair.second = 0;
    intersectionInfo.push_back(pair);
    intersections.clear();
  }
  TSegment segment1(bbox.getP01(), bbox.getP11());
  int count1 = intersect(stroke, segment1, intersections);
  if (count1 > 0) {
    DoublePair pair;
    pair.first  = intersections[0].first;
    pair.second = 1;
    intersectionInfo.push_back(pair);
    intersections.clear();
  }
  TSegment segment2(bbox.getP11(), bbox.getP10());
  int count2 = intersect(stroke, segment2, intersections);
  if (count2 > 0) {
    DoublePair pair;
    pair.first  = intersections[0].first;
    pair.second = 2;
    intersectionInfo.push_back(pair);
    intersections.clear();
  }
  TSegment segment3(bbox.getP10(), bbox.getP00());
  int count3 = intersect(stroke, segment3, intersections);
  if (count3 > 0) {
    DoublePair pair;
    pair.first  = intersections[0].first;
    pair.second = 3;
    intersectionInfo.push_back(pair);
    intersections.clear();
  }
  int infoSize = intersectionInfo.size();
  assert(infoSize <= 2);
  if (infoSize == 1) {
    segmentIndex = intersectionInfo[0].second;
    return stroke.getPoint(intersectionInfo[0].first);
  } else if (infoSize == 2) {
    double firstT  = intersectionInfo[0].first;
    double secondT = intersectionInfo[1].first;
    if (!secondChunkIntersection) {
      if (firstT < secondT) {
        segmentIndex = intersectionInfo[0].second;
        return stroke.getPoint(intersectionInfo[0].first);
      } else {
        segmentIndex = intersectionInfo[1].second;
        return stroke.getPoint(intersectionInfo[1].first);
      }
    } else {
      if (firstT > secondT) {
        segmentIndex = intersectionInfo[0].second;
        return stroke.getPoint(intersectionInfo[0].first);
      } else {
        segmentIndex = intersectionInfo[1].second;
        return stroke.getPoint(intersectionInfo[1].first);
      }
    }
  }
  segmentIndex = -1;
  return TThickPoint();
}

//-----------------------------------------------------------------------------
/*! Insert \b bbox corners in \b points if \b bbox corners are contained in \b
 * outPoints stroke. */
void insertBoxCorners(TRectD bbox, std::vector<TThickPoint> &points,
                      std::vector<TThickPoint> outPoints,
                      int currentSegmentIndex, int precSegmentIndex) {
  if (outPoints[0] != outPoints[(int)outPoints.size() - 1])
    addPointToVector(outPoints[0], outPoints, true);
  assert((int)outPoints.size() % 2 == 1);
  TStroke *outPointsStroke = new TStroke();
  outPointsStroke->reshape(&(outPoints[0]), outPoints.size());
  TVectorImageP vi(new TVectorImage());
  vi->addStroke(outPointsStroke);
  vi->findRegions();
  assert((int)vi->getRegionCount() > 0);
  bool sameIndex = (precSegmentIndex == currentSegmentIndex);
  if (currentSegmentIndex == -1) return;
  int j;
  for (j = sameIndex ? 1 : 0; j < 2; j++) {
    bool clockwise = j;
    if (sameIndex)
      clockwise = isClockwise(bbox, currentSegmentIndex,
                              outPoints[outPoints.size() - 2],
                              outPoints[outPoints.size() - 1]);
    int segmentIndex = precSegmentIndex;
    if (sameIndex)
      segmentIndex =
          clockwise ? currentSegmentIndex - 1 : currentSegmentIndex + 1;
    if (segmentIndex < 0) segmentIndex = 3;
    if (segmentIndex > 3) segmentIndex = 0;
    while (segmentIndex != currentSegmentIndex) {
      if (sameIndex)  // controllo anche il segmento di partenza.
      {
        segmentIndex = currentSegmentIndex;
        sameIndex    = false;
      }
      TSegment s         = getSegmentByIndex(bbox, segmentIndex);
      TThickPoint corner = clockwise ? s.getP0() : s.getP1();
      int i;
      for (i = 0; i < (int)vi->getRegionCount(); i++)
        if (vi->getRegion(i)->contains(corner)) {
          if ((int)points.size() % 2 == 1)
            points.push_back((points[points.size() - 1] + corner) * 0.5);
          points.push_back(corner);
        }
      segmentIndex = clockwise ? segmentIndex - 1 : segmentIndex + 1;
      if (segmentIndex < 0) segmentIndex = 3;
      if (segmentIndex > 3) segmentIndex = 0;
    }
  }
}

//-----------------------------------------------------------------------------

TStroke getStrokeByRect(TRectD r) {
  TStroke stroke;
  if (r.isEmpty()) return stroke;
  std::vector<TThickPoint> points;
  points.push_back(r.getP00());
  points.push_back((r.getP00() + r.getP01()) * 0.5);
  points.push_back(r.getP01());
  points.push_back((r.getP01() + r.getP11()) * 0.5);
  points.push_back(r.getP11());
  points.push_back((r.getP11() + r.getP10()) * 0.5);
  points.push_back(r.getP10());
  points.push_back((r.getP10() + r.getP00()) * 0.5);
  points.push_back(r.getP00());
  stroke.reshape(&(points[0]), points.size());
  stroke.setSelfLoop(true);
  return stroke;
}

//-----------------------------------------------------------------------------

TStroke getIntersectedStroke(TStroke &stroke, TRectD bbox) {
  int cpCount = stroke.getControlPointCount();
  if (cpCount == 0) return stroke;
  // isFirstTime, startSegmentIndex e startOutPoints sono usati nel il caso in
  // cui lo stroke inizia fuori dalla bbox.
  bool isFirstTime = true;
  std::vector<TThickPoint> points, outPoints, startOutPoints;
  TThickPoint precPoint    = stroke.getControlPoint(0);
  bool isPrecPointInternal = bbox.contains(precPoint);
  if (isPrecPointInternal)
    points.push_back(precPoint);
  else
    outPoints.push_back(precPoint);
  int i;
  int precSegmentIndex, currentSegmentIndex, startSegmentIndex,
      precChunkIndex = -1;
  for (i = 1; i < stroke.getControlPointCount(); i++) {
    TThickPoint point    = stroke.getControlPoint(i);
    bool isPointInternal = bbox.contains(point);
    if (isPointInternal && isPrecPointInternal)
      addPointToVector(point, points, (int)points.size() % 2 != i % 2);
    if (!isPointInternal && !isPrecPointInternal)
      addPointToVector(
          point, outPoints,
          (int)outPoints.size() > 0 && (int)outPoints.size() % 2 != i % 2);
    if (isPointInternal != isPrecPointInternal) {
      // Devo trovare l'intersezione
      int chunkIndex = (i % 2 == 0) ? (i * 0.5) - 1 : i * 0.5;
      TThickPoint p  = getIntersectionPoint(bbox, stroke.getChunk(chunkIndex),
                                           currentSegmentIndex,
                                           chunkIndex == precChunkIndex);

      // exactly match the position with the edge of bbox
      // or the pasted raster may offset by 1pixel due to truncation in
      // ToonzImageUtils::convertWorldToRaster()
      if (areAlmostEqual(p.x, bbox.getP00().x, 1e-6))
        p.x = bbox.getP00().x;
      else if (areAlmostEqual(p.x, bbox.getP11().x, 1e-6))
        p.x = bbox.getP11().x;
      if (areAlmostEqual(p.y, bbox.getP00().y, 1e-6))
        p.y = bbox.getP00().y;
      else if (areAlmostEqual(p.y, bbox.getP11().y, 1e-6))
        p.y = bbox.getP11().y;

      precChunkIndex = chunkIndex;
      addPointToVector(p, outPoints, (int)outPoints.size() % 2 == 1);
      if (!isPrecPointInternal && points.size() > 0 && outPoints.size() > 0) {
        insertBoxCorners(bbox, points, outPoints, currentSegmentIndex,
                         precSegmentIndex);
        outPoints.clear();
      } else if (outPoints.size() > 0 && isFirstTime) {
        startSegmentIndex = currentSegmentIndex;
        startOutPoints    = outPoints;
        outPoints.clear();
      }
      isFirstTime      = false;
      precSegmentIndex = currentSegmentIndex;
      addPointToVector(p, points, (int)points.size() % 2 == 1);
      addPointToVector(p, outPoints, (int)outPoints.size() % 2 == 1);
    }
    if (isPointInternal && !isPrecPointInternal)
      addPointToVector(point, points, (int)points.size() % 2 != i % 2);
    if (!isPointInternal && isPrecPointInternal)
      addPointToVector(
          point, outPoints,
          (int)outPoints.size() > 0 && (int)outPoints.size() % 2 != i % 2);
    isPrecPointInternal = isPointInternal;
  }
  // Caso in cui lo stroke aveva il primo punto fuori dalla bbox
  if (!isPrecPointInternal && points.size() > 0 && outPoints.size() > 0) {
    int t;
    for (t = 0; t < (int)outPoints.size(); t++)
      addPointToVector(outPoints[t], startOutPoints,
                       (int)startOutPoints.size() % 2 != 2);
    insertBoxCorners(bbox, points, startOutPoints, startSegmentIndex,
                     currentSegmentIndex);
    outPoints.clear();
  }

  // Caso particolare in cui lo stroke non ha intersezione con la bbox
  if (points.size() == 0) {  // Lo stroke e' completamente contenuto nella bbox
    if (bbox.contains(precPoint))
      return stroke;
    else
      return getStrokeByRect(bbox);
  }
  if (points[0] != points[(int)points.size() - 1])
    addPointToVector(points[0], points, true);

  assert((int)points.size() % 2 == 1);
  TStroke intersectedStroke;
  intersectedStroke.reshape(&(points[0]), points.size());
  intersectedStroke.setSelfLoop(true);
  return intersectedStroke;
}

}  // namespace

//=============================================================================
// RasterSelection
//-----------------------------------------------------------------------------

RasterSelection::RasterSelection()
    : TSelection()
    , m_currentImage()
    , m_oldPalette(0)
    , m_selectionBbox()
    , m_affine()
    , m_startPosition()
    , m_floatingSelection()
    , m_originalfloatingSelection()
    , m_fid()
    , m_transformationCount(0)
    , m_isPastedSelection(false)
    , m_noAntialiasing(false)
    , m_createdFrame(false)
    , m_createdLevel(false)
    , m_renumberedLevel(false) {
  m_strokes.clear();
  m_originalStrokes.clear();
}

//-----------------------------------------------------------------------------

RasterSelection::RasterSelection(const RasterSelection &src)
    : TSelection()
    , m_currentImage(src.m_currentImage)
    , m_currentImageCell(src.m_currentImageCell)
    , m_oldPalette(src.m_oldPalette)
    , m_selectionBbox(src.m_selectionBbox)
    , m_strokes(src.m_strokes)
    , m_originalStrokes(src.m_originalStrokes)
    , m_affine(src.m_affine)
    , m_startPosition(src.m_startPosition)
    , m_beforeLift(src.m_beforeLift)
    , m_beforeMask(src.m_beforeMask)
    , m_originalMask(src.m_originalMask)
    , m_floatingMask(src.m_floatingMask)
    , m_fid(src.m_fid)
    , m_transformationCount(src.m_transformationCount)
    , m_isPastedSelection(src.m_isPastedSelection)
    , m_noAntialiasing(src.m_noAntialiasing)
    , m_createdFrame(src.m_createdFrame)
    , m_createdLevel(src.m_createdLevel)
    , m_renumberedLevel(src.m_renumberedLevel)

{
  setView(src.getView());
  if (src.isFloating()) {
    m_floatingSelection = src.m_floatingSelection->clone();
    if (src.m_originalfloatingSelection)
      m_originalfloatingSelection =
          src.m_originalfloatingSelection == src.m_floatingSelection
              ? m_floatingSelection
              : src.m_originalfloatingSelection->clone();
    assert(isFloating());
  }
}

//-----------------------------------------------------------------------------

//! Returns the clone of this selection
TSelection *RasterSelection::clone() const {
  RasterSelection *rs = new RasterSelection(*this);
  return rs;
}

//-----------------------------------------------------------------------------

//! Notify to the viewer that the selection is changed.
void RasterSelection::notify() {
  RasterSelection *selection = dynamic_cast<RasterSelection *>(
      TTool::getApplication()->getCurrentSelection()->getSelection());
  if (selection) selection->notifyView();
}

//-----------------------------------------------------------------------------

//! Empty the selection.
//! If the selection is floating, the floating image is pasted using the current
//! transformation.
void RasterSelection::selectNone() {
  if (isFloating()) {
    pasteFloatingSelection();
    notify();
    return;
  }
  m_selectionBbox = TRectD();
  m_strokes.clear();
  m_originalStrokes.clear();
  m_affine                    = TAffine();
  m_startPosition             = TPoint();
  m_floatingSelection         = TRasterP();
  m_originalfloatingSelection = TRasterP();
  m_beforeLift                = TRasterP();
  m_beforeMask.clear();
  m_originalMask.clear();
  m_floatingMask.clear();
  m_transformationCount       = 0;
  m_isPastedSelection         = false;
  m_oldPalette                = 0;
  m_createdFrame              = false;
  m_createdLevel              = false;
  m_renumberedLevel           = false;
  notify();
}

//-----------------------------------------------------------------------------

void RasterSelection::combine(const QPainterPath &shape, Operation op) {
  if (!m_currentImage || isFloating() || isTransformed()) return;
  const auto bounds = convertRasterToWorld(
      getRaster(m_currentImage)->getBounds(), m_currentImage);
  QPainterPath canvas;
  canvas.addRect(bounds.x0, bounds.y0, bounds.getLx(), bounds.getLy());
  auto result = shape.intersected(canvas);
  const auto current = selectionPath(m_strokes);
  switch (op) {
    case Operation::Add:
      result = current.united(result);
      break;
    case Operation::Subtract:
      result = current.subtracted(result);
      break;
    case Operation::Intersect:
      result = current.intersected(result);
      break;
    case Operation::Replace:
      break;
  }
  m_strokes = selectionContours(result);
  m_originalStrokes = m_strokes;
  m_selectionBbox = getStrokesBound(m_strokes);
  notify();
}

void RasterSelection::select(TStroke &stroke, Operation op) {
  if (!m_strokes.empty()) {
    combine(selectionPath({stroke}), op);
    return;
  }
  TRect box                 = getRaster(m_currentImage)->getBounds();
  TRectD rasterBbox         = convertRasterToWorld(box, m_currentImage);
  TStroke intersectedStroke = getIntersectedStroke(stroke, rasterBbox);
  if ((int)intersectedStroke.getControlPointCount() == 0) return;
  m_strokes.push_back(intersectedStroke);
  m_originalStrokes.push_back(intersectedStroke);
  notify();
}

//-----------------------------------------------------------------------------

void RasterSelection::select(const TRectD &rect, Operation op) {
  if (!m_strokes.empty()) {
    QPainterPath shape;
    if (!rect.isEmpty())
      shape.addRect(rect.x0, rect.y0, rect.getLx(), rect.getLy());
    combine(shape, op);
    return;
  }
  assert(!!m_currentImage);
  TRectD r  = rect;
  TRect box = getRaster(m_currentImage)->getBounds();
  r *= convertRasterToWorld(box, m_currentImage);
  if (!r.isEmpty()) {
    TStroke stroke = getStrokeByRect(r);
    if ((int)stroke.getControlPointCount() == 0) return;
    m_strokes.push_back(stroke);
    m_originalStrokes.push_back(stroke);
  }
  notify();
}

//-----------------------------------------------------------------------------

void RasterSelection::selectAll() {
  if (!m_currentImage) return;
  selectNone();
  TRectD wRect = convertRasterToWorld(getRaster(m_currentImage)->getBounds(),
                                      m_currentImage);
  select(wRect);
}

//-----------------------------------------------------------------------------

bool RasterSelection::isEmpty() const {
  return getStrokesBound(m_strokes).isEmpty();
}

//-----------------------------------------------------------------------------

void RasterSelection::enableCommands() {
  enableCommand(this, MI_IncreaseLineWeight,
                &RasterSelection::increaseLineWeight);
  enableCommand(this, MI_ReduceLineWeight, &RasterSelection::reduceLineWeight);
  enableRepeatableCommand(this, MI_Clear, &RasterSelection::deleteSelection);
  enableRepeatableCommand(this, MI_Cut, &RasterSelection::cutSelection);
  enableRepeatableCommand(this, MI_Copy, &RasterSelection::copySelection);
  enableRepeatableCommand(this, MI_Paste, &RasterSelection::pasteSelection);
  enableCommand(this, MI_SelectAll, &RasterSelection::selectAll);
}

//-----------------------------------------------------------------------------

bool RasterSelection::isFloating() const { return m_floatingSelection; }

//-----------------------------------------------------------------------------

void RasterSelection::transform(const TAffine &affine) {
  m_affine = affine * m_affine;
}

//-----------------------------------------------------------------------------

void RasterSelection::makeFloating() {
  if (isEmpty()) return;
  if (!m_currentImage) return;

  if (!isEditable()) return;

  m_floatingSelection =
      getImageFromSelection(m_currentImage, *this, &m_floatingMask);
  if (!m_floatingSelection) return;
  m_originalMask = m_floatingMask;
  if (TToonzImageP ti = m_currentImage) m_beforeMask = ti->inkMask();
  // Affine edits only change placement. Deformers produce a separate raster,
  // so keep the masked source for undo and use the second buffer for the
  // unmasked pixels before the cut (including transparent RGB and CM tones).
  m_originalfloatingSelection = m_floatingSelection;
  TRasterP target             = getRaster(m_currentImage);
  TRect bounds(m_startPosition, m_floatingSelection->getSize());
  m_beforeLift = target->extract(bounds)->clone();
  deleteSelectionWithoutUndo(m_currentImage, m_strokes);

  ToolUtils::updateSaveBox();
  TTool *tool = TTool::getApplication()->getCurrentTool()->getTool();
  tool->notifyImageChanged(m_fid);
}

//-----------------------------------------------------------------------------

void RasterSelection::pasteFloatingSelection() {
  if (!isFloating()) return;

  assert(m_transformationCount != -1 && m_transformationCount != -2);

  if (m_isPastedSelection)
    TUndoManager::manager()->popUndo(m_transformationCount + 1);
  else
    TUndoManager::manager()->popUndo(m_transformationCount);

  // A deformation replaces the pixels even if its placement is identity.
  const bool restored = m_floatingSelection == m_originalfloatingSelection &&
                        RasterSelectionRestore::restoreIfUnchanged(
                            getRaster(m_currentImage), m_beforeLift,
                            m_startPosition, m_affine, m_isPastedSelection);
  if (restored || (m_transformationCount == 0 && !m_isPastedSelection))
    TUndoManager::manager()->popUndo(-1, true);
  else
    TUndoManager::manager()->add(new UndoPasteFloatingSelection(
        this, m_currentImageCell.getSimpleLevel(), m_oldPalette.getPointer(),
        m_noAntialiasing));

  if (restored) {
    if (TToonzImageP ti = m_currentImage) ti->setInkMask(m_beforeMask);
  } else
    pasteFloatingSelectionWithoutUndo(m_currentImage, m_floatingSelection,
                                      m_affine, getSelectionBbox(),
                                      m_noAntialiasing, m_floatingMask);

  ToolUtils::updateSaveBox(m_currentImageCell.getSimpleLevel(),
                           m_currentImageCell.getFrameId());

  setFloatingSeletion(TRasterP());
  selectNone();

  TTool *tool = TTool::getApplication()->getCurrentTool()->getTool();
  tool->notifyImageChanged(m_fid);
}

//-----------------------------------------------------------------------------

static bool isMeshDeformed(TXsheet* xsh, int colIndex, int rowIndex) {
  TStageObject* obj = xsh->getStageObject(TStageObjectId::ColumnId(colIndex));
  // Test for Mesh-deformed levels
  const TStageObjectId& parentId = obj->getParent();
  if (parentId.isColumn() && obj->getParentHandle()[0] != 'H') {
    TXshSimpleLevel* parentSl =
        xsh->getCell(rowIndex, parentId.getIndex()).getSimpleLevel();
    if (parentSl && parentSl->getType() == MESH_XSHLEVEL) return true;
  }
  return false;
}

void RasterSelection::changeLineWeightRange(bool grow) {
  auto app  = TTool::getApplication();
  auto tool = app->getCurrentTool()->getTool();
  TXshSimpleLevelP level(app->getCurrentLevel()->getSimpleLevel());
  TToonzImageP source = (TToonzImageP)m_currentImage;
  if (!source || !level || !tool || isEmpty() || isFloating() || !isEditable())
    return;

  auto frame           = app->getCurrentFrame();
  const bool filmstrip = frame->isEditingLevel();
  auto sheet           = app->getCurrentXsheet()->getXsheet();
  const int column     = filmstrip ? -1 : tool->getColumnIndex();
  const auto fid       = tool->getCurrentFid();
  if (level->getFrame(fid, true).getPointer() != m_currentImage.getPointer())
    return;
  // Filmstrip positions are ordered drawing IDs, including letter suffixes.
  std::vector<TFrameId> ids;
  int first = frame->getFrame();
  if (filmstrip) {
    ids     = level->getFids();
    auto it = std::find(ids.begin(), ids.end(), fid);
    if (it == ids.end()) return;
    first = int(it - ids.begin());
  } else if (!sheet || column < 0 || first < 0)
    return;

  QDialog dialog(QApplication::activeWindow());
  dialog.setWindowTitle(
      grow ? QObject::tr("Increase Line Weight over Frame Range")
           : QObject::tr("Reduce Line Weight over Frame Range"));
  QFormLayout form(&dialog);
  QComboBox drawing;
  QSpinBox row, dx, dy;
  if (filmstrip) {
    for (const auto& id : ids)
      drawing.addItem(QString::fromStdString(id.expand(TFrameId::NO_PAD)));
    drawing.setCurrentIndex(first);
    form.addRow(QObject::tr("From drawing"), new QLabel(drawing.currentText()));
    form.addRow(QObject::tr("Through drawing"), &drawing);
  } else {
    row.setRange(1, sheet->getFrameCount());
    row.setValue(first + 1);
    form.addRow(QObject::tr("From frame"),
                new QLabel(QString::number(first + 1)));
    form.addRow(QObject::tr("Through frame"), &row);
  }
  dx.setRange(-99999, 99999);
  dy.setRange(-99999, 99999);
  form.addRow(QObject::tr("End offset X (pixels)"), &dx);
  form.addRow(QObject::tr("End offset Y (pixels)"), &dy);
  auto note = new QLabel(
      QObject::tr("The selection moves linearly to the end offset. "
                  "Each editable drawing of this level is changed once. "
                  "Other exposures of the same drawing will also change."));
  note->setWordWrap(true);
  form.addRow(note);
  QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  QObject::connect(&buttons, &QDialogButtonBox::accepted, &dialog,
                   &QDialog::accept);
  QObject::connect(&buttons, &QDialogButtonBox::rejected, &dialog,
                   &QDialog::reject);
  form.addRow(&buttons);
  if (dialog.exec() != QDialog::Accepted) return;

  // The modal event loop may have switched the active scene or drawing.
  if (app->getCurrentTool()->getTool() != tool ||
      app->getCurrentLevel()->getSimpleLevel() != level.getPointer() ||
      app->getCurrentXsheet()->getXsheet() != sheet ||
      frame->isEditingLevel() != filmstrip || tool->getCurrentFid() != fid ||
      (!filmstrip &&
       (tool->getColumnIndex() != column || frame->getFrame() != first)) ||
      (filmstrip && ids != level->getFids()) ||
      m_currentImage.getPointer() != source.getPointer() ||
      level->getFrame(fid, true).getPointer() != m_currentImage.getPointer() ||
      isEmpty() || isFloating() || !isEditable())
    return;

  const int last = filmstrip ? drawing.currentIndex() : row.value() - 1;
  if (last < 0 || (!filmstrip && last >= sheet->getFrameCount())) return;
  const int step = last < first ? -1 : 1;
  // For held or reused drawings use the first occurrence in travel order.
  const auto outline = m_strokes;
  std::set<TFrameId> visited;
  TUndoLazyBlock block;
  for (int i = first; i != last + step; i += step) {
    TFrameId target;
    if (filmstrip) {
      target = ids[i];
    } else {
      const auto& cell = sheet->getCell(i, column);
      if (cell.getSimpleLevel() != level.getPointer() ||
          isMeshDeformed(sheet, column, i))
        continue;
      target = cell.getFrameId();
    }
    if (!visited.insert(target).second || level->isFrameReadOnly(target))
      continue;
    TToonzImageP image = (TToonzImageP)level->getFrame(target, true);
    if (!image || !image->getRaster()) continue;
    auto ras       = image->getRaster();
    const double t = first == last ? 0.0 : double(i - first) / (last - first);
    auto strokes   = outline;
    for (auto& stroke : strokes)
      stroke.transform(TTranslation(t * dx.value(), t * dy.value()));
    auto changes = applyLineWeight(
        ras, strokes, convertWorldToRaster(getStrokesBound(strokes), ras),
        grow);
    if (changes.empty()) continue;
    block.open();
    auto undo = new LineWeightUndo(level.getPointer(), target, grow,
                                   std::move(changes));
    undo->notify();
    TUndoManager::manager()->add(undo);
  }
}

void RasterSelection::fillSpace() {
  auto app = TTool::getApplication();
  auto level = app->getCurrentLevel()->getSimpleLevel();
  if (!level || !m_currentImage || isEmpty() || isFloating() ||
      isTransformed() || !isEditable()) return;
  const auto fid = app->getCurrentTool()->getTool()->getCurrentFid();
  if (level->getFrame(fid, true).getPointer() != m_currentImage.getPointer())
    return;
  const int id = app->getCurrentLevelStyleIndex();
  auto palette = level->getPalette();
  if (!palette || id < 0 || id >= palette->getStyleCount()) return;

  auto fill = [&](auto value) {
    using Pixel = decltype(value);
    TRasterPT<Pixel> ras = getRaster(m_currentImage);
    if (!ras) return;
    auto undo = std::make_unique<SpaceFillUndo<Pixel>>(level, fid, value);
    if (!undo->capture(ras, m_strokes)) return;
    undo->redo();
    TUndoManager::manager()->add(undo.release());
  };
  if (TToonzImageP ti = (TToonzImageP)m_currentImage) {
    if (id > TPixelCM32::getMaxPaint() || ti->getPalette() != palette) return;
    fill(TPixelCM32(0, id, 255));
  } else {
    auto style = palette->getStyle(id);
    if (!style || !style->hasMainColor()) return;
    auto color = style->getMainColor();
    premult(color);
    fill(color);
  }
}

void RasterSelection::changeLineWeight(bool grow) {
  TToonzImageP image     = (TToonzImageP)m_currentImage;
  auto app               = TTool::getApplication();
  TXshSimpleLevel *level = app->getCurrentLevel()->getSimpleLevel();
  if (!image || !level || isEmpty() || isFloating() || !isEditable()) return;
  auto fid = app->getCurrentTool()->getTool()->getCurrentFid();
  if (level->getFrame(fid, true).getPointer() != m_currentImage.getPointer())
    return;
  auto ras     = image->getRaster();
  auto changes = applyLineWeight(
      ras, m_strokes, convertWorldToRaster(getSelectionBound(), ras), grow);
  if (changes.empty()) return;
  auto undo = new LineWeightUndo(level, fid, grow, std::move(changes));
  undo->notify();
  TUndoManager::manager()->add(undo);
}

void RasterSelection::cancelTransform(bool keepSelection) {
  if (!isFloating() || m_isPastedSelection || !m_beforeLift) return;
  auto *history = TUndoManager::manager();
  history->popUndo(m_transformationCount);
  history->popUndo(-1, true);
  RasterSelectionRestore::restoreIfUnchanged(getRaster(m_currentImage),
                                             m_beforeLift, m_startPosition,
                                             TAffine(), false);
  if (TToonzImageP ti = m_currentImage) ti->setInkMask(m_beforeMask);
  m_beforeMask.clear();
  m_originalMask.clear();
  m_floatingMask.clear();
  m_floatingSelection         = TRasterP();
  m_originalfloatingSelection = TRasterP();
  m_beforeLift                = TRasterP();
  m_affine                    = TAffine();
  m_transformationCount       = 0;
  m_strokes = m_originalStrokes;
  if (keepSelection)
    notify();
  else
    selectNone();
  ToolUtils::updateSaveBox(m_currentImageCell.getSimpleLevel(),
                           m_currentImageCell.m_frameId);
  TTool::getApplication()->getCurrentTool()->getTool()->notifyImageChanged(
      m_fid);
}

bool RasterSelection::canKeepInColumn() const {
  auto *app = TTool::getApplication();
  if (m_isPastedSelection || !app->getCurrentFrame()->isEditingScene())
    return false;
  auto *sheet = app->getCurrentXsheet()->getXsheet();
  int col     = app->getCurrentColumn()->getColumnIndex();
  int row     = app->getCurrentFrame()->getFrame();
  return sheet && sheet->getScene() && col >= 0 && row >= 0 &&
         m_currentImageCell.getSimpleLevel() &&
         sheet->getCell(row, col) == m_currentImageCell &&
         m_currentImageCell.getImage(false, 1) == m_currentImage;
}

bool RasterSelection::keepInColumn(const TPointD &p00, const TPointD &p10,
                                   const TPointD &p01, const TPointD &p11) {
  if (!canKeepInColumn() || !isEditable() || isEmpty()) return false;
  auto *app         = TTool::getApplication();
  auto *sheet       = app->getCurrentXsheet()->getXsheet();
  auto *scene       = sheet->getScene();
  const int parent  = app->getCurrentColumn()->getColumnIndex();
  const int row     = app->getCurrentFrame()->getFrame();
  auto *source      = m_currentImageCell.getSimpleLevel();
  const TPointD dpi = source->getDpi(m_currentImageCell.m_frameId);
  RasterSelectionPlacement::Channels channels;
  if (!RasterSelectionPlacement::compute(getOriginalSelectionBound(), p00, p10,
                                         p01, p11, dpi, channels))
    return false;

  if (!isFloating()) makeFloating();
  if (!m_beforeLift || !m_originalfloatingSelection) return false;
  TRasterP pixels = SelectionCanvas::create(
      getRaster(m_currentImage), m_originalfloatingSelection, m_startPosition);
  if (!pixels) return false;

  TImageP image;
  int type;
  if (TRasterCM32P cm = (TRasterCM32P)pixels) {
    // Let updateSaveBox measure the artwork independently of the canvas.
    TToonzImageP ti(cm, TRect());
    RasterSelectionMask::place(ti, m_originalMask, m_startPosition);
    ti->setDpi(dpi.x, dpi.y);
    image = ti;
    type  = TZP_XSHLEVEL;
  } else if (TRaster32P rgba = (TRaster32P)pixels) {
    TRasterImageP ri(rgba);
    ri->setDpi(dpi.x, dpi.y);
    image = ri;
    type  = OVL_XSHLEVEL;
  } else {
    return false;
  }

  TXshLevelP level = scene->createNewLevel(type);
  if (!level) return false;
  auto *sl    = level->getSimpleLevel();
  auto *props = sl->getProperties();
  props->setImageRes(pixels->getSize());
  props->setDpiPolicy(LevelProperties::DP_ImageDpi);
  props->setImageDpi(dpi);
  props->setDpi(dpi);
  if (source->getPalette()) sl->setPalette(source->getPalette()->clone());
  const TFrameId fid(1);
  sl->setFrame(fid, image);
  ToolUtils::updateSaveBox(sl, fid);
  std::unique_ptr<KeepSelectionUndo> undo(new KeepSelectionUndo(
      sheet, row, parent, TXshCell(level, fid), m_beforeLift, *this, channels));
  if (!undo->expose()) {
    scene->getLevelSet()->removeLevel(sl);
    return false;
  }

  TUndoManager::manager()->popUndo(m_transformationCount);
  setFloatingSeletion(TRasterP());
  selectNone();
  undo->refresh(true);
  TUndoManager::manager()->add(undo.release());
  return true;
}

void RasterSelection::deleteSelection() {
  if (!m_currentImage) return;
  TTool::Application *app = TTool::getApplication();
  TXshSimpleLevel *level  = app->getCurrentLevel()->getSimpleLevel();
  if (!isEditable()) {
    DVGui::error(
        QObject::tr("The selection cannot be deleted. It is not editable."));
    return;
  }

  // we have to remove all undo transformation and the undo for the makeFloating
  // operation!
  if (isFloating()) {
    assert(m_transformationCount != -1 && m_transformationCount != -2);
    if (m_isPastedSelection)
      TUndoManager::manager()->popUndo(m_transformationCount + 1);
    else
      TUndoManager::manager()->popUndo(m_transformationCount);
  }
  if (!isPastedSelection() && !isEmpty())
    TUndoManager::manager()->add(new UndoDeleteSelection(this, level));

  if (!isFloating())
    deleteSelectionWithoutUndo(m_currentImage, m_strokes);
  else if (m_oldPalette)
    m_currentImage->getPalette()->assign(m_oldPalette.getPointer());
  m_floatingSelection         = TRasterP();
  m_originalfloatingSelection = TRasterP();
  m_beforeLift                = TRasterP();

  ToolUtils::updateSaveBox();
  selectNone();
  app->getPaletteController()->getCurrentLevelPalette()->notifyPaletteChanged();
  TTool *tool = app->getCurrentTool()->getTool();
  tool->notifyImageChanged(m_fid);
}

//-----------------------------------------------------------------------------

void RasterSelection::copySelection() {
  if (isEmpty() || !m_currentImage) return;
  TRasterP ras;
  SelectionInkMask mask;
  if (!isFloating())
    ras = getImageFromSelection(m_currentImage, *this, &mask);
  else {
    ras = m_floatingSelection;
    mask = m_floatingMask;
  }

  double dpix, dpiy;
  std::vector<TRectD> rect;
  TRectD bounds;
  for (const TStroke &stroke : m_strokes) bounds += stroke.getBBox();
  if (bounds.isEmpty())
    bounds = TRectD(-ras->getLx() / 2.0, -ras->getLy() / 2.0,
                    ras->getLx() / 2.0, ras->getLy() / 2.0);
  if (TToonzImageP ti = (TToonzImageP)(m_currentImage)) {
    std::unique_ptr<ToonzImageData> data(new ToonzImageData());
    ti->getDpi(dpix, dpiy);
    data->setData(ras, ti->getPalette(), dpix, dpiy, ti->getSize(), rect,
                  m_strokes, m_originalStrokes, m_affine);
    if (!mask.empty())
      data->QMimeData::setData(InkMaskFormat, encodeInkMask(mask));
    data->setImageData(clipboardImage(ras, ti->getPalette()));
    QByteArray payload =
        encodeDrawing(ras, ti->getPalette(), dpix, dpiy, bounds, m_affine);
    if (!payload.isEmpty())
      data->QMimeData::setData(DrawingClipboardFormat, payload);
    QApplication::clipboard()->setMimeData(data.release());
  } else if (TRasterImageP ri = (TRasterImageP)(m_currentImage)) {
    std::unique_ptr<FullColorImageData> data(new FullColorImageData());
    ri->getDpi(dpix, dpiy);
    data->setData(ras, ri->getPalette(), dpix, dpiy, ri->getRaster()->getSize(),
                  rect, m_strokes, m_originalStrokes, m_affine);
    data->setImageData(clipboardImage(ras, ri->getPalette()));
    QByteArray payload =
        encodeDrawing(ras, ri->getPalette(), dpix, dpiy, bounds, m_affine);
    if (!payload.isEmpty())
      data->QMimeData::setData(DrawingClipboardFormat, payload);
    QApplication::clipboard()->setMimeData(data.release());
  }
}

//-----------------------------------------------------------------------------

void RasterSelection::cutSelection() {
  copySelection();
  deleteSelection();
}

//-----------------------------------------------------------------------------

bool RasterSelection::pasteSelection(const RasterImageData *riData) {
  std::vector<TRectD> rect;
  double currentDpiX, currentDpiY;
  double dpiX, dpiY;
  const ToonzImageData *toonzImageData =
      dynamic_cast<const ToonzImageData *>(riData);
  const FullColorImageData *fullColorData =
      dynamic_cast<const FullColorImageData *>(riData);
  if (TToonzImageP ti = (TToonzImageP)m_currentImage) {
    ti->getDpi(currentDpiX, currentDpiY);
    TRasterP cmRas;
    if (fullColorData) {
      DVGui::error(QObject::tr(
          "The copied selection cannot be pasted in the current drawing."));
      return false;
    }
    riData->getData(cmRas, dpiX, dpiY, rect, m_strokes, m_originalStrokes,
                    m_affine, m_currentImage->getPalette());
    if (!cmRas) return false;
    m_floatingSelection = cmRas;
    m_floatingMask      = decodeInkMask(toonzImageData, cmRas);
    m_originalMask      = m_floatingMask;
  } else if (TRasterImageP ri = (TRasterImageP)m_currentImage) {
    ri->getDpi(currentDpiX, currentDpiY);
    TRasterP ras;
    riData->getData(ras, dpiX, dpiY, rect, m_strokes, m_originalStrokes,
                    m_affine, ri->getPalette());
    if (!ras) return false;
    if (TRasterCM32P rasCM = ras) {
      TDimension dim = rasCM->getSize();
      TRaster32P app = TRaster32P(dim.lx, dim.ly);
      TRop::convert(app, rasCM, ri->getPalette());
      ras = app;
    }
    m_floatingSelection = ras;
  }
  if (m_floatingSelection)
    m_originalfloatingSelection = m_floatingSelection->clone();
  TScale sc;
  if (dpiX != 0 && dpiY != 0 && currentDpiX != 0 && currentDpiY != 0)
    sc = TScale(currentDpiX / dpiX, currentDpiY / dpiY);
  m_affine = m_affine * sc;
  return true;
}

//-----------------------------------------------------------------------------

void RasterSelection::pasteSelection() {
  TTool::Application *app = TTool::getApplication();
  TTool *tool             = app->getCurrentTool()->getTool();
  TImageP image           = tool->touchImage();

  if (!image) return;

  if (!isEditable()) {
    DVGui::error(
        QObject::tr("The selection cannot be pasted. It is not editable."));
    return;
  }

  TXshLevel *xl       = app->getCurrentLevel()->getLevel();
  TXshSimpleLevel *sl = xl ? xl->getSimpleLevel() : nullptr;
  int levelType       = sl ? sl->getType() : NO_XSHLEVEL;
  if (!sl) {
    const TXshCell &cell = TTool::getImageCell();
    sl                  = cell.getSimpleLevel();
    if (!sl || cell.getImage(false, 1) != image) return;
    if (sl->isReadOnly() || sl->isFrameReadOnly(cell.m_frameId)) return;
  }

  m_currentImage = image;
  m_fid          = tool->getCurrentFid();

  QClipboard *clipboard = QApplication::clipboard();
  const RasterImageData *riData =
      dynamic_cast<const RasterImageData *>(clipboard->mimeData());
  const StrokesData *stData =
      dynamic_cast<const StrokesData *>(clipboard->mimeData());
  std::unique_ptr<StrokesData> transferredStrokes;
  if (!stData && !riData) {
    transferredStrokes.reset(StrokesData::fromClipboard(clipboard->mimeData()));
    stData = transferredStrokes.get();
  }
  std::unique_ptr<RasterImageData> transferredData;
  if (!riData && !stData) {
    transferredData = decodeDrawing(clipboard->mimeData());
    riData          = transferredData.get();
  }
  QImage clipImage = clipboard->image();
  if (!riData && !stData && clipImage.height() == 0) return;
  if (isFloating()) pasteFloatingSelection();
  selectNone();
  m_isPastedSelection = true;
  m_createdFrame      = tool->m_isFrameCreated;
  m_createdLevel      = tool->m_isLevelCreated;
  m_renumberedLevel   = tool->m_isLevelRenumbererd;

  if (!m_currentImageCell.getSimpleLevel()) {
    const TXshCell &imageCell = TTool::getImageCell();

    TImageP image =
        imageCell.getImage(false, 1);  // => See the onImageChanged() warning !

    TToonzImageP ti  = (TToonzImageP)image;
    TRasterImageP ri = (TRasterImageP)image;
    if (!ti && !ri) return;

    makeCurrent();
    setCurrentImage(image, imageCell);
  }
  if (m_currentImage->getPalette())
    m_oldPalette = m_currentImage->getPalette()->clone();
  if (stData) {
    if (TToonzImageP ti = m_currentImage)
      transferredData.reset(stData->toToonzImageData(ti));
    else {
      TRasterImageP ri = m_currentImage;
      assert(ri);
      double dpix, dpiy;
      ri->getDpi(dpix, dpiy);
      if (dpix == 0 || dpiy == 0) {
        TPointD dpi =
            tool->getXsheet()->getScene()->getCurrentCamera()->getDpi();
        dpix = dpi.x;
        dpiy = dpi.y;
        ri->setDpi(dpix, dpiy);
      }
      transferredData.reset(stData->toFullColorImageData(ri));
    }
    riData = transferredData.get();
  }

  if (!riData && clipImage.height() > 0 &&
      (levelType == OVL_XSHLEVEL ||
       m_currentImage->getType() == TImage::RASTER)) {
    // An image was pasted from outside OpenToonz

    // Set up variables
    std::vector<TRectD> rects;
    const std::vector<TStroke> strokes;
    const std::vector<TStroke> originalStrokes;
    TRasterImageP ri = m_currentImage;
    TAffine aff;
    TRasterP ras = rasterFromQImage(clipImage);
    // center the image in the viewer
    rects.push_back(TRectD(0.0 - clipImage.width() / 2,
                           0.0 - clipImage.height() / 2, clipImage.width() / 2,
                           clipImage.height() / 2));

    TRectD r =
        TRectD(0.0 - (clipImage.width() / 2), 0.0 - (clipImage.height() / 2),
               clipImage.width() / 2, clipImage.height() / 2);
    TRect box = getRaster(m_currentImage)->getBounds();
    r *= convertRasterToWorld(box, m_currentImage);
    if (!r.isEmpty()) {
      TStroke stroke = getStrokeByRect(r);
      if ((int)stroke.getControlPointCount() == 0) return;
      m_strokes.push_back(stroke);
      m_originalStrokes.push_back(stroke);
    }
    // pack up the data to send to the next pasteSelection
    std::unique_ptr<FullColorImageData> qimageData(new FullColorImageData());

    qimageData->setData(ras, ri->getPalette(), 120.0, 120.0,
                        ri->getRaster()->getSize(), rects, m_strokes,
                        m_originalStrokes, aff);
    setSelectionBbox(TRectD(0.0 - clipImage.width() / 2,
                            0.0 - clipImage.height() / 2, clipImage.width() / 2,
                            clipImage.height() / 2));

    riData          = qimageData.get();
    transferredData = std::move(qimageData);
  }

  if (!riData) return;
  if (!pasteSelection(riData)) return;

  app->getPaletteController()->getCurrentLevelPalette()->notifyPaletteChanged();
  notify();
  if (m_createdFrame) tool->notifyImageChanged(m_fid);
  TUndoManager::manager()->add(new UndoPasteSelection(this, sl, m_oldPalette));
}

//-----------------------------------------------------------------------------

bool RasterSelection::isTransformed() { return !m_affine.isIdentity(); }

//-----------------------------------------------------------------------------

bool RasterSelection::isEditable() {
  TTool::Application *app = TTool::getApplication();
  TXshSimpleLevel *level  = app->getCurrentLevel()->getSimpleLevel();

  TFrameHandle *frame = app->getCurrentFrame();
  bool filmstrip      = frame->isEditingLevel();

  if (level) {
    if (level->isReadOnly()) return false;

    TFrameId frameId = app->getCurrentTool()->getTool()->getCurrentFid();
    if (level->isFrameReadOnly(frameId)) return false;
  }

  if (!filmstrip) {
    int colIndex = app->getCurrentTool()->getTool()->getColumnIndex();
    int rowIndex = frame->getFrame();
    if (app->getCurrentTool()->getTool()->isColumnLocked(colIndex))
      return false;

    TXsheet *xsh      = app->getCurrentXsheet()->getXsheet();
    if (isMeshDeformed(xsh, colIndex, rowIndex)) return false;
  }

  return true;
}

//-----------------------------------------------------------------------------

TRectD RasterSelection::getStrokesBound(std::vector<TStroke> strokes) const {
  int i;
  TRectD box = TRectD();
  for (i = 0; i < (int)strokes.size(); i++) box += strokes[i].getBBox();
  return box;
}

//-----------------------------------------------------------------------------

TRectD RasterSelection::getSelectionBound() const {
  if (m_strokes.size() == 0) return TRectD();
  TRectD selectionBox = getStrokesBound(m_strokes);
  if (isFloating()) selectionBox = m_affine * selectionBox;
  return selectionBox;
}

//-----------------------------------------------------------------------------

TRectD RasterSelection::getOriginalSelectionBound() const {
  if (m_originalStrokes.size() == 0) return TRectD();
  return getStrokesBound(m_originalStrokes);
}

//-----------------------------------------------------------------------------

TRectD RasterSelection::getSelectionBbox() const {
  TRectD rect = m_selectionBbox;
  if (isFloating()) rect = m_affine * m_selectionBbox;
  return rect;
}

//-----------------------------------------------------------------------------

void RasterSelection::setSelectionBbox(const TRectD &rect) {
  m_selectionBbox = rect;
}
