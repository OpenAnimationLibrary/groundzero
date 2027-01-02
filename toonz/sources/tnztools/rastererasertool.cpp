

// TnzTools includes
#include "tools/toolutils.h"
#include "tools/cursors.h"
#include "tools/tool.h"
#include "tools/toolcommandids.h"
#include "toonz/inksegmentedit.h"
#include "tools/toolhandle.h"
#include "tools/toonzrastereraserbuilder.h"

#include "bluredbrush.h"

// TnzQt includes
#include "toonzqt/icongenerator.h"

// TnzLib includes
#include "toonz/strokegenerator.h"
#include "toonz/ttilesaver.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/observer.h"
#include "toonz/toonzimageutils.h"
#include "toonz/levelproperties.h"
#include "toonz/stage2.h"
#include "toonz/ttileset.h"
#include "toonz/rasterstrokegenerator.h"
#include "toonz/txsheethandle.h"
#include "toonz/tframehandle.h"
#include "toonz/txshlevelhandle.h"
#include "toonz/tpalettehandle.h"
#include "toonz/tobjecthandle.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/preferences.h"
#include "toonz/fill.h"

// TnzBase includes
#include "tenv.h"

// TnzCore includes
#include "tstroke.h"
#include "tmathutil.h"
#include "drawutil.h"
#include "tcolorstyles.h"
#include "tundo.h"
#include "tvectorimage.h"
#include "ttoonzimage.h"
#include "tproperty.h"
#include "tgl.h"
#include "trop.h"
#include "tinbetween.h"
#include "ttile.h"
#include "tropcm.h"
#include "timage_io.h"

// Qt includes
#include <QCoreApplication>  // For Qt translation support
#include <QMetaObject>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <memory>
#include <map>
#include <mutex>
#include <utility>

using namespace ToolUtils;

#define LINES L"Lines"
#define AREAS L"Areas"
#define ALL L"Lines & Areas"

#define NORMALERASE L"Normal"
#define RECTERASE L"Rectangular"
#define FREEHANDERASE L"Freehand"
#define POLYLINEERASE L"Polyline"
#define SEGMENTERASE L"Segment"

#define LINEAR_INTERPOLATION L"Linear"
#define EASE_IN_INTERPOLATION L"Ease In"
#define EASE_OUT_INTERPOLATION L"Ease Out"
#define EASE_IN_OUT_INTERPOLATION L"Ease In/Out"

namespace {
struct RasterErasePrefs {
  TEnv::DoubleVar size;
  TEnv::StringVar type;
  TEnv::IntVar selective;
  TEnv::IntVar invert;
  TEnv::IntVar range;
  TEnv::StringVar colorType;
  TEnv::DoubleVar hardness;
  TEnv::IntVar pencil;
};
RasterErasePrefs erasePrefs{
    {"InknpaintEraseSize", 10},
    {"InknpaintEraseType", "Normal"},
    {"InknpaintEraseSelective", 0},
    {"InknpaintEraseInvert", 0},
    {"InknpaintEraseRange", 0},
    {"InknpaintEraseColorType", "Lines"},
    {"EraseHardness", 100},
    {"InknpaintErasePencil", 0}};
RasterErasePrefs hidePrefs{
    {"InknpaintRasterHideLineSize", 10},
    {"InknpaintRasterHideLineType", "Normal"},
    {"InknpaintRasterHideLineSelective", 0},
    {"InknpaintRasterHideLineInvert", 0},
    {"InknpaintRasterHideLineRange", 0},
    {"InknpaintRasterHideLineColorType", "Lines"},
    {"InknpaintRasterHideLineHardness", 100},
    {"InknpaintRasterHideLinePencil", 0}};
}  // namespace

namespace {

//==============================================================================
//   Tools Undo Classes
//==============================================================================

/*!
        "UNDO" function for the eraser in RECTERASE option
*/

class RectRasterUndo final : public TRasterUndo {
  TRectD m_modifyArea;
  TStroke *m_stroke;
  int m_styleId;
  std::wstring m_colorType;
  std::wstring m_eraseType;
  bool m_selective;
  bool m_invert;
  bool m_pencilMode;

public:
  RectRasterUndo(TTileSetCM32 *tileSet, const TRectD &modifyArea,
                 TStroke stroke, int styleId, std::wstring eraseType,
                 std::wstring colorType, TXshSimpleLevel *level, bool selective,
                 bool invert, bool pencil, const TFrameId &frameId)
      : TRasterUndo(tileSet, level, frameId, false, false, 0)
      , m_modifyArea(modifyArea)
      , m_styleId(styleId)
      , m_eraseType(eraseType)
      , m_colorType(colorType)
      , m_selective(selective)
      , m_invert(invert)
      , m_pencilMode(pencil) {
    m_stroke = new TStroke(stroke);
  }

  void redo() const override {
    TToonzImageP ti = getImage();
    if (!ti) return;
    bool eraseInk   = m_colorType == LINES || m_colorType == ALL;
    bool erasePaint = m_colorType == AREAS || m_colorType == ALL;
    if (m_eraseType == RECTERASE) {
      TRect rect = ToonzImageUtils::eraseRect(ti, m_modifyArea, m_styleId,
                                              eraseInk, erasePaint);
      if (!rect.isEmpty()) ToolUtils::updateSaveBox(m_level, m_frameId);

    } else if (m_eraseType == FREEHANDERASE || m_eraseType == POLYLINEERASE) {
      if (m_level) {
        TPoint pos;
        TRaster32P ras = convertStrokeToImage(
            m_stroke, ti->getRaster()->getBounds(), pos, m_pencilMode);
        if (!ras) return;
        ToonzImageUtils::eraseImage(ti, ras, pos, m_invert, eraseInk,
                                    erasePaint, m_selective, m_styleId);
        ToolUtils::updateSaveBox(m_level, m_frameId);
      }
    }
    TTool::getApplication()->getCurrentXsheet()->notifyXsheetChanged();
    notifyImageChanged();
  }

  int getSize() const override {
    return TRasterUndo::getSize() + sizeof(this) +
           m_stroke->getControlPointCount() * sizeof(TThickPoint) + 100;
  }

  ~RectRasterUndo() {
    if (m_stroke) delete m_stroke;
  }

  QString getToolName() override { return QString("Eraser Tool (Rect)"); }
  int getHistoryType() override { return HistoryType::EraserTool; }
};

//=====================================================================
/*!
        "UNDO" function for the eraser in NORMALERASE option
*/
class RasterEraserUndo final : public TRasterUndo {
  std::vector<TThickPoint> m_points;
  int m_styleId;
  bool m_selective;
  bool m_isPencil;
  ColorType m_colorType;
  int m_colorSelected;

public:
  RasterEraserUndo(TTileSetCM32 *tileSet,
                   const std::vector<TThickPoint> &points, ColorType colorType,
                   int styleId, bool selective, int colorSelected,
                   TXshSimpleLevel *level, const TFrameId &frameId,
                   bool isPencil)
      : TRasterUndo(tileSet, level, frameId, false, false, 0)
      , m_points(points)
      , m_styleId(styleId)
      , m_selective(selective)
      , m_colorType(colorType)
      , m_colorSelected(colorSelected)
      , m_isPencil(isPencil) {}

  void redo() const override {
    TToonzImageP image = m_level->getFrame(m_frameId, true);
    TRasterCM32P ras   = image->getRaster();
    RasterStrokeGenerator m_rasterTrack(ras, ERASE, m_colorType, 0, m_points[0],
                                        m_selective, m_colorSelected, false,
                                        !m_isPencil);
    // The tool drew the stroke one piece per pointer position and never the
    // half segment after the last of them. Drawing the whole sequence at once
    // adds that half segment and joins the pieces differently.
    m_rasterTrack.generateLastPieceOfStroke(m_isPencil);
    for (size_t i = 2; i < m_points.size(); i += 2) {
      m_rasterTrack.add(m_points[i]);
      m_rasterTrack.generateLastPieceOfStroke(m_isPencil);
    }
    image->setSavebox(image->getSavebox() +
                      m_rasterTrack.getBBox(m_rasterTrack.getPointsSequence()));
    ToolUtils::updateSaveBox();
    TTool::getApplication()->getCurrentXsheet()->notifyXsheetChanged();
    notifyImageChanged();
  }

  int getSize() const override {
    return sizeof(*this) + TRasterUndo::getSize();
  }

  QString getToolName() override { return QString("Eraser Tool"); }
  int getHistoryType() override { return HistoryType::EraserTool; }
};

//=====================================================================

class RasterBluredEraserUndo final : public TRasterUndo {
  std::vector<TThickPoint> m_points;
  int m_styleId;
  bool m_selective;
  int m_size;
  double m_hardness;
  std::wstring m_mode;

public:
  RasterBluredEraserUndo(TTileSetCM32 *tileSet,
                         const std::vector<TThickPoint> &points, int styleId,
                         bool selective, TXshSimpleLevel *level,
                         const TFrameId &frameId, int size, double hardness,
                         const std::wstring &mode)
      : TRasterUndo(tileSet, level, frameId, false, false, 0)
      , m_points(points)
      , m_styleId(styleId)
      , m_selective(selective)
      , m_size(size)
      , m_hardness(hardness)
      , m_mode(mode) {}

  void redo() const override {
    if (m_points.size() == 0) return;
    TToonzImageP image     = getImage();
    TRasterCM32P ras       = image->getRaster();
    TRasterCM32P backupRas = ras->clone();
    TRaster32P workRaster(ras->getSize());
    QRadialGradient brushPad = ToolUtils::getBrushPad(m_size, m_hardness);
    workRaster->clear();
    BluredBrush brush(workRaster, m_size, brushPad, false);
    std::vector<TThickPoint> points;
    points.push_back(m_points[0]);
    TRect bbox = brush.getBoundFromPoints(points);
    brush.addPoint(m_points[0], 1);
    brush.eraseDrawing(ras, ras, bbox, m_selective, m_styleId, m_mode);
    if (m_points.size() > 1) {
      points.clear();
      points.push_back(m_points[0]);
      points.push_back(m_points[1]);
      bbox = brush.getBoundFromPoints(points);
      brush.addArc(m_points[0], (m_points[0] + m_points[1]) * 0.5, m_points[1],
                   1, 1);
      brush.eraseDrawing(ras, backupRas, bbox, m_selective, m_styleId, m_mode);
      int i;
      for (i = 1; i + 2 < (int)m_points.size(); i = i + 2) {
        points.clear();
        points.push_back(m_points[i]);
        points.push_back(m_points[i + 1]);
        points.push_back(m_points[i + 2]);
        bbox = brush.getBoundFromPoints(points);
        brush.addArc(m_points[i], m_points[i + 1], m_points[i + 2], 1, 1);
        brush.eraseDrawing(ras, backupRas, bbox, m_selective, m_styleId,
                           m_mode);
      }
    }
    ToolUtils::updateSaveBox();
    TTool::getApplication()->getCurrentXsheet()->notifyXsheetChanged();
    notifyImageChanged();
  }

  int getSize() const override {
    return sizeof(*this) + TRasterUndo::getSize();
  }

  QString getToolName() override { return QString("Eraser Tool"); }
  int getHistoryType() override { return HistoryType::EraserTool; }
};

using SegmentAction = InkSegmentEdit::Action;

struct SegmentEraseOptions {
  TXshSimpleLevel *level;
  TFrameId frameId;
  int styleId;
  bool selective;
  bool saveboxOnly;
  int tapRadius = 0;
  SegmentAction action = SegmentAction::Delete;
};

struct SegmentEraseRecord {
  // Selection is in full raster coordinates, even when Savebox is active.
  // Replaying the resolved samples avoids retracing a different junction.
  std::vector<InkSegmentRun> runs;
  std::vector<TPixelCM32> before, after;
  TRect oldSavebox, newSavebox;
  SegmentAction action = SegmentAction::Delete;
  TToonzImage::InkMask oldMask, newMask;

  void write(const TToonzImageP &image, bool redo) const {
    if (action != SegmentAction::Delete) {
      image->setInkMask(redo ? newMask : oldMask);
      return;
    }
    TRasterCM32P raster = image->getRaster();
    std::lock_guard<TRaster> lock(*raster.getPointer());
    auto src = (redo ? after : before).begin();
    for (auto run : runs) {
      const int count = run.x1 - run.x0 + 1;
      if (run.y < raster->getLy() && run.x1 < raster->getLx())
        std::copy_n(src, count, raster->pixels(run.y) + run.x0);
      src += count;
    }
  }
};

struct SegmentFrameTarget {
  TFrameId frameId;
  TToonzImageP image;
};

class RasterSegmentEraseUndo final : public TRasterUndo {
  SegmentEraseRecord m_record;

public:
  RasterSegmentEraseUndo(SegmentEraseRecord record,
                         const SegmentEraseOptions &options)
      : TRasterUndo(nullptr, options.level, options.frameId, false, false, 0,
                    false)
      , m_record(std::move(record)) {}

  void undo() const override {
    TTool::Application *app = TTool::getApplication();
    TToonzImageP image      = getImage();
    if (!app || !image) return;
    m_record.write(image, false);
    image->setSavebox(m_record.oldSavebox);
    removeLevelAndFrameIfNeeded();
    if (m_level) m_level->setDirtyFlag(true);
    app->getCurrentXsheet()->notifyXsheetChanged();
    notifyImageChanged();
  }

  void redo() const override {
    TToonzImageP image = getImage();
    if (!image) return;
    m_record.write(image, true);
    image->setSavebox(m_record.newSavebox);
    if (m_level) m_level->setDirtyFlag(true);
    TTool::Application *app = TTool::getApplication();
    if (!app) return;
    app->getCurrentXsheet()->notifyXsheetChanged();
    notifyImageChanged();
  }

  int getSize() const override {
    return sizeof(*this) + TRasterUndo::getSize() +
           m_record.runs.capacity() * sizeof(InkSegmentRun) +
           (m_record.oldMask.capacity() + m_record.newMask.capacity()) *
               sizeof(TToonzImage::MaskedInk) +
           (m_record.before.capacity() + m_record.after.capacity()) *
               sizeof(TPixelCM32);
  }

  QString getToolName() override {
    switch (m_record.action) {
    case SegmentAction::Hidden:
      return QString("Eraser Tool (Hidden)");
    case SegmentAction::Invisible:
      return QString("Eraser Tool (Invisible)");
    case SegmentAction::Unhide:
      return QString("Eraser Tool (Unhide)");
    default:
      return QString("Eraser Tool (Segment)");
    }
  }
  int getHistoryType() override { return HistoryType::EraserTool; }
};

TPoint worldToRasterPoint(const TToonzImageP &image, const TPointD &position) {
  TDimension size = image->getSize();
  TPointD pixelOffset(size.lx % 2 ? 0.0 : 0.5,
                      size.ly % 2 ? 0.0 : 0.5);
  TPointD point = position - pixelOffset;
  return TPoint((int)std::floor(point.x + 0.5),
                (int)std::floor(point.y + 0.5)) +
         image->getRaster()->getCenter();
}

std::vector<InkSegmentRun> selectSegmentRuns(
    const TToonzImageP &image, const TStroke &stroke,
    const SegmentEraseOptions &options) {
  if (!image ||
      (options.action == SegmentAction::Unhide && !image->hasInkMask()))
    return {};
  TRasterCM32P raster = image->inkRaster();
  if (!raster) return {};
  TRect limit = raster->getBounds();
  if (options.saveboxOnly) {
    limit *= image->getSavebox();
    if (limit.isEmpty()) return {};
    raster = raster->extractT(limit);
  }

  const TPoint offset = limit.getP00();
  const double length = stroke.getLength();
  std::vector<TPoint> seeds;
  const bool tap = length < 0.5;
  // Sample more closely than the pixel grid, including the release point.
  const int steps = tap ? 0 : int(std::ceil(length * 2));
  for (int i = 0; i <= steps; ++i) {
    TPointD pos =
        tap ? stroke.getPoint(0) : stroke.getPointAtLength(length * i / steps);
    const TPoint p = worldToRasterPoint(image, pos) - offset;
    if (seeds.empty() || seeds.back() != p) seeds.push_back(p);
  }
  auto runs =
      selectInkSegments(raster, seeds, options.selective ? options.styleId : -1,
                        tap ? options.tapRadius : 0);
  for (auto &run : runs) {
    run.x0 += offset.x;
    run.x1 += offset.x;
    run.y += offset.y;
  }
  if (!image->hasInkMask()) return runs;
  return InkSegmentEdit::affected(runs, image->inkMask(), options.action);
}

bool applySegmentRuns(const TToonzImageP &image,
                      std::vector<InkSegmentRun> runs,
                      const SegmentEraseOptions &options) {
  if (!image || !options.level || runs.empty()) return false;
  SegmentEraseRecord record;
  record.oldSavebox = image->getSavebox();
  record.action     = options.action;
  if (record.action != SegmentAction::Delete) {
    record.oldMask = image->inkMask();
    record.newMask = InkSegmentEdit::replace(image->getRaster(), record.oldMask,
                                             runs, options.action);
    if (record.oldMask == record.newMask) return false;
  } else {
    record.runs         = std::move(runs);
    TRasterCM32P raster = image->getRaster();
    std::lock_guard<TRaster> lock(*raster.getPointer());
    for (auto run : record.runs) {
      const auto *row = raster->pixels(run.y);
      for (int x = run.x0; x <= run.x1; ++x) {
        record.before.push_back(row[x]);
        record.after.emplace_back(0, row[x].getPaint(),
                                  TPixelCM32::getMaxTone());
      }
    }
  }
  record.write(image, true);
  options.level->touchFrame(options.frameId);
  ToolUtils::updateSaveBox(options.level, options.frameId);
  record.newSavebox = image->getSavebox();
  TUndoManager::manager()->add(
      new RasterSegmentEraseUndo(std::move(record), options));
  return true;
}

bool eraseSegmentsAlongStroke(const TToonzImageP &image, const TStroke &stroke,
                              const SegmentEraseOptions &options) {
  return applySegmentRuns(image, selectSegmentRuns(image, stroke, options),
                          options);
}

int segmentTapRadius(double pixelSize) {
  return std::clamp(int(std::ceil(3 * pixelSize)), 1, 8);
}

void drawSegmentPreview(const TToonzImageP &image,
                        const std::vector<InkSegmentRun> &runs,
                        SegmentAction action) {
  if (!image || runs.empty()) return;
  // A row is one raster pixel thick, independent of zoom. Reuse the
  // placement used to turn gesture positions into raster coordinates.
  const TDimension size = image->getSize();
  const double ox       = -0.5 * size.lx;
  const double oy       = -0.5 * size.ly;
  glPushAttrib(GL_CURRENT_BIT | GL_ENABLE_BIT | GL_COLOR_BUFFER_BIT);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  switch (action) {
  case SegmentAction::Hidden:
    glColor4d(0.1, 0.9, 0.35, 0.85);
    break;
  case SegmentAction::Invisible:
    glColor4d(1., 0.55, 0.05, 0.85);
    break;
  case SegmentAction::Unhide:
    glColor4d(0.15, 0.6, 1., 0.9);
    break;
  default:
    glColor4d(1., 0.25, 0.1, 0.7);
    break;
  }
  glBegin(GL_QUADS);
  for (auto run : runs) {
    glVertex2d(ox + run.x0, oy + run.y);
    glVertex2d(ox + run.x1 + 1, oy + run.y);
    glVertex2d(ox + run.x1 + 1, oy + run.y + 1);
    glVertex2d(ox + run.x0, oy + run.y + 1);
  }
  glEnd();
  glPopAttrib();
}

TVectorImageP makeStrokeImage(const TStroke *stroke) {
  if (!stroke) return TVectorImageP();
  TVectorImageP image = new TVectorImage();
  image->addStroke(new TStroke(*stroke));
  return image;
}

InkSegmentEdit::Runs selectSegmentFrame(const TToonzImageP &image,
                                        double progress,
                                        const SegmentEraseOptions &options,
                                        const TVectorImageP &firstImage,
                                        const TVectorImageP &lastImage) {
  if (!image || !firstImage || !lastImage ||
      firstImage->getStrokeCount() != 1 || lastImage->getStrokeCount() != 1)
    return {};

  TVectorImageP tweenImage;
  TStroke *stroke = nullptr;
  if (progress == 0.0)
    stroke = firstImage->getStroke(0);
  else if (progress == 1.0)
    stroke = lastImage->getStroke(0);
  else {
    if (auto tap = tweenSegmentTap(*firstImage->getStroke(0),
                                   *lastImage->getStroke(0), progress))
      return selectSegmentRuns(image, *tap, options);
    tweenImage = TInbetween(firstImage, lastImage).tween(progress);
    if (tweenImage && tweenImage->getStrokeCount() == 1)
      stroke = tweenImage->getStroke(0);
  }
  return stroke ? selectSegmentRuns(image, *stroke, options)
                : InkSegmentEdit::Runs{};
}

ToonzRasterEraser::Target eraseTarget(const std::wstring& colorType) {
  if (colorType == LINES) return ToonzRasterEraser::Lines;
  if (colorType == AREAS) return ToonzRasterEraser::Areas;
  return ToonzRasterEraser::LinesAndAreas;
}

void eraseStroke(const TToonzImageP& ti, TStroke* stroke,
                 std::wstring eraseType, std::wstring colorType, bool invert,
                 bool selective, bool pencil, int styleId,
                 const TXshSimpleLevelP& level, const TFrameId& frameId) {
  TRasterCM32P ras = ti->getRaster();
  ToonzRasterEraser::Area erased;
  if (!ToonzRasterEraser::makeArea(ti, stroke, invert, pencil, erased)) return;

  TRect area            = erased.saved;
  TTileSetCM32 *tileSet = new TTileSetCM32(ras->getSize());
  tileSet->add(ras, area);
  TUndoManager::manager()->add(new RectRasterUndo(
      tileSet, convert(area), *stroke, selective ? styleId : -1, eraseType,
      colorType, level.getPointer(), selective, invert, pencil, frameId));
  ToonzRasterEraser::eraseArea(ti, erased, invert, eraseTarget(colorType),
                               selective, styleId);
}

//-----------------------------------------------------------------------------

void drawLine(const TPointD &point, const TPointD &centre, bool horizontal,
              bool isDecimal) {
  if (!isDecimal) {
    if (horizontal) {
      tglDrawSegment(TPointD(point.x - 1.5, point.y + 0.5) + centre,
                     TPointD(point.x - 0.5, point.y + 0.5) + centre);
      tglDrawSegment(TPointD(point.y - 0.5, -point.x + 1.5) + centre,
                     TPointD(point.y - 0.5, -point.x + 0.5) + centre);
      tglDrawSegment(TPointD(-point.x + 0.5, -point.y + 0.5) + centre,
                     TPointD(-point.x - 0.5, -point.y + 0.5) + centre);
      tglDrawSegment(TPointD(-point.y - 0.5, point.x - 0.5) + centre,
                     TPointD(-point.y - 0.5, point.x + 0.5) + centre);

      tglDrawSegment(TPointD(point.y - 0.5, point.x + 0.5) + centre,
                     TPointD(point.y - 0.5, point.x - 0.5) + centre);
      tglDrawSegment(TPointD(point.x - 0.5, -point.y + 0.5) + centre,
                     TPointD(point.x - 1.5, -point.y + 0.5) + centre);
      tglDrawSegment(TPointD(-point.y - 0.5, -point.x + 0.5) + centre,
                     TPointD(-point.y - 0.5, -point.x + 1.5) + centre);
      tglDrawSegment(TPointD(-point.x - 0.5, point.y + 0.5) + centre,
                     TPointD(-point.x + 0.5, point.y + 0.5) + centre);
    } else {
      tglDrawSegment(TPointD(point.x - 1.5, point.y + 1.5) + centre,
                     TPointD(point.x - 1.5, point.y + 0.5) + centre);
      tglDrawSegment(TPointD(point.x - 1.5, point.y + 0.5) + centre,
                     TPointD(point.x - 0.5, point.y + 0.5) + centre);
      tglDrawSegment(TPointD(point.y + 0.5, -point.x + 1.5) + centre,
                     TPointD(point.y - 0.5, -point.x + 1.5) + centre);
      tglDrawSegment(TPointD(point.y - 0.5, -point.x + 1.5) + centre,
                     TPointD(point.y - 0.5, -point.x + 0.5) + centre);
      tglDrawSegment(TPointD(-point.x + 0.5, -point.y - 0.5) + centre,
                     TPointD(-point.x + 0.5, -point.y + 0.5) + centre);
      tglDrawSegment(TPointD(-point.x + 0.5, -point.y + 0.5) + centre,
                     TPointD(-point.x - 0.5, -point.y + 0.5) + centre);
      tglDrawSegment(TPointD(-point.y - 1.5, point.x - 0.5) + centre,
                     TPointD(-point.y - 0.5, point.x - 0.5) + centre);
      tglDrawSegment(TPointD(-point.y - 0.5, point.x - 0.5) + centre,
                     TPointD(-point.y - 0.5, point.x + 0.5) + centre);

      tglDrawSegment(TPointD(point.y + 0.5, point.x - 0.5) + centre,
                     TPointD(point.y - 0.5, point.x - 0.5) + centre);
      tglDrawSegment(TPointD(point.y - 0.5, point.x - 0.5) + centre,
                     TPointD(point.y - 0.5, point.x + 0.5) + centre);
      tglDrawSegment(TPointD(point.x - 1.5, -point.y - 0.5) + centre,
                     TPointD(point.x - 1.5, -point.y + 0.5) + centre);
      tglDrawSegment(TPointD(point.x - 1.5, -point.y + 0.5) + centre,
                     TPointD(point.x - 0.5, -point.y + 0.5) + centre);
      tglDrawSegment(TPointD(-point.y - 1.5, -point.x + 1.5) + centre,
                     TPointD(-point.y - 0.5, -point.x + 1.5) + centre);
      tglDrawSegment(TPointD(-point.y - 0.5, -point.x + 1.5) + centre,
                     TPointD(-point.y - 0.5, -point.x + 0.5) + centre);
      tglDrawSegment(TPointD(-point.x + 0.5, point.y + 1.5) + centre,
                     TPointD(-point.x + 0.5, point.y + 0.5) + centre);
      tglDrawSegment(TPointD(-point.x + 0.5, point.y + 0.5) + centre,
                     TPointD(-point.x - 0.5, point.y + 0.5) + centre);
    }
  } else {
    if (horizontal) {
      tglDrawSegment(TPointD(point.x - 0.5, point.y + 0.5) + centre,
                     TPointD(point.x + 0.5, point.y + 0.5) + centre);
      tglDrawSegment(TPointD(point.y + 0.5, point.x - 0.5) + centre,
                     TPointD(point.y + 0.5, point.x + 0.5) + centre);
      tglDrawSegment(TPointD(point.y + 0.5, -point.x + 0.5) + centre,
                     TPointD(point.y + 0.5, -point.x - 0.5) + centre);
      tglDrawSegment(TPointD(point.x + 0.5, -point.y - 0.5) + centre,
                     TPointD(point.x - 0.5, -point.y - 0.5) + centre);
      tglDrawSegment(TPointD(-point.x - 0.5, -point.y - 0.5) + centre,
                     TPointD(-point.x + 0.5, -point.y - 0.5) + centre);
      tglDrawSegment(TPointD(-point.y - 0.5, -point.x + 0.5) + centre,
                     TPointD(-point.y - 0.5, -point.x - 0.5) + centre);
      tglDrawSegment(TPointD(-point.y - 0.5, point.x - 0.5) + centre,
                     TPointD(-point.y - 0.5, point.x + 0.5) + centre);
      tglDrawSegment(TPointD(-point.x + 0.5, point.y + 0.5) + centre,
                     TPointD(-point.x - 0.5, point.y + 0.5) + centre);
    } else {
      tglDrawSegment(TPointD(point.x - 0.5, point.y + 1.5) + centre,
                     TPointD(point.x - 0.5, point.y + 0.5) + centre);
      tglDrawSegment(TPointD(point.x - 0.5, point.y + 0.5) + centre,
                     TPointD(point.x + 0.5, point.y + 0.5) + centre);
      tglDrawSegment(TPointD(point.y + 1.5, point.x - 0.5) + centre,
                     TPointD(point.y + 0.5, point.x - 0.5) + centre);
      tglDrawSegment(TPointD(point.y + 0.5, point.x - 0.5) + centre,
                     TPointD(point.y + 0.5, point.x + 0.5) + centre);
      tglDrawSegment(TPointD(point.y + 1.5, -point.x + 0.5) + centre,
                     TPointD(point.y + 0.5, -point.x + 0.5) + centre);
      tglDrawSegment(TPointD(point.y + 0.5, -point.x + 0.5) + centre,
                     TPointD(point.y + 0.5, -point.x - 0.5) + centre);
      tglDrawSegment(TPointD(point.x - 0.5, -point.y - 1.5) + centre,
                     TPointD(point.x - 0.5, -point.y - 0.5) + centre);
      tglDrawSegment(TPointD(point.x - 0.5, -point.y - 0.5) + centre,
                     TPointD(point.x + 0.5, -point.y - 0.5) + centre);

      tglDrawSegment(TPointD(-point.x + 0.5, -point.y - 1.5) + centre,
                     TPointD(-point.x + 0.5, -point.y - 0.5) + centre);
      tglDrawSegment(TPointD(-point.x + 0.5, -point.y - 0.5) + centre,
                     TPointD(-point.x - 0.5, -point.y - 0.5) + centre);
      tglDrawSegment(TPointD(-point.y - 1.5, -point.x + 0.5) + centre,
                     TPointD(-point.y - 0.5, -point.x + 0.5) + centre);
      tglDrawSegment(TPointD(-point.y - 0.5, -point.x + 0.5) + centre,
                     TPointD(-point.y - 0.5, -point.x - 0.5) + centre);
      tglDrawSegment(TPointD(-point.y - 1.5, point.x - 0.5) + centre,
                     TPointD(-point.y - 0.5, point.x - 0.5) + centre);
      tglDrawSegment(TPointD(-point.y - 0.5, point.x - 0.5) + centre,
                     TPointD(-point.y - 0.5, point.x + 0.5) + centre);
      tglDrawSegment(TPointD(-point.x + 0.5, point.y + 1.5) + centre,
                     TPointD(-point.x + 0.5, point.y + 0.5) + centre);
      tglDrawSegment(TPointD(-point.x + 0.5, point.y + 0.5) + centre,
                     TPointD(-point.x - 0.5, point.y + 0.5) + centre);
    }
  }
}

//-------------------------------------------------------------------------------------------------------

void drawEmptyCircle(int thick, const TPointD &mousePos, bool isPencil,
                     bool isLxEven, bool isLyEven) {
  TPointD pos = mousePos;
  if (isLxEven) pos.x += 0.5;
  if (isLyEven) pos.y += 0.5;
  if (!isPencil)
    tglDrawCircle(pos, (thick) * 0.5);
  else {
    int x = 0, y = tround((thick * 0.5) - 0.5);
    int d           = 3 - 2 * (int)(thick * 0.5);
    bool horizontal = true, isDecimal = thick % 2 != 0;
    drawLine(TPointD(x, y), pos, horizontal, isDecimal);
    while (y > x) {
      if (d < 0) {
        d          = d + 4 * x + 6;
        horizontal = true;
      } else {
        d          = d + 4 * (x - y) + 10;
        horizontal = false;
        y--;
      }
      x++;
      drawLine(TPointD(x, y), pos, horizontal, isDecimal);
    }
  }
}

//==================================================================================================
//
//  InkPaintTool class declaration
//
//------------------------------------------------------------------------

class EraserTool final : public TTool {
  Q_DECLARE_TR_FUNCTIONS(EraserTool)

public:
  EraserTool(std::string name);
  ~EraserTool() {
    QObject::disconnect(m_saveboxPreferenceConnection);
    if (m_firstStroke) delete m_firstStroke;
  }

  ToolType getToolType() const override { return TTool::LevelWriteTool; }

  void updateTranslation() override;

  void draw() override;

  void update(const TToonzImageP &ti, const TPointD &pos);
  void saveUndo();
  void update(const TToonzImageP &ti, TRectD selArea,
              const TXshSimpleLevelP &level, bool multi = false,
              const TFrameId &frameId = -1);

  void leftButtonDown(const TPointD &pos, const TMouseEvent &e) override;
  void leftButtonDrag(const TPointD &pos, const TMouseEvent &e) override;
  void leftButtonUp(const TPointD &pos, const TMouseEvent &) override;
  void leftButtonDoubleClick(const TPointD &pos, const TMouseEvent &e) override;

  void multiAreaEraser(const TXshSimpleLevelP &sl, TFrameId &firstFid,
                       TFrameId &lastFid, TStroke *firstStroke,
                       TStroke *lastStroke);
  void doMultiEraser(const TImageP &img, double t, const TXshSimpleLevelP &sl,
                     const TFrameId &fid, const TVectorImageP &firstImage,
                     const TVectorImageP &lastImage);

  void mouseMove(const TPointD &pos, const TMouseEvent &e) override;
  void onEnter() override;
  void onLeave() override;
  void onActivate() override;
  bool onPropertyChanged(std::string propertyName) override;
  void onImageChanged() override;

  void multiUpdate(const TXshSimpleLevelP &level, TFrameId firstFrameId,
                   TFrameId lastFrameId, TRectD firstRect, TRectD lastRect);

  TPropertyGroup *getProperties(int targetType) override { return &m_prop; }

  int getCursorId() const override;
  void resetMulti();

  /*-- If the tool is switched while dragging, finish the operation --*/
  void onDeactivate() override;
  /*-- Returns True when Brush, PaintBrush, or EraserTool is in PencilMode --*/
  bool isPencilModeActive() override;
  TPointD getCenteredCursorPos(const TPointD &originalCursorPos);
  TPointD fixMousePos(TPointD pos, bool precise = false);

private:
  /*-- Finalization process --*/
  void storeUndoAndRefresh();
  void multiAreaSegmentEraserByRows(const TXshSimpleLevelP &sl, int firstRow,
                                    int lastRow, TStroke *firstStroke,
                                    TStroke *lastStroke);
  void eraseSegmentFrameRange(
      const TXshSimpleLevelP &sl,
      const std::vector<SegmentFrameTarget> &targets, bool backward,
      const TVectorImageP &firstImage, const TVectorImageP &lastImage);

  enum Type { NONE = 0, BRUSH, INKCHANGE, ERASER };

private:
  TPropertyGroup m_prop;

  TEnumProperty m_eraseMode{"EraseMode:"};
  TBoolProperty m_unhide{"Unhide", false};
  SegmentAction segmentAction() const {
    if (m_eraseMode.getValue() == L"Delete") return SegmentAction::Delete;
    if (m_unhide.getValue()) return SegmentAction::Unhide;
    return m_eraseMode.getValue() == L"Hidden" ? SegmentAction::Hidden
                                               : SegmentAction::Invisible;
  }
  TEnumProperty m_eraseType;
  TIntProperty m_toolSize;
  TDoubleProperty m_hardness;
  TBoolProperty m_invertOption;
  TBoolProperty m_currentStyle;
  TEnumProperty m_multi;
  TBoolProperty m_pencil;
  TEnumProperty m_colorType;
  TBoolProperty m_eraseOnlySavebox;

  Type m_type;

  TXshSimpleLevelP m_level;
  std::pair<int, int> m_currCell;

  TFrameId m_firstFrameId, m_veryFirstFrameId;
  int m_firstSceneRow;

  StrokeGenerator m_track;
  TStroke *segmentGuide(const TPointD &end);

  TStroke *m_firstStroke;

  // The Normal mode erase in progress: engine and saved tiles.
  ToonzRasterEraser::Gesture m_gesture;
  ToonzRasterEraser::Settings eraseSettings() const;

  TRectD m_selectingRect, m_firstRect;

  TPointD m_mousePos, m_brushPos, m_firstPos;

  std::vector<TPointD> m_polyline;

  // Blurred eraser management
  QRadialGradient m_brushPad;

  double m_pointSize, m_distance2, m_cleanerSize, m_thick;

  bool m_isXsheetCell, m_active, m_enabled, m_selecting, m_firstFrameSelected,
      m_firstTime;

  /*--- Store the FrameId when erasing starts, and use it for Undo registration
        in case the frame has moved during mouse release ---*/
  TFrameId m_workingFrameId;
  /*--- If mouse button Down → property change → mouse button Up occurs,
        do not process since the Down to Up sequence wasn't straight ---*/
  bool m_isLeftButtonPressed;
  QMetaObject::Connection m_saveboxPreferenceConnection;
};

EraserTool inkPaintEraserTool(T_Eraser);
EraserTool inkPaintHideLineTool(T_HideLine);

//==================================================================================================
//
//  InkPaintTool implementation
//
//------------------------------------------------------------------------

EraserTool::EraserTool(std::string name)
    : TTool(name)
    , m_toolSize("Size:", 1, 1000, 10, false)  // W_ToolOptions_EraserToolSize
    , m_hardness("Hardness:", 0, 100, 100)
    , m_eraseType("Type:")                // W_ToolOptions_Erasetype
    , m_colorType("Mode:")                // W_ToolOptions_InkOrPaint
    , m_currentStyle("Selective", false)  // W_ToolOptions_Selective
    , m_invertOption("Invert", false)     // W_ToolOptions_Invert
    , m_multi("Frame Range:")             // W_ToolOptions_FrameRange
    , m_pencil("Pencil Mode", false)
    , m_eraseOnlySavebox("Savebox", false)
    , m_currCell(-1, -1)
    , m_firstSceneRow(-1)
    , m_firstStroke(nullptr)
    , m_pointSize(-1)
    , m_thick(0.5)
    , m_firstFrameSelected(false)
    , m_selecting(false)
    , m_active(false)
    , m_enabled(false)
    , m_isXsheetCell(false)
    , m_firstTime(true)
    , m_workingFrameId(TFrameId())
    , m_isLeftButtonPressed(false) {
  bind(TTool::ToonzImage);

  m_eraseMode.addValue(L"Delete");
  m_eraseMode.addValue(L"Hidden");
  m_eraseMode.addValue(L"Invisible");
  m_eraseMode.setId("EraseMode");
  m_unhide.setId("Unhide");
  m_prop.bind(m_eraseMode);
  m_prop.bind(m_unhide);

  m_toolSize.setNonLinearSlider();

  m_prop.bind(m_toolSize);
  m_prop.bind(m_hardness);
  m_prop.bind(m_eraseType);
  m_eraseType.addValue(NORMALERASE);
  m_eraseType.addValue(RECTERASE);
  m_eraseType.addValue(FREEHANDERASE);
  m_eraseType.addValue(POLYLINEERASE);
  m_eraseType.addValue(SEGMENTERASE);

  m_colorType.addValue(LINES);
  m_colorType.addValue(AREAS);
  m_colorType.addValue(ALL);
  m_prop.bind(m_colorType);

  m_prop.bind(m_currentStyle);
  m_prop.bind(m_invertOption);
  m_prop.bind(m_multi);
  m_multi.addValue(L"Off");
  m_multi.addValue(LINEAR_INTERPOLATION);
  m_multi.addValue(EASE_IN_INTERPOLATION);
  m_multi.addValue(EASE_OUT_INTERPOLATION);
  m_multi.addValue(EASE_IN_OUT_INTERPOLATION);
  m_prop.bind(m_pencil);
  m_prop.bind(m_eraseOnlySavebox);

  m_currentStyle.setId("Selective");
  m_invertOption.setId("Invert");
  m_multi.setId("FrameRange");
  m_pencil.setId("PencilMode");
  m_colorType.setId("Mode");
  m_eraseType.setId("Type");
  m_eraseOnlySavebox.setId("EraseOnlySavebox");
}

//------------------------------------------------------------------------

void EraserTool::updateTranslation() {
  m_toolSize.setQStringName(tr("Size:"));
  m_hardness.setQStringName(tr("Hardness:"));

  m_eraseType.setQStringName(tr("Type:"));
  m_eraseType.setItemUIName(NORMALERASE, tr("Normal"));
  m_eraseType.setItemUIName(RECTERASE, tr("Rectangular"));
  m_eraseType.setItemUIName(FREEHANDERASE, tr("Freehand"));
  m_eraseType.setItemUIName(POLYLINEERASE, tr("Polyline"));
  m_eraseType.setItemUIName(SEGMENTERASE, tr("Segment"));

  m_eraseMode.setQStringName(tr("Mode:"));
  m_eraseMode.setItemUIName(
      L"Delete", getName() == T_HideLine ? tr("Delete (destructive)") : tr("Delete"));
  m_eraseMode.setItemUIName(L"Hidden", tr("Hidden"));
  m_eraseMode.setItemUIName(L"Invisible", tr("Invisible"));
  m_eraseMode.setItemToolTip(
      L"Delete", tr("Remove ink. Use Undo to recover it. Unhide cannot restore deleted ink."));
  m_eraseMode.setItemToolTip(L"Hidden", tr("Fill-through"));
  m_eraseMode.setItemToolTip(L"Invisible", tr("Fill-block"));
  m_unhide.setQStringName(tr("Unhide"));
  m_colorType.setQStringName(tr("Target:"));
  m_colorType.setItemUIName(LINES, tr("Lines"));
  m_colorType.setItemUIName(AREAS, tr("Areas"));
  m_colorType.setItemUIName(ALL, tr("Lines & Areas"));

  m_currentStyle.setQStringName(tr("Selective"));
  m_invertOption.setQStringName(tr("Invert"));
  m_multi.setQStringName(tr("Frame Range:"));
  m_multi.setItemUIName(L"Off", tr("Off"));
  m_multi.setItemUIName(LINEAR_INTERPOLATION, tr("Linear"));
  m_multi.setItemUIName(EASE_IN_INTERPOLATION, tr("Ease In"));
  m_multi.setItemUIName(EASE_OUT_INTERPOLATION, tr("Ease Out"));
  m_multi.setItemUIName(EASE_IN_OUT_INTERPOLATION, tr("Ease In/Out"));
  m_pencil.setQStringName(tr("Pencil Mode"));
  m_eraseOnlySavebox.setQStringName(tr("Savebox"));
}

//-------------------------------------------------------------------------------------------------------

TPointD EraserTool::getCenteredCursorPos(const TPointD &originalCursorPos) {
  TXshLevelHandle *levelHandle = m_application->getCurrentLevel();
  TXshSimpleLevel *level = levelHandle ? levelHandle->getSimpleLevel() : 0;
  TDimension resolution =
      level ? level->getProperties()->getImageRes() : TDimension(0, 0);

  bool xEven = (resolution.lx % 2 == 0);
  bool yEven = (resolution.ly % 2 == 0);

  TPointD centeredCursorPos = originalCursorPos;

  if (xEven) centeredCursorPos.x -= 0.5;
  if (yEven) centeredCursorPos.y -= 0.5;

  return centeredCursorPos;
}

//-----------------------------------------------------------------------------

ToonzRasterEraser::Settings EraserTool::eraseSettings() const {
  ToonzRasterEraser::Settings settings;
  settings.size      = m_toolSize.getValue();
  settings.hardness  = m_hardness.getValue();
  settings.pencil    = m_pencil.getValue();
  settings.target    = eraseTarget(m_colorType.getValue());
  settings.selective = m_currentStyle.getValue();
  settings.styleId   = TTool::getApplication()->getCurrentLevelStyleIndex();
  settings.brushPad  = m_brushPad;
  return settings;
}

//-----------------------------------------------------------------------------

TPointD EraserTool::fixMousePos(TPointD pos, bool precise) {
  TPointD fixedPos = getCenteredCursorPos(pos);
  if (precise) {
    TPointD pp(tround(fixedPos.x), tround(fixedPos.y));
    fixedPos = pp;
  }
  return fixedPos;
}

//------------------------------------------------------------------------

TStroke *EraserTool::segmentGuide(const TPointD &end) {
  if (m_track.isEmpty()) return nullptr;
  StrokeGenerator guide = m_track;
  guide.add(TThickPoint(end, m_thick), 0);
  guide.filterPoints();
  return guide.makeStroke((30.0 / 11) * getPixelSize());
}

//------------------------------------------------------------------------

void EraserTool::draw() {
  if (m_eraseType.getValue() == SEGMENTERASE &&
      Preferences::instance()->getFillOnlySavebox()) {
    TToonzImageP image = (TToonzImageP)getImage(false);
    if (image && !image->getBBox().isEmpty()) {
      TRectD bbox = ToonzImageUtils::convertRasterToWorld(
          convert(image->getBBox()), image);
      drawRect(bbox * image->getSubsampling(), TPixel32(210, 210, 210), 0xF0F0,
               true);
    }
  }

  /*-- Prevent red dot from being drawn during MouseLeave --*/
  if (m_pointSize == -1 && m_cleanerSize == 0) return;

  double pixelSize2 = getPixelSize() * getPixelSize();
  m_thick           = sqrt(pixelSize2) / 2.0;

  TImageP img = getImage(false);
  if (!img) return;

  if (m_active && getViewer() && segmentAction() != SegmentAction::Delete) {
    const bool hidden = segmentAction() == SegmentAction::Hidden;
    const bool reveal = segmentAction() == SegmentAction::Unhide;
    const QString label =
        reveal ? tr("Unhide") : (hidden ? tr("Hidden") : tr("Invisible"));
    const auto color =
        reveal ? TPixel32(120, 200, 255)
               : (hidden ? TPixel32(90, 230, 150) : TPixel32(255, 182, 90));
    drawBalloon(m_mousePos, label.toStdString(), color, TPoint(24, -25),
                getPixelSize());
  }
  if (m_eraseType.getValue() == RECTERASE) {
    TPixel color = TPixel32::Red;
    if (m_multi.getIndex() && m_firstFrameSelected)
      drawRect(m_firstRect, color, 0x3F33, true);

    if (m_selecting || (m_multi.getIndex() && !m_firstFrameSelected))
      drawRect(m_selectingRect, color, 0xFFFF, true);
  }
  if (m_eraseType.getValue() == NORMALERASE) {
    // If toggled off, don't draw brush outline
    if (!Preferences::instance()->isCursorOutlineEnabled()) return;

    TToonzImageP image(img);
    TRasterP ras = image->getRaster();
    int lx       = ras->getLx();
    int ly       = ras->getLy();

    /*-- Change brush tip drawing color when InkCheck, PaintCheck, or Ink#1Check
     * is ON --*/
    if ((ToonzCheck::instance()->getChecks() & ToonzCheck::eInk) ||
        (ToonzCheck::instance()->getChecks() & ToonzCheck::ePaint) ||
        (ToonzCheck::instance()->getChecks() & ToonzCheck::eInk1))
      glColor3d(0.5, 0.8, 0.8);
    else
      glColor3d(1.0, 0.0, 0.0);
    drawEmptyCircle(tround(m_cleanerSize), m_brushPos,
                    (m_pencil.getValue() || m_colorType.getValue() == AREAS),
                    lx % 2 == 0, ly % 2 == 0);
  }
  if ((m_eraseType.getValue() == FREEHANDERASE ||
       m_eraseType.getValue() == POLYLINEERASE ||
       m_eraseType.getValue() == SEGMENTERASE) &&
      m_multi.getIndex()) {
    TPixel color = TPixel32::Red;
    tglColor(color);
    if (m_firstStroke) drawStrokeCenterline(*m_firstStroke, 1);
  }
  if (m_eraseType.getValue() == POLYLINEERASE && !m_polyline.empty()) {
    TPixel color = TPixel32::Red;
    tglColor(color);
    tglDrawCircle(m_polyline[0], 2);
    glBegin(GL_LINE_STRIP);
    for (UINT i = 0; i < m_polyline.size(); i++) tglVertex(m_polyline[i]);
    tglVertex(m_mousePos);
    glEnd();
  } else if ((m_eraseType.getValue() == FREEHANDERASE ||
              m_eraseType.getValue() == SEGMENTERASE) &&
             !m_track.isEmpty()) {
    TPixel color = ToonzCheck::instance()->getChecks() & ToonzCheck::eBlackBg
                       ? TPixel32::White
                       : TPixel32::Black;
    if (m_eraseType.getValue() == SEGMENTERASE && m_active) {
      std::unique_ptr<TStroke> stroke(segmentGuide(m_mousePos));
      if (stroke) {
        TToonzImageP ti(img);
        SegmentEraseOptions options{
            m_level.getPointer(),
            getFrameId(),
            TTool::getApplication()->getCurrentLevelStyleIndex(),
            m_currentStyle.getValue(),
            Preferences::instance()->getFillOnlySavebox(),
            segmentTapRadius(getPixelSize()),
            segmentAction()};
        drawSegmentPreview(ti, selectSegmentRuns(ti, *stroke, options),
                           options.action);
      }
    }
    tglColor(color);
    glPushMatrix();
    m_track.drawAllFragments();
    glPopMatrix();
  }
}

//----------------------------------------------------------------------

int EraserTool::getCursorId() const {
  if (segmentAction() != SegmentAction::Delete)
    return ToolCursor::HideLineCursor;
  int ret;
  if (m_eraseType.getValue() == NORMALERASE)
    ret = ToolCursor::NormalEraserCursor;
  else {
    ret = ToolCursor::RectEraserCursor;

    if (m_eraseType.getValue() == FREEHANDERASE)
      ret = ret | ToolCursor::Ex_FreeHand;
    else if (m_eraseType.getValue() == POLYLINEERASE)
      ret = ret | ToolCursor::Ex_PolyLine;
    else if (m_eraseType.getValue() == RECTERASE)
      ret = ret | ToolCursor::Ex_Rectangle;
  }

  if (m_eraseType.getValue() != SEGMENTERASE) {
    if (m_colorType.getValue() == LINES)
      ret = ret | ToolCursor::Ex_Line;
    else if (m_colorType.getValue() == AREAS)
      ret = ret | ToolCursor::Ex_Area;
  }

  if (ToonzCheck::instance()->getChecks() & ToonzCheck::eBlackBg)
    ret = ret | ToolCursor::Ex_Negate;
  return ret;
}

//----------------------------------------------------------------------

void EraserTool::resetMulti() {
  m_isXsheetCell       = false;
  m_firstFrameSelected = false;
  m_firstRect.empty();
  m_selectingRect.empty();
  TTool::Application *app = TTool::getApplication();
  m_level                 = app->getCurrentLevel()->getLevel()
                                ? app->getCurrentLevel()->getSimpleLevel()
                                : 0;
  m_firstFrameId  = m_veryFirstFrameId = getFrameId();
  m_firstSceneRow = getFrame();
  if (m_firstStroke) {
    delete m_firstStroke;
    m_firstStroke = nullptr;
  }
}

//----------------------------------------------------------------------

void EraserTool::multiUpdate(const TXshSimpleLevelP &level, TFrameId firstFid,
                             TFrameId lastFid, TRectD firstRect,
                             TRectD lastRect) {
  bool backward = false;
  if (firstFid > lastFid) {
    std::swap(firstFid, lastFid);
    backward = true;
  }
  assert(firstFid <= lastFid);
  std::vector<TFrameId> allFids;
  level->getFids(allFids);

  /*-- Get FIds corresponding to the frame range --*/
  std::vector<TFrameId>::iterator i0 = allFids.begin();
  while (i0 != allFids.end() && *i0 < firstFid) i0++;
  if (i0 == allFids.end()) return;
  std::vector<TFrameId>::iterator i1 = i0;
  while (i1 != allFids.end() && *i1 <= lastFid) i1++;
  assert(i0 < i1);
  std::vector<TFrameId> fids(i0, i1);
  int m = fids.size();
  assert(m > 0);

  std::wstring levelName = level->getName();
  enum TInbetween::TweenAlgorithm algorithm = TInbetween::LinearInterpolation;
  if (m_multi.getValue() == EASE_IN_INTERPOLATION)
    algorithm = TInbetween::EaseInInterpolation;
  else if (m_multi.getValue() == EASE_OUT_INTERPOLATION)
    algorithm = TInbetween::EaseOutInterpolation;
  else if (m_multi.getValue() == EASE_IN_OUT_INTERPOLATION)
    algorithm = TInbetween::EaseInOutInterpolation;


  /*-- For each frame in the FrameRange --*/
  TUndoManager::manager()->beginBlock();
  for (int i = 0; i < m; ++i) {
    TFrameId fid = fids[i];
    assert(firstFid <= fid && fid <= lastFid);
    TToonzImageP ti = level->getFrame(fid, true);
    if (!ti) continue;
    /*-- Get interpolation coefficient --*/
    double t = m > 1 ? (double)i / (double)(m - 1) : 0.5;
    t        = TInbetween::interpolation(t, algorithm);
    /*-- When invert is ON, divide the outer area into 4 Rects and update --*/
    if (m_invertOption.getValue()) {
      TRect rect =
          convert(interpolateRect(firstRect, lastRect, backward ? 1 - t : t));
      TRectD rect01 = TRectD(TPointD(-100000., -100000.),
                             TPointD((double)rect.x0, 100000.));
      update(ti, rect01, level, true, fid);
      TRectD rect02 =
          TRectD(convert(rect.getP01()), TPointD((double)rect.x1, 100000.));
      update(ti, rect02, level, true, fid);
      TRectD rect03 =
          TRectD(TPointD((double)rect.x0, -100000.), convert(rect.getP10()));
      update(ti, rect03, level, true, fid);
      TRectD rect04 =
          TRectD(TPointD((double)rect.x1, -100000.), TPointD(100000., 100000.));
      update(ti, rect04, level, true, fid);
    } else
      update(ti, interpolateRect(firstRect, lastRect, backward ? 1 - t : t),
             level, true, fid);

    TRect savebox;
    TRop::computeBBox(ti->getRaster(), savebox);
    ti->setSavebox(savebox);

    level->getProperties()->setDirtyFlag(true);
    notifyImageChanged(fid);
  }
  TUndoManager::manager()->endBlock();
}

//----------------------------------------------------------------------

void EraserTool::update(const TToonzImageP &ti, TRectD selArea,
                        const TXshSimpleLevelP &level, bool multi,
                        const TFrameId &frameId) {
  if (m_selectingRect.x0 > m_selectingRect.x1) {
    selArea.x1 = m_selectingRect.x0;
    selArea.x0 = m_selectingRect.x1;
  }
  if (m_selectingRect.y0 > m_selectingRect.y1) {
    selArea.y1 = m_selectingRect.y0;
    selArea.y0 = m_selectingRect.y1;
  }
  if (selArea.getLx() < 1 || selArea.getLy() < 1) return;
  bool selective = m_currentStyle.getValue();
  int styleId    = TTool::getApplication()->getCurrentLevelStyleIndex();

  TRasterCM32P raster   = ti->getRaster();
  TTileSetCM32 *tileSet = new TTileSetCM32(raster->getSize());
  tileSet->add(raster, ToonzImageUtils::convertWorldToRaster(selArea, ti));
  TUndo *undo;

  std::wstring inkPaint = m_colorType.getValue();
  undo                  = new RectRasterUndo(
      tileSet, selArea, TStroke(), selective ? styleId : -1,
      m_eraseType.getValue(), inkPaint, level.getPointer(), selective,
      m_invertOption.getValue(), m_pencil.getValue(), frameId);

  ToonzImageUtils::eraseRect(ti, selArea, selective ? styleId : -1,
                             inkPaint == LINES || inkPaint == ALL,
                             inkPaint == AREAS || inkPaint == ALL);

  TUndoManager::manager()->add(undo);
}

//----------------------------------------------------------------------

void EraserTool::leftButtonDown(const TPointD &pos, const TMouseEvent &e) {
  if (segmentAction() != SegmentAction::Delete &&
      m_eraseType.getValue() != SEGMENTERASE)
    return;
  m_selecting = true;
  TImageP image(getImage(true));

  TRectD invalidateRect;
  if (TToonzImageP ti = image) {
    if (m_eraseType.getValue() == RECTERASE) {
      if (m_multi.getIndex() && m_firstRect.isEmpty()) {
        invalidateRect = m_selectingRect;
        m_selectingRect.empty();
        invalidate(invalidateRect.enlarge(2));
      }
      m_selectingRect.x0 = pos.x;
      m_selectingRect.y0 = pos.y;
      m_selectingRect.x1 = pos.x + 1;
      m_selectingRect.y1 = pos.y + 1;
      invalidateRect     = m_selectingRect.enlarge(2);
    }
    if (m_eraseType.getValue() == NORMALERASE) {
      TRasterCM32P raster = ti->getRaster();
      TPointD fixedPos    = fixMousePos(pos);
      TPointD halfThick(m_toolSize.getValue() * 0.5,
                        m_toolSize.getValue() * 0.5);
      invalidateRect = TRectD(fixedPos - halfThick, fixedPos + halfThick);
      m_gesture.start(raster, fixedPos, eraseSettings());
      /*--- Store the current Fid ---*/
      m_workingFrameId = getFrameId();
    }
    if (m_eraseType.getValue() == FREEHANDERASE ||
        m_eraseType.getValue() == POLYLINEERASE ||
        m_eraseType.getValue() == SEGMENTERASE) {
      int col   = getColumnIndex();
      m_enabled = col >= 0;

      if (!m_enabled) return;

      if (m_multi.getIndex() && m_firstStroke && !m_firstFrameSelected) {
        invalidateRect = m_firstStroke->getBBox();
        delete m_firstStroke;
        m_firstStroke = nullptr;
        invalidate(invalidateRect.enlarge(2));
      }

      m_active = true;
      m_track.clear();
      m_track.setLoop(false);
      m_mousePos        = pos;
      m_firstPos        = pos;
      double pixelSize2 = getPixelSize() * getPixelSize();
      m_track.add(TThickPoint(pos, m_thick), pixelSize2);

      if (m_eraseType.getValue() == POLYLINEERASE) {
        if (m_polyline.empty() || m_polyline.back() != pos)
          m_polyline.push_back(pos);
      }

      int maxThick = 2 * m_thick;
      TPointD halfThick(maxThick * 0.5, maxThick * 0.5);
      invalidateRect = TRectD(pos - halfThick, pos + halfThick);
    }
  }
  if (m_eraseType.getValue() == SEGMENTERASE)
    invalidate();
  else
    invalidate(invalidateRect.enlarge(2));
  m_isLeftButtonPressed = true;
}

//----------------------------------------------------------------------

void EraserTool::leftButtonDrag(const TPointD &pos, const TMouseEvent &e) {
  /*-- Return if LeftButtonDown wasn't entered first --*/
  if (!m_isLeftButtonPressed) return;

  double pixelSize2 = getPixelSize() * getPixelSize();

  m_mousePos = pos;
  m_brushPos = fixMousePos(pos);
  if (!m_selecting) return;

  TImageP image(getImage(true));

  if (TToonzImageP ti = image) {
    TRectD invalidateRect;
    TPointD rasCenter = ti->getRaster()->getCenterD();
    if (m_eraseType.getValue() == RECTERASE) {
      TRectD oldRect = m_selectingRect;
      if (oldRect.x0 > oldRect.x1) std::swap(oldRect.x1, oldRect.x0);
      if (oldRect.y0 > oldRect.y1) std::swap(oldRect.y1, oldRect.y0);
      m_selectingRect.x1 = pos.x;
      m_selectingRect.y1 = pos.y;
      invalidateRect     = m_selectingRect;
      if (invalidateRect.x0 > invalidateRect.x1)
        std::swap(invalidateRect.x1, invalidateRect.x0);
      if (invalidateRect.y0 > invalidateRect.y1)
        std::swap(invalidateRect.y1, invalidateRect.y0);
      invalidateRect += oldRect;
      invalidate(invalidateRect.enlarge(2));
    }
    if (m_eraseType.getValue() == NORMALERASE) {
      TPointD fixedPos = fixMousePos(pos);
      if (!m_gesture.drag(ti->getRaster(), fixedPos, invalidateRect)) return;
      invalidate(invalidateRect.enlarge(2) - rasCenter);
    }
    if (m_eraseType.getValue() == FREEHANDERASE ||
        m_eraseType.getValue() == SEGMENTERASE) {
      if (!m_enabled || !m_active) return;
      m_track.add(TThickPoint(pos, m_thick), pixelSize2);
      if (m_eraseType.getValue() == SEGMENTERASE)
        invalidate();
      else
        invalidate(m_track.getModifiedRegion());
    }
  }
}

//----------------------------------------------------------------------

void EraserTool::onImageChanged() {
  // Release looks up the current drawing. Never carry an unfinished
  // sweep across a frame or level change. Keep completed range guides.
  if (m_isLeftButtonPressed && m_eraseType.getValue() == SEGMENTERASE) {
    m_isLeftButtonPressed = m_active = m_selecting = false;
    m_track.clear();
    invalidate();
  }
  if (!m_multi.getIndex()) return;
  TTool::Application *app = TTool::getApplication();
  TXshSimpleLevel *xshl   = 0;
  if (app->getCurrentLevel()->getLevel())
    xshl = app->getCurrentLevel()->getSimpleLevel();

  bool editingScene = app->getCurrentFrame()->isEditingScene();
  bool editingModeChanged =
      m_firstStroke && m_isXsheetCell != editingScene;
  bool columnChanged =
      m_isXsheetCell && m_currCell.first != getColumnIndex();
  bool isInitialFrame =
      m_eraseType.getValue() == SEGMENTERASE && m_isXsheetCell
          ? m_firstSceneRow == getFrame()
          : m_firstFrameId == getFrameId();

  if (!xshl || m_level.getPointer() != xshl || editingModeChanged ||
      columnChanged || (m_selectingRect.isEmpty() && !m_firstStroke))
    resetMulti();
  else if (isInitialFrame)
    m_firstFrameSelected = false;  // If we move to state 1 and return to the
                                   // initial image, return to initial state
  else {                           // Change state.
    m_firstFrameSelected = true;
    if (m_eraseType.getValue() != FREEHANDERASE &&
        m_eraseType.getValue() != POLYLINEERASE &&
        m_eraseType.getValue() != SEGMENTERASE) {
      assert(!m_selectingRect.isEmpty());
      m_firstRect = m_selectingRect;
    }
  }
}

//----------------------------------------------------------------------

void EraserTool::leftButtonUp(const TPointD &pos, const TMouseEvent &e) {
  /*-- Do not process if LeftButtonDown wasn't entered first --*/
  if (!m_isLeftButtonPressed) return;
  m_isLeftButtonPressed = false;

  if (!m_selecting) return;
  TImageP image(getImage(true));
  if (TToonzImageP ti = image) {
    bool updateSavebox = true;
    if (m_eraseType.getValue() == RECTERASE) {
      if (m_selectingRect.x0 > m_selectingRect.x1)
        std::swap(m_selectingRect.x1, m_selectingRect.x0);
      if (m_selectingRect.y0 > m_selectingRect.y1)
        std::swap(m_selectingRect.y1, m_selectingRect.y0);

      if (m_multi.getIndex()) {
        TTool::Application *app = TTool::getApplication();
        if (m_firstFrameSelected) {
          multiUpdate(m_level, m_firstFrameId, getFrameId(), m_firstRect,
                      m_selectingRect);
          if (e.isShiftPressed()) {
            m_firstRect    = m_selectingRect;
            m_firstFrameId = getFrameId();
            invalidate();
          } else {
            if (m_isXsheetCell) {
              app->getCurrentColumn()->setColumnIndex(m_currCell.first);
              app->getCurrentFrame()->setFrame(m_currCell.second);
            } else
              app->getCurrentFrame()->setFid(m_veryFirstFrameId);
            resetMulti();
          }
        } else {
          m_isXsheetCell = app->getCurrentFrame()->isEditingScene();
          m_currCell     = std::pair<int, int>(getColumnIndex(), getFrame());
        }
      } else {
        TTool::Application *app   = TTool::getApplication();
        TXshLevel *level          = app->getCurrentLevel()->getLevel();
        TXshSimpleLevelP simLevel = level->getSimpleLevel();
        TFrameId frameId          = getFrameId();
        if (m_invertOption.getValue()) {
          TUndoManager::manager()->beginBlock();
          TRectD rect      = m_selectingRect;
          TRectD worldBBox = ToonzImageUtils::convertRasterToWorld(
              ti->getRaster()->getBounds(), ti);
          rect *= ToonzImageUtils::convertRasterToWorld(ti->getSavebox(), ti);

          TRectD rect01 =
              TRectD(worldBBox.getP00(), TPointD(rect.x0, worldBBox.y1));
          if (rect01.getLx() > 0 && rect01.getLy() > 0)
            update(ti, rect01, simLevel, false, frameId);

          TRectD rect02 = TRectD(rect.getP01(), TPointD(rect.x1, worldBBox.y1));
          if (rect02.getLx() > 0 && rect02.getLy() > 0)
            update(ti, rect02, simLevel, false, frameId);

          TRectD rect03 = TRectD(TPointD(rect.x0, worldBBox.y0), rect.getP10());
          if (rect03.getLx() > 0 && rect03.getLy() > 0)
            update(ti, rect03, simLevel, false, frameId);

          TRectD rect04 = TRectD(TPointD(rect.x1, worldBBox.y0),
                                 TPointD(worldBBox.x1, worldBBox.y1));
          if (rect04.getLx() > 0 && rect04.getLy() > 0)
            update(ti, rect04, simLevel, false, frameId);
          TUndoManager::manager()->endBlock();
          invalidate();
        } else {
          update(ti, m_selectingRect, simLevel, false, frameId);
          invalidate(m_selectingRect.enlarge(2));
        }
        m_selectingRect.empty();

        TTool::getApplication()->getCurrentXsheet()->notifyXsheetChanged();
        notifyImageChanged();
      }
    }
    if (m_eraseType.getValue() == NORMALERASE) {
      TPointD fixedPos          = fixMousePos(pos);
      TTool::Application *app   = TTool::getApplication();
      TXshLevel *level          = app->getCurrentLevel()->getLevel();
      TXshSimpleLevelP simLevel = level->getSimpleLevel();

      /*-- Record Undo for the Fid at click time, even if the frame moved during
       * erasing --*/
      TFrameId frameId =
          m_workingFrameId.isEmptyFrame() ? getCurrentFid() : m_workingFrameId;

      // The engine and the options are those the press took.
      const ToonzRasterEraser::Settings settings = m_gesture.settings();
      if (m_gesture.hardActive()) {
        ColorType colorType;
        bool selective;
        const std::vector<TThickPoint> points =
            m_gesture.finishHard(colorType, selective);
        TUndoManager::manager()->add(new RasterEraserUndo(
            m_gesture.tiles(), points, colorType, 0, selective,
            settings.styleId, simLevel.getPointer(), frameId,
            settings.pencil || settings.target == ToonzRasterEraser::Areas));
        app->getCurrentTool()->getTool()->notifyImageChanged(frameId);
        app->getCurrentXsheet()->notifyXsheetChanged();
      } else if (m_gesture.softActive()) {
        TRectD invalidateRect;
        if (m_gesture.releaseSoft(ti->getRaster(), fixedPos, invalidateRect))
          invalidate(invalidateRect.enlarge(2) - ti->getRaster()->getCenterD());

        const std::vector<TThickPoint> points = m_gesture.finishSoft();
        TUndoManager::manager()->add(new RasterBluredEraserUndo(
            m_gesture.tiles(), points, settings.styleId, settings.selective,
            simLevel.getPointer(), frameId, settings.size,
            settings.hardness * 0.01,
            ToonzRasterEraser::modeName(settings.target)));
      }
      m_gesture.closeTiles();
      /*-- Signal the processed frame --*/
      notifyImageChanged(frameId);
      /*-- Reset working frame --*/
      m_workingFrameId = TFrameId();
    }
    if (m_eraseType.getValue() == FREEHANDERASE ||
        m_eraseType.getValue() == SEGMENTERASE) {
      bool isSegment = m_eraseType.getValue() == SEGMENTERASE;
      if (isSegment) updateSavebox = false;
      bool isValid = m_enabled && m_active;
      m_enabled = m_active = false;
      if (!isValid) return;
      if (m_track.isEmpty()) return;
      double pixelSize2 = getPixelSize() * getPixelSize();
      TStroke *stroke   = nullptr;
      if (isSegment) {
        stroke = segmentGuide(pos);
        invalidate();
      } else {
        m_track.add(TThickPoint(m_firstPos, m_thick), pixelSize2);
        m_track.filterPoints();
        stroke = m_track.makeStroke((30.0 / 11) * sqrt(pixelSize2));
      }
      m_track.clear();
      if (!stroke) return;
      stroke->setStyle(1);

      TTool::Application *app = TTool::getApplication();
      int styleId             = app->getCurrentLevelStyleIndex();
      if (m_multi.getIndex())  // stroke multi
      {
        if (m_firstFrameSelected) {
          TFrameId tmp = getFrameId();
          if (m_firstStroke && stroke) {
            if (isSegment && m_isXsheetCell)
              multiAreaSegmentEraserByRows(m_level, m_firstSceneRow,
                                           getFrame(), m_firstStroke, stroke);
            else
              multiAreaEraser(m_level, m_firstFrameId, tmp, m_firstStroke,
                              stroke);
          }
          if (!isSegment) notifyImageChanged();
          if (e.isShiftPressed()) {
            TRectD invalidateRect;
            if (m_firstStroke) {
              invalidateRect = m_firstStroke->getBBox();
              delete m_firstStroke;
              m_firstStroke = nullptr;
              invalidate(invalidateRect.enlarge(2));
            }
            m_firstStroke  = stroke;
            invalidateRect = m_firstStroke->getBBox();
            invalidate(invalidateRect.enlarge(2));
            m_firstFrameId  = getFrameId();
            m_firstSceneRow = getFrame();
          } else {
            if (m_isXsheetCell) {
              app->getCurrentColumn()->setColumnIndex(m_currCell.first);
              app->getCurrentFrame()->setFrame(m_currCell.second);
            } else
              app->getCurrentFrame()->setFid(m_veryFirstFrameId);
            resetMulti();
            delete stroke;
          }
        } else  // first frame
        {
          m_firstStroke  = stroke;
          m_firstFrameId = m_veryFirstFrameId = getFrameId();
          m_level         = app->getCurrentLevel()->getSimpleLevel();
          m_isXsheetCell = app->getCurrentFrame()->isEditingScene();
          m_currCell     = std::pair<int, int>(getColumnIndex(), getFrame());
          m_firstSceneRow = getFrame();
          invalidate(m_firstStroke->getBBox().enlarge(2));
        }
      } else  // stroke non multi
      {
        // Check image before processing to avoid memory leak
        if (!getImage(true)) {
          delete stroke;
          return;
        }
        TXshLevel *level          = app->getCurrentLevel()->getLevel();
        TXshSimpleLevelP simLevel = level->getSimpleLevel();
        TFrameId frameId          = getFrameId();
        if (isSegment) {
          SegmentEraseOptions options{
              simLevel.getPointer(),
              frameId,
              styleId,
              m_currentStyle.getValue(),
              Preferences::instance()->getFillOnlySavebox(),
              segmentTapRadius(getPixelSize()),
              segmentAction()};
          bool changed = eraseSegmentsAlongStroke(ti, *stroke, options);
          delete stroke;
          if (changed) {
            app->getCurrentXsheet()->notifyXsheetChanged();
            notifyImageChanged(frameId);
            invalidate();
          }
        } else {
          eraseStroke(image, stroke, m_eraseType.getValue(),
                      m_colorType.getValue(), m_invertOption.getValue(),
                      m_currentStyle.getValue(), m_pencil.getValue(), styleId,
                      simLevel, frameId);
          notifyImageChanged();
          if (m_invertOption.getValue())
            invalidate();
          else
            invalidate(stroke->getBBox().enlarge(2));
          delete stroke;
        }
      }
    }

    if (updateSavebox) ToolUtils::updateSaveBox();
  }

  m_selecting = false;
}

//----------------------------------------------------------------------

void EraserTool::leftButtonDoubleClick(const TPointD &pos,
                                       const TMouseEvent &e) {
  if (segmentAction() != SegmentAction::Delete) return;
  TStroke *stroke;
  TTool::Application *app = TTool::getApplication();
  if (m_polyline.size() <= 1) {
    resetMulti();
    return;
  }
  if (m_polyline.back() != pos) m_polyline.push_back(pos);
  if (m_polyline.back() != m_polyline.front())
    m_polyline.push_back(m_polyline.front());
  std::vector<TThickPoint> strokePoints;
  for (UINT i = 0; i < m_polyline.size() - 1; i++) {
    strokePoints.push_back(TThickPoint(m_polyline[i], 1));
    strokePoints.push_back(
        TThickPoint(0.5 * (m_polyline[i] + m_polyline[i + 1]), 1));
  }
  strokePoints.push_back(TThickPoint(m_polyline.back(), 1));
  m_polyline.clear();
  stroke = new TStroke(strokePoints);
  assert(stroke->getPoint(0) == stroke->getPoint(1));

  int styleId = app->getCurrentLevelStyleIndex();
  if (m_multi.getIndex())  // stroke multi
  {
    if (m_firstFrameSelected) {
      TFrameId tmp = getFrameId();
      if (m_firstStroke && stroke)
        multiAreaEraser(m_level, m_firstFrameId, tmp, m_firstStroke, stroke);
      if (e.isShiftPressed()) {
        TRectD invalidateRect;
        if (m_firstStroke) {
          invalidateRect = m_firstStroke->getBBox();
          delete m_firstStroke;
          m_firstStroke = nullptr;
          invalidate(invalidateRect.enlarge(2));
        }
        m_firstStroke  = stroke;
        invalidateRect = m_firstStroke->getBBox();
        invalidate(invalidateRect.enlarge(2));
        m_firstFrameId = getFrameId();
      } else {
        if (m_isXsheetCell) {
          app->getCurrentColumn()->setColumnIndex(m_currCell.first);
          app->getCurrentFrame()->setFrame(m_currCell.second);
        } else
          app->getCurrentFrame()->setFid(m_veryFirstFrameId);
        resetMulti();
        delete stroke;
      }
    } else  // first frame
    {
      m_firstStroke  = stroke;
      m_isXsheetCell = app->getCurrentFrame()->isEditingScene();
      m_currCell     = std::pair<int, int>(getColumnIndex(), getFrame());
      invalidate(m_firstStroke->getBBox().enlarge(2));
    }
  } else {
    // Check image before processing to avoid memory leak
    if (!getImage(true)) {
      delete stroke;
      return;
    }
    TXshLevel *level          = app->getCurrentLevel()->getLevel();
    TXshSimpleLevelP simLevel = level->getSimpleLevel();
    TFrameId frameId          = getFrameId();
    TToonzImageP ti           = (TToonzImageP)getImage(true);
    eraseStroke(ti, stroke, m_eraseType.getValue(), m_colorType.getValue(),
                m_invertOption.getValue(), m_currentStyle.getValue(),
                m_pencil.getValue(), styleId, simLevel, frameId);
    notifyImageChanged();
    if (m_invertOption.getValue())
      invalidate();
    else
      invalidate(stroke->getBBox().enlarge(2));
  }
}

//----------------------------------------------------------------------

bool EraserTool::onPropertyChanged(std::string propertyName) {
  auto &prefs = getName() == T_HideLine ? hidePrefs : erasePrefs;
  const bool masking = segmentAction() != SegmentAction::Delete;
  if (propertyName == m_eraseMode.getName() ||
      propertyName == m_unhide.getName() ||
      propertyName == m_eraseType.getName() ||
      propertyName == m_multi.getName()) {
    if (m_isLeftButtonPressed) storeUndoAndRefresh();
    m_track.clear();
    m_active = m_selecting = false;
    m_polyline.clear();
    if (TTool::getApplication()) resetMulti();
    invalidate();
  }
  if (propertyName == m_eraseMode.getName() ||
      propertyName == m_unhide.getName()) {
    if (!masking) m_unhide.setValue(false);
    if (auto *app = TTool::getApplication())
      app->getCurrentTool()->notifyToolCursorTypeChanged();
    if (masking || getName() == T_HideLine)
      m_eraseType.setValue(SEGMENTERASE);
    else
      m_eraseType.setValue(::to_wstring(prefs.type.getValue()));
  } else if (propertyName == m_eraseType.getName()) {
    if (masking) {
      m_eraseType.setValue(SEGMENTERASE);
      return true;
    }
    /*--- When switched to polyline, clear previous polyline selection ---*/
    if (m_eraseType.getValue() == POLYLINEERASE && !m_polyline.empty())
      m_polyline.clear();
    prefs.type = ::to_string(m_eraseType.getValue());
    invalidate();
  }

  else if (propertyName == m_toolSize.getName()) {
    prefs.size     = m_toolSize.getValue();
    m_cleanerSize = m_toolSize.getValue();

    m_brushPad = ToolUtils::getBrushPad(m_toolSize.getValue(),
                                        m_hardness.getValue() * 0.01);
  }

  else if (propertyName == m_invertOption.getName())
    prefs.invert = m_invertOption.getValue();

  else if (propertyName == m_currentStyle.getName())
    prefs.selective = m_currentStyle.getValue();

  else if (propertyName == m_multi.getName()) {
    prefs.range = m_multi.getIndex();
  }

  else if (propertyName == m_pencil.getName()) {
    prefs.pencil = m_pencil.getValue();
  }

  else if (propertyName == m_colorType.getName()) {
    prefs.colorType = ::to_string(m_colorType.getValue());
    /*-- Emit SIGNAL for Cursor update in ColorModel --*/
    TTool::getApplication()->getCurrentTool()->notifyToolChanged();
  }

  else if (propertyName == m_hardness.getName()) {
    prefs.hardness = m_hardness.getValue();
    m_brushPad    = ToolUtils::getBrushPad(m_toolSize.getValue(),
                                           m_hardness.getValue() * 0.01);
  }

  else if (propertyName == m_eraseOnlySavebox.getName()) {
    Preferences *preferences = Preferences::instance();
    bool enabled             = m_eraseOnlySavebox.getValue();
    if (preferences->getFillOnlySavebox() != enabled)
      preferences->setValue(PreferencesItemId::FillOnlysavebox, enabled);
    invalidate();
  }

  if (propertyName == m_hardness.getName() ||
      propertyName == m_toolSize.getName()) {
    m_brushPad = ToolUtils::getBrushPad(m_toolSize.getValue(),
                                        m_hardness.getValue() * 0.01);
    TRectD rect(m_brushPos - TPointD(prefs.size + 2, prefs.size + 2),
                m_brushPos + TPointD(prefs.size + 2, prefs.size + 2));
    invalidate(rect);
  }

  /*--- If property changes during erasing, perform finalization ---*/
  if (m_isLeftButtonPressed) {
    storeUndoAndRefresh();
  }

  return true;
}

//----------------------------------------------------------------------

void EraserTool::mouseMove(const TPointD &pos, const TMouseEvent &e) {
  qApp->processEvents(QEventLoop::ExcludeUserInputEvents);

  struct Locals {
    EraserTool *m_this;

    void setValue(TIntProperty &prop, int value) {
      prop.setValue(value);

      m_this->onPropertyChanged(prop.getName());
      TTool::getApplication()->getCurrentTool()->notifyToolChanged();
    }

    void addValue(TIntProperty &prop, double add) {
      const TIntProperty::Range &range = prop.getRange();
      setValue(prop,
               tcrop<double>(prop.getValue() + add, range.first, range.second));
    }

  } locals = {this};

  switch (e.getModifiersMask()) {
  case TMouseEvent::ALT_KEY: {
    // User wants to alter the maximum brush size
    const TPointD &diff = pos - m_mousePos;
    double add          = (fabs(diff.x) > fabs(diff.y)) ? diff.x : diff.y;

    locals.addValue(m_toolSize, add);
    break;
  }

  default:
    m_brushPos = fixMousePos(pos);
    break;
  }

  m_mousePos = pos;
  invalidate();
}

//----------------------------------------------------------------------

void EraserTool::onEnter() {
  auto &prefs = getName() == T_HideLine ? hidePrefs : erasePrefs;
  TToonzImageP ti(getImage(false));
  if (!ti) return;
  if (m_firstTime) {
    m_toolSize.setValue(prefs.size);
    m_eraseType.setValue(segmentAction() == SegmentAction::Delete
                             ? ::to_wstring(prefs.type.getValue())
                             : SEGMENTERASE);
    m_currentStyle.setValue(prefs.selective ? 1 : 0);
    m_invertOption.setValue(prefs.invert ? 1 : 0);
    m_colorType.setValue(::to_wstring(prefs.colorType.getValue()));
    m_multi.setIndex(prefs.range);
    m_hardness.setValue(prefs.hardness);
    m_pencil.setValue(prefs.pencil);
    m_firstTime = false;
  }
  double x = m_toolSize.getValue();

  double minRange = 1;
  double maxRange = 100;

  double minSize = 0.1;
  double maxSize = 100;

  m_pointSize =
      (x - minRange) / (maxRange - minRange) * (maxSize - minSize) + minSize;

  //  getApplication()->editImage();
  m_cleanerSize           = m_toolSize.getValue();
  TTool::Application *app = TTool::getApplication();
  m_level                 = app->getCurrentLevel()->getLevel()
                                ? app->getCurrentLevel()->getSimpleLevel()
                                : 0;
}

//----------------------------------------------------------------------

void EraserTool::onLeave() {
  m_pointSize   = -1;
  m_cleanerSize = 0;
}

//----------------------------------------------------------------------

void EraserTool::onActivate() {
  if (!m_saveboxPreferenceConnection) {
    m_saveboxPreferenceConnection = QObject::connect(
        Preferences::instance(), &Preferences::fillOnlySaveboxChanged,
        Preferences::instance(), [this](bool enabled) {
          if (m_eraseOnlySavebox.getValue() == enabled) return;
          m_eraseOnlySavebox.setValue(enabled);
          TTool::Application *app = TTool::getApplication();
          if (!app || !app->getCurrentTool() ||
              app->getCurrentTool()->getTool() != this)
            return;
          app->getCurrentTool()->notifyToolChanged();
          invalidate();
        });
  }
  m_eraseOnlySavebox.setValue(Preferences::instance()->getFillOnlySavebox());
  /*-- When entering polyline from another tool, clear previous polyline
   * selection --*/
  if (m_eraseType.getValue() == POLYLINEERASE && !m_polyline.empty())
    m_polyline.clear();

  onEnter();
  if (m_multi.getIndex()) resetMulti();
  m_brushPad = ToolUtils::getBrushPad(m_toolSize.getValue(),
                                      m_hardness.getValue() * 0.01);
}

//------------------------------------------------------------------------------------------------------------

void EraserTool::multiAreaEraser(const TXshSimpleLevelP &sl, TFrameId &firstFid,
                                 TFrameId &lastFid, TStroke *firstStroke,
                                 TStroke *lastStroke) {
  TVectorImageP firstImage = makeStrokeImage(firstStroke);
  TVectorImageP lastImage  = makeStrokeImage(lastStroke);

  bool backward = false;
  if (firstFid > lastFid) {
    std::swap(firstFid, lastFid);
    backward = true;
  }
  assert(firstFid <= lastFid);
  std::vector<TFrameId> allFids;
  sl->getFids(allFids);

  std::vector<TFrameId>::iterator i0 = allFids.begin();
  while (i0 != allFids.end() && *i0 < firstFid) i0++;
  if (i0 == allFids.end()) return;
  std::vector<TFrameId>::iterator i1 = i0;
  while (i1 != allFids.end() && *i1 <= lastFid) i1++;
  assert(i0 < i1);
  std::vector<TFrameId> fids(i0, i1);
  int m = fids.size();
  assert(m > 0);
  bool isSegment = m_eraseType.getValue() == SEGMENTERASE;
  if (isSegment) {
    std::vector<SegmentFrameTarget> targets;
    targets.reserve(fids.size());
    for (const TFrameId &fid : fids) {
      TToonzImageP image = sl->getFrame(fid, true);
      if (image) targets.push_back({fid, image});
    }
    eraseSegmentFrameRange(sl, targets, backward, firstImage, lastImage);
    return;
  }

  TUndoManager::manager()->beginBlock();
  enum TInbetween::TweenAlgorithm algorithm = TInbetween::LinearInterpolation;
  if (m_multi.getValue() == EASE_IN_INTERPOLATION)
    algorithm = TInbetween::EaseInInterpolation;
  else if (m_multi.getValue() == EASE_OUT_INTERPOLATION)
    algorithm = TInbetween::EaseOutInterpolation;
  else if (m_multi.getValue() == EASE_IN_OUT_INTERPOLATION)
    algorithm = TInbetween::EaseInOutInterpolation;

  for (int i = 0; i < m; ++i) {
    TFrameId fid = fids[i];
    assert(firstFid <= fid && fid <= lastFid);
    TImageP img = sl->getFrame(fid, true);
    double t = m > 1 ? (double)i / (double)(m - 1) : 0.5;
    t        = TInbetween::interpolation(t, algorithm);
    double progress = backward ? 1 - t : t;
    doMultiEraser(img, progress, sl, fid, firstImage, lastImage);
    sl->getProperties()->setDirtyFlag(true);
    notifyImageChanged(fid);
  }
  TUndoManager::manager()->endBlock();
}

//-------------------------------------------------------------------------------------------------

void EraserTool::multiAreaSegmentEraserByRows(
    const TXshSimpleLevelP &sl, int firstRow, int lastRow,
    TStroke *firstStroke, TStroke *lastStroke) {
  bool backward = false;
  if (firstRow > lastRow) {
    std::swap(firstRow, lastRow);
    backward = true;
  }

  std::vector<SegmentFrameTarget> targets;
  TFrameId previousFid;
  bool previousWasTarget = false;
  TXsheet *xsheet = TTool::getApplication()->getCurrentXsheet()->getXsheet();
  for (int row = firstRow; row <= lastRow; ++row) {
    TXshCell cell = xsheet->getCell(row, m_currCell.first);
    if (cell.isEmpty() || cell.getSimpleLevel() != sl.getPointer()) {
      previousWasTarget = false;
      continue;
    }

    TFrameId fid = cell.getFrameId();
    if (previousWasTarget && fid == previousFid) continue;

    TToonzImageP image = (TToonzImageP)cell.getImage(true);
    if (!image) {
      previousWasTarget = false;
      continue;
    }

    targets.push_back({fid, image});
    previousFid       = fid;
    previousWasTarget = true;
  }

  TVectorImageP firstImage = makeStrokeImage(firstStroke);
  TVectorImageP lastImage  = makeStrokeImage(lastStroke);
  eraseSegmentFrameRange(sl, targets, backward, firstImage, lastImage);
}

//-------------------------------------------------------------------------------------------------

void EraserTool::eraseSegmentFrameRange(
    const TXshSimpleLevelP &sl,
    const std::vector<SegmentFrameTarget> &targets, bool backward,
    const TVectorImageP &firstImage, const TVectorImageP &lastImage) {
  if (targets.empty()) return;

  int styleId      = TTool::getApplication()->getCurrentLevelStyleIndex();
  bool selective   = m_currentStyle.getValue();
  bool saveboxOnly = Preferences::instance()->getFillOnlySavebox();
  auto algorithm   = TInbetween::LinearInterpolation;
  if (m_multi.getValue() == EASE_IN_INTERPOLATION)
    algorithm = TInbetween::EaseInInterpolation;
  else if (m_multi.getValue() == EASE_OUT_INTERPOLATION)
    algorithm = TInbetween::EaseOutInterpolation;
  else if (m_multi.getValue() == EASE_IN_OUT_INTERPOLATION)
    algorithm = TInbetween::EaseInOutInterpolation;

  SegmentEraseOptions options{sl.getPointer(), targets.front().frameId,
                              styleId,         selective,
                              saveboxOnly,     segmentTapRadius(getPixelSize()),
                              segmentAction()};
  std::map<TFrameId, InkSegmentEdit::Runs> pending;
  for (size_t i = 0; i < targets.size(); ++i) {
    const auto &target = targets[i];
    const double t =
        targets.size() > 1 ? double(i) / (targets.size() - 1) : 0.5;
    const double progress =
        TInbetween::interpolation(backward ? 1.0 - t : t, algorithm);
    auto runs = selectSegmentFrame(target.image, progress, options, firstImage,
                                   lastImage);
    if (runs.empty()) continue;
    auto &all = pending[target.frameId];
    all.insert(all.end(), runs.begin(), runs.end());
  }
  if (pending.empty()) return;
  bool anyChanged = false;
  TUndoManager::manager()->beginBlock();
  for (const auto &target : targets) {
    auto found = pending.find(target.frameId);
    if (found == pending.end()) continue;
    auto runs = std::move(found->second);
    pending.erase(found);
    InkSegmentEdit::unite(runs);
    options.frameId = target.frameId;
    if (!applySegmentRuns(target.image, std::move(runs), options)) continue;
    sl->getProperties()->setDirtyFlag(true);
    notifyImageChanged(target.frameId);
    anyChanged = true;
  }
  TUndoManager::manager()->endBlock();
  if (anyChanged)
    TTool::getApplication()->getCurrentXsheet()->notifyXsheetChanged();
}

//-------------------------------------------------------------------------------------------------

void EraserTool::doMultiEraser(const TImageP &img, double t,
                               const TXshSimpleLevelP &sl, const TFrameId &fid,
                               const TVectorImageP &firstImage,
                               const TVectorImageP &lastImage) {
  //  ColorController::instance()->switchToLevelPalette();
  int styleId = TTool::getApplication()->getCurrentLevelStyleIndex();
  if (t == 0)
    eraseStroke(img, firstImage->getStroke(0), m_eraseType.getValue(),
                m_colorType.getValue(), m_invertOption.getValue(),
                m_currentStyle.getValue(), m_pencil.getValue(), styleId, sl,
                fid);
  else if (t == 1)
    eraseStroke(img, lastImage->getStroke(0), m_eraseType.getValue(),
                m_colorType.getValue(), m_invertOption.getValue(),
                m_currentStyle.getValue(), m_pencil.getValue(), styleId, sl,
                fid);
  else {
    assert(firstImage->getStrokeCount() == 1);
    assert(lastImage->getStrokeCount() == 1);
    TVectorImageP vi = TInbetween(firstImage, lastImage).tween(t);
    assert(vi->getStrokeCount() == 1);
    eraseStroke(img, vi->getStroke(0), m_eraseType.getValue(),
                m_colorType.getValue(), m_invertOption.getValue(),
                m_currentStyle.getValue(), m_pencil.getValue(), styleId, sl,
                fid);
  }
}

//--------------------------------------------------------------------------------------------------
/*! When the tool is switched while dragging, finish the operation
 */

void EraserTool::onDeactivate() {
  if (!m_isLeftButtonPressed || !m_selecting) return;

  storeUndoAndRefresh();
}

//--------------------------------------------------------------------------------------------------
/*-- Erase finalization --*/
void EraserTool::storeUndoAndRefresh() {
  m_isLeftButtonPressed = false;

  /*-- Refresh each data --*/
  if (m_firstStroke) {
    delete m_firstStroke;
    m_firstStroke = nullptr;
  }
  if (m_gesture.hardActive() || m_gesture.softActive()) {
    const ToonzRasterEraser::Settings settings = m_gesture.settings();
    TXshSimpleLevel *level = TTool::getApplication()
                                 ->getCurrentLevel()
                                 ->getLevel()
                                 ->getSimpleLevel();
    const TFrameId frameId =
        m_workingFrameId.isEmptyFrame() ? getCurrentFid() : m_workingFrameId;
    if (m_gesture.hardActive()) {
      ColorType colorType;
      bool selective;
      const std::vector<TThickPoint> points =
          m_gesture.finishHard(colorType, selective);
      TUndoManager::manager()->add(new RasterEraserUndo(
          m_gesture.tiles(), points, colorType, 0, selective, settings.styleId,
          level, frameId,
          settings.pencil || settings.target == ToonzRasterEraser::Areas));
    } else {
      const std::vector<TThickPoint> points = m_gesture.finishSoft();
      TUndoManager::manager()->add(new RasterBluredEraserUndo(
          m_gesture.tiles(), points, settings.styleId, settings.selective,
          level, frameId, settings.size, settings.hardness * 0.01,
          ToonzRasterEraser::modeName(settings.target)));
    }
  }
  if (m_gesture.savingTiles()) m_gesture.closeTiles();

  TRectD invalidateRect;
  if (m_firstRect != TRectD()) {
    invalidateRect += m_firstRect;
    m_firstRect.empty();
  }
  if (m_selectingRect != TRectD()) {
    invalidateRect += m_selectingRect;
    m_selectingRect.empty();
  }
  if (!m_track.isEmpty()) m_track.clear();

  if (!invalidateRect.isEmpty()) invalidate(invalidateRect.enlarge(2));
}

//--------------------------------------------------------------------------------------------------
/*! Returns True when Brush, PaintBrush, or EraserTool is in PencilMode
 */
bool EraserTool::isPencilModeActive() {
  return m_eraseType.getValue() == NORMALERASE && m_pencil.getValue();
}

}  // namespace
