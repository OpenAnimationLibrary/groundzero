
#include "tools/toolhandle.h"
#include "tools/toolutils.h"
#include "tools/artlayer.h"
#include "tools/tool.h"
#include "tools/toolcommandids.h"
#include "vectorerasermasks.h"
#include "toonzqt/imageutils.h"

#include "toonz/txshlevelhandle.h"
#include "toonz/txsheethandle.h"
#include "toonz/txsheet.h"
#include "toonz/txshcell.h"
#include "toonz/tframehandle.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/strokegenerator.h"
#include "toonz/txshsimplelevel.h"

#include "tenv.h"

#include "tmathutil.h"
#include "tundo.h"
#include "tstroke.h"
#include "tvectorimage.h"
#include "tproperty.h"
#include "tinbetween.h"
#include "tgl.h"
#include "drawutil.h"
#include "thidelinesegment.h"
#include "tconvert.h"

#include <QCoreApplication>
#include <QMutexLocker>
#include <algorithm>
#include <map>
#include <memory>
#include <string>

using namespace ToolUtils;

namespace {
struct VectorMaskPrefs {
  TEnv::StringVar type;
  TEnv::IntVar selective;
  TEnv::IntVar unhide;
  TEnv::IntVar range;
  TEnv::IntVar lasso;
  TEnv::IntVar followInk;
  TEnv::StringVar interpolation;
  TEnv::DoubleVar size;
};
VectorMaskPrefs erasePrefs{
    {"InknpaintEraserMaskType", "Segment"},
    {"InknpaintEraserMaskSelective", 0},
    {"InknpaintEraserMaskUnhide", 0},
    {"InknpaintEraserMaskRange", 0},
    {"InknpaintEraserMaskLasso", 0},
    {"InknpaintEraserMaskFollowInk", 0},
    {"InknpaintEraserMaskInterpolation", "Linear"},
    {"InknpaintEraserMaskSize", 10}};
VectorMaskPrefs hidePrefs{
    {"InknpaintHideLineType", "Segment"},
    {"InknpaintHideLineSelective", 0},
    {"InknpaintHideLineUnhide", 0},
    {"InknpaintHideLineRange", 0},
    {"InknpaintHideLineLasso", 0},
    {"InknpaintHideLineFollowInk", 0},
    {"InknpaintHideLineInterpolation", "Linear"},
    {"InknpaintHideLineSize", 10}};
}  // namespace

namespace {

#define NORMAL_HIDE L"Normal"
#define SEGMENT_HIDE L"Segment"
#define FREEHAND_HIDE L"Freehand"
#define INVISIBLE_MODE L"Invisible"
#define HIDDEN_MODE L"Hidden"
#define LINEAR_INTERPOLATION L"Linear"
#define EASE_IN_INTERPOLATION L"Ease In"
#define EASE_OUT_INTERPOLATION L"Ease Out"
#define EASE_IN_OUT_INTERPOLATION L"Ease In/Out"

const double minDistance2 = 16.0;

const TPixel32 rangeGuideColors[] = {
    TPixel32(255, 70, 70),  TPixel32(90, 255, 100),  TPixel32(80, 210, 255),
    TPixel32(255, 210, 50), TPixel32(255, 100, 255), TPixel32(50, 255, 230)};

TPixel32 rangeGuideColor(int index) {
  const int count =
      (int)(sizeof(rangeGuideColors) / sizeof(rangeGuideColors[0]));
  return rangeGuideColors[index % count];
}

void deleteRangeGuides(std::vector<TStroke *> &guides) {
  for (TStroke *stroke : guides) delete stroke;
  guides.clear();
}

THideLineMode toHideLineMode(const std::wstring &value) {
  return value == HIDDEN_MODE ? THideLineMode::Hidden
                              : THideLineMode::Invisible;
}

double brushRadiusFromToolSize(double toolSize) {
  const double minRange = 1;
  const double maxRange = 100;
  const double minSize  = 2;
  const double maxSize  = 100;
  return ((toolSize - minRange) / (maxRange - minRange) * (maxSize - minSize) +
          minSize) *
         0.5;
}

//-----------------------------------------------------------------------------

class UndoHideLine final : public ToolUtils::TToolUndo {
  std::map<int, std::vector<THideLineSegment>> m_oldSegments;
  std::map<int, std::vector<THideLineSegment>> m_newSegments;
  // Removing a barrier can merge regions with different paints. Restoring
  // only the masks would lose their distinct colors on Undo.
  std::vector<TFilledRegionInf> m_oldFills, m_newFills;

public:
  UndoHideLine(TXshSimpleLevel *level, const TFrameId &frameId,
               const TVectorImageP &image)
      : ToolUtils::TToolUndo(level, frameId) {
    ImageUtils::getFillingInformationInArea(image, m_oldFills,
                                            image->getBBox());
  }

  void onAdd() override {
    TToolUndo::onAdd();
    TVectorImageP image = m_level->getFrame(m_frameId, false);
    if (image)
      ImageUtils::getFillingInformationInArea(image, m_newFills,
                                              image->getBBox());
  }

  void addStrokeChange(int index, const std::vector<THideLineSegment> &oldSegs,
                       const std::vector<THideLineSegment> &newSegs) {
    if (m_oldSegments.find(index) == m_oldSegments.end())
      m_oldSegments[index] = oldSegs;
    m_newSegments[index] = newSegs;
  }

  std::vector<int> changedStrokeIndices() const {
    std::vector<int> indices;
    indices.reserve(m_oldSegments.size());
    for (const auto &kv : m_oldSegments) indices.push_back(kv.first);
    return indices;
  }

  bool empty() const { return m_oldSegments.empty(); }
  TXshSimpleLevelP level() const { return m_level; }
  const TFrameId &frameId() const { return m_frameId; }

  void refreshViewer() const {
    TTool::Application *app = TTool::getApplication();
    if (!app || !app->getCurrentTool()) return;
    TTool *tool = app->getCurrentTool()->getTool();
    if (tool) tool->invalidate();
  }

  void undo() const override {
    TVectorImageP image = m_level->getFrame(m_frameId, true);
    if (!image) return;
    QMutexLocker lock(image->getMutex());
    for (const auto &kv : m_oldSegments) {
      if (kv.first < 0 ||
          static_cast<UINT>(kv.first) >= image->getStrokeCount())
        continue;
      image->setHideLineSegments(kv.first, kv.second);
    }
    if (!m_oldFills.empty())
      ImageUtils::assignFillingInformation(*image, m_oldFills);
    notifyImageChanged();
    refreshViewer();
  }

  void redo() const override {
    TVectorImageP image = m_level->getFrame(m_frameId, true);
    if (!image) return;
    QMutexLocker lock(image->getMutex());
    for (const auto &kv : m_newSegments) {
      if (kv.first < 0 ||
          static_cast<UINT>(kv.first) >= image->getStrokeCount())
        continue;
      image->setHideLineSegments(kv.first, kv.second);
    }
    if (!m_newFills.empty())
      ImageUtils::assignFillingInformation(*image, m_newFills);
    notifyImageChanged();
    refreshViewer();
  }

  int getSize() const override {
    size_t bytes = sizeof(*this) + (m_oldFills.size() + m_newFills.size()) *
                                       sizeof(TFilledRegionInf);
    for (const auto &kv : m_oldSegments)
      bytes += sizeof(kv) + kv.second.size() * sizeof(THideLineSegment);
    for (const auto &kv : m_newSegments)
      bytes += sizeof(kv) + kv.second.size() * sizeof(THideLineSegment);
    return static_cast<int>(bytes);
  }

  QString getToolName() override { return QString("Eraser Tool (Hide Line)"); }
};

//-----------------------------------------------------------------------------

// Keep the translation context and setting keys from Ahl76's Hide Line Tool.
class HideLineTool final : public VectorEraserMasks {
  Q_DECLARE_TR_FUNCTIONS(HideLineTool)

  enum class FrameRangeOperation { Segment, Region, Brush, Portion };

  TTool &m_tool;
  TEnumProperty &m_hideMode;
  TEnumProperty &m_hideType;
  TDoubleProperty &m_toolSize;
  TBoolProperty &m_selective;
  TEnumProperty &m_interpolation;
  TBoolProperty m_unhide;
  TBoolProperty m_lasso;
  TBoolProperty m_followInk;
  TVectorImageP m_brushImage;

  StrokeGenerator m_track;
  TStroke *m_stroke;
  UndoHideLine *m_undo;

  std::vector<TStroke *> m_startRangeGuides;
  std::vector<TStroke *> m_endRangeGuides;
  std::vector<double> m_startRangeRadii;
  std::vector<double> m_endRangeRadii;
  TFrameId m_firstRangeFrameId;
  TFrameId m_lastRangeFrameId;
  TFrameId m_veryFirstFrameId;
  std::pair<int, int> m_currCell;
  TXshSimpleLevelP m_rangeLevel;
  TXsheetP m_rangeSheet;
  int m_firstRangeRow = -1;
  int m_lastRangeRow  = -1;
  bool m_useExplicitUndoFid;
  TFrameId m_explicitUndoFid;
  bool m_rangeCtrl;
  std::vector<TRectD> m_rangeBalloons;

  bool m_active;
  double m_thick;
  double m_pointSize;
  double m_distance2;

  TPointD m_firstPos;
  TPointD m_oldMousePos;
  TPointD m_brushPos;
  TPointD m_mousePos;

  void updateBrushSize() {
    m_pointSize = brushRadiusFromToolSize(m_toolSize.getValue());
  }

  bool useFrameRange() const { return m_interpolation.getIndex() > 0; }

  void loadMaskSettings() {
    auto &prefs = m_tool.getName() == T_HideLine ? hidePrefs : erasePrefs;
    m_toolSize.setValue(prefs.size, true);
    std::wstring type = ::to_wstring(prefs.type.getValue());
    if (type == L"Lasso") type = NORMAL_HIDE;
    if (type != NORMAL_HIDE && type != FREEHAND_HIDE) type = SEGMENT_HIDE;
    m_hideType.setValue(type);
    m_unhide.setValue(prefs.unhide != 0);
    m_selective.setValue(prefs.selective != 0);
    m_lasso.setValue(prefs.lasso != 0);
    m_followInk.setValue(prefs.followInk != 0);
    auto ease = ::to_wstring(prefs.interpolation.getValue());
    if (!m_interpolation.isValue(ease)) ease = LINEAR_INTERPOLATION;
    m_interpolation.setValue(prefs.range ? ease : L"Off");
  }

  bool hasPendingRange() const { return !m_startRangeGuides.empty(); }

  void resetFrameRange() {
    deleteRangeGuides(m_startRangeGuides);
    deleteRangeGuides(m_endRangeGuides);
    m_startRangeRadii.clear();
    m_endRangeRadii.clear();
    m_rangeLevel         = nullptr;
    m_rangeSheet         = nullptr;
    m_currCell           = {-1, -1};
    m_firstRangeRow = m_lastRangeRow = -1;
    m_useExplicitUndoFid = false;
  }

  void rememberRangeOrigin() {
    TTool::Application *app = TTool::getApplication();
    if (!app || !app->getCurrentFrame()) return;
    m_veryFirstFrameId = m_tool.getCurrentFid();
    if (app->getCurrentFrame()->isEditingScene() && app->getCurrentColumn() &&
        app->getCurrentXsheet()) {
      m_rangeSheet    = app->getCurrentXsheet()->getXsheet();
      m_firstRangeRow = app->getCurrentFrame()->getFrame();
      m_currCell = {app->getCurrentColumn()->getColumnIndex(), m_firstRangeRow};
    }
  }

  bool sameRangeContext(TXshSimpleLevel *level) const {
    auto *app = TTool::getApplication();
    if (!app || !app->getCurrentFrame() || !level ||
        m_rangeLevel.getPointer() != level)
      return false;
    if (app->getCurrentFrame()->isEditingLevel()) return !m_rangeSheet;
    return m_rangeSheet && app->getCurrentXsheet() && app->getCurrentColumn() &&
           app->getCurrentXsheet()->getXsheet() == m_rangeSheet.getPointer() &&
           app->getCurrentColumn()->getColumnIndex() == m_currCell.first;
  }

  bool atRangeStart() const {
    return m_rangeSheet ? m_tool.getFrame() == m_firstRangeRow
                        : m_tool.getCurrentFid() == m_firstRangeFrameId;
  }

  double overlayPixelSize() const {
    return std::min(1.0, std::max(0.05, m_tool.getPixelSize()));
  }

  void drawRangeIndex(const TPointD &p, int index) {
    TPixel32 color = rangeGuideColor(index);
    color.m        = 220;
    drawBalloon(p, std::to_string(index + 1), color, TPoint(24, 22),
                m_tool.getPixelSize(), false, &m_rangeBalloons);
  }

  TPointD firstPortionPoint(
      const TVectorImageP &vi,
      const std::map<int, std::vector<DoublePair>> &byStroke,
      const TPointD &fallback) const {
    if (!vi) return fallback;
    for (const auto &kv : byStroke) {
      if (kv.first < 0 || kv.first >= (int)vi->getStrokeCount()) continue;
      TStroke *stroke = vi->getStroke(kv.first);
      if (!stroke || kv.second.empty()) continue;
      const DoublePair &range = kv.second.front();
      return stroke->getPoint(0.5 * (range.first + range.second));
    }
    return fallback;
  }

  void drawOverlayStroke(const TStroke &stroke, double pixelSize, double w0,
                         double w1, const TPixel32 &color, float width,
                         bool dashed) {
    if (w0 > w1) std::swap(w0, w1);
    if (w1 - w0 < 1e-6) return;
    if (dashed) {
      glEnable(GL_LINE_STIPPLE);
      glLineStipple(1, 0x00FF);
    }
    glLineWidth(width + 2.0f);
    tglColor(TPixel32(255, 255, 255, 210));
    drawStrokeCenterline(stroke, pixelSize, w0, w1);
    glLineWidth(width);
    tglColor(color);
    drawStrokeCenterline(stroke, pixelSize, w0, w1);
    if (dashed) glDisable(GL_LINE_STIPPLE);
  }

  void drawRangeOutline(const TStroke &stroke, int index, bool emphasize) {
    glPushAttrib(GL_ENABLE_BIT | GL_LINE_BIT | GL_CURRENT_BIT |
                 GL_COLOR_BUFFER_BIT);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    drawOverlayStroke(stroke, overlayPixelSize(), 0.0, 1.0,
                      rangeGuideColor(index), emphasize ? 2.5f : 2.0f, false);
    glLineWidth(1.0f);
    glPopAttrib();
  }

  void mergePreviewRanges(std::vector<DoublePair> &ranges) const {
    if (ranges.size() < 2) return;
    std::sort(ranges.begin(), ranges.end(),
              [](const DoublePair &a, const DoublePair &b) {
                return a.first < b.first;
              });
    std::vector<DoublePair> merged;
    merged.push_back(ranges[0]);
    for (size_t i = 1; i < ranges.size(); ++i) {
      if (merged.back().second < ranges[i].first)
        merged.push_back(ranges[i]);
      else if (merged.back().second < ranges[i].second)
        merged.back().second = ranges[i].second;
    }
    ranges.swap(merged);
  }

  void collectBrushPreviewRanges(
      const TVectorImageP &vi, const TStroke &path, double radius,
      std::map<int, std::vector<DoublePair>> &out) const {
    if (!vi || radius <= 0) return;
    const bool selective = m_selective.getValue();

    TTool::Application *app = TTool::getApplication();
    if (!app) return;
    const int colorStyle = app->getCurrentLevelStyleIndex();
    ArtLayer::Filter artFilter(*vi);

    auto addAt = [&](const TPointD &pos) {
      for (UINT i = 0; i < vi->getStrokeCount(); ++i) {
        if (!vi->inCurrentGroup(i) || !artFilter.isEditable(i)) continue;
        TStroke *stroke = vi->getStroke(i);
        if (!stroke) continue;
        if (selective && stroke->getStyle() != colorStyle) continue;
        const std::vector<DoublePair> ranges =
            computeBrushHiddenRanges(stroke, pos, radius);
        if (!ranges.empty())
          out[(int)i].insert(out[(int)i].end(), ranges.begin(), ranges.end());
      }
    };

    const double length = path.getLength();
    if (length <= 1e-6)
      addAt(path.getPoint(0));
    else {
      const double step = radius * 0.5;
      for (double len = 0; len < length; len += step)
        addAt(path.getPointAtLength(len));
      addAt(path.getPointAtLength(length));
    }
  }

  void drawAffectedPortions(
      const TVectorImageP &vi,
      const std::map<int, std::vector<DoublePair>> &byStroke, int index,
      bool emphasize) {
    if (!vi) return;

    const double pixelSize = overlayPixelSize();
    const bool hidden =
        toHideLineMode(m_hideMode.getValue()) == THideLineMode::Hidden;

    glPushAttrib(GL_ENABLE_BIT | GL_LINE_BIT | GL_CURRENT_BIT |
                 GL_COLOR_BUFFER_BIT);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    const TPixel32 color = rangeGuideColor(index);
    const float width    = emphasize ? 2.5f : 2.0f;
    for (const auto &kv : byStroke) {
      if (kv.first < 0 || kv.first >= (int)vi->getStrokeCount()) continue;
      TStroke *stroke = vi->getStroke(kv.first);
      if (!stroke) continue;
      std::vector<DoublePair> ranges = kv.second;
      mergePreviewRanges(ranges);
      for (const DoublePair &range : ranges)
        drawOverlayStroke(*stroke, pixelSize, range.first, range.second, color,
                          width, hidden);
    }

    glLineWidth(1.0f);
    glPopAttrib();
  }

  void collectSegmentPreviewRanges(
      const TVectorImageP &vi, TStroke *lineStroke,
      std::map<int, std::vector<DoublePair>> &out) const {
    if (!vi || !lineStroke) return;
    const int colorStyle = TTool::getApplication()->getCurrentLevelStyleIndex();
    const std::vector<StrokeSegmentRanges> touched = computeSegmentTouchRanges(
        vi, lineStroke, m_selective.getValue(), colorStyle,
        m_tool.getPixelSize(),
        isUnhideMode() ? SegmentScope::Masked : SegmentScope::Source);
    for (const StrokeSegmentRanges &item : touched)
      out[item.strokeIndex].insert(out[item.strokeIndex].end(),
                                   item.ranges.begin(), item.ranges.end());
  }

  void collectRegionPreviewRanges(
      const TVectorImageP &vi, const TStroke *boundary,
      std::map<int, std::vector<DoublePair>> &out) const {
    if (!vi || !boundary) return;
    const int colorStyle = TTool::getApplication()->getCurrentLevelStyleIndex();
    const std::vector<int> indices = findStrokesInClosedRegion(
        vi, boundary, m_selective.getValue(), colorStyle);
    for (int index : indices) out[index].push_back(DoublePair(0.0, 1.0));
  }

  void collectLassoPreviewRanges(
      const TVectorImageP &vi, const TStroke *boundary,
      std::map<int, std::vector<DoublePair>> &out) const {
    if (!vi || !boundary) return;
    const int colorStyle = TTool::getApplication()->getCurrentLevelStyleIndex();
    const std::vector<StrokeSegmentRanges> touched = computeRegionPortionRanges(
        vi, boundary, m_selective.getValue(), colorStyle);
    for (const StrokeSegmentRanges &item : touched)
      out[item.strokeIndex].insert(out[item.strokeIndex].end(),
                                   item.ranges.begin(), item.ranges.end());
  }

  void drawPendingRangeOverlay(const TVectorImageP &vi, TStroke *guide,
                               double radius, int index, bool emphasize) {
    if (!guide) return;
    std::map<int, std::vector<DoublePair>> byStroke;
    if (radius > 0)
      collectBrushPreviewRanges(vi, *guide, radius, byStroke);
    else if (isLassoMode()) {
      drawRangeOutline(*guide, index, emphasize);
      collectLassoPreviewRanges(vi, guide, byStroke);
    } else if (m_followInk.getValue()) {
      if (m_hideType.getValue() == SEGMENT_HIDE)
        collectSegmentPreviewRanges(vi, guide, byStroke);
      else
        collectRegionPreviewRanges(vi, guide, byStroke);
    } else {
      drawRangeOutline(*guide, index, emphasize);
      drawRangeIndex(guide->getPoint(0), index);
      return;
    }

    drawAffectedPortions(vi, byStroke, index, emphasize);
    drawRangeIndex(firstPortionPoint(vi, byStroke, guide->getPoint(0)), index);
  }

  void drawRangeBrushEffect(const TVectorImageP &vi, const TStroke &path,
                            double radius, int index, bool emphasize,
                            bool withIndex) {
    if (!vi) return;
    std::map<int, std::vector<DoublePair>> byStroke;
    collectBrushPreviewRanges(vi, path, radius, byStroke);
    drawAffectedPortions(vi, byStroke, index, emphasize);
    if (withIndex)
      drawRangeIndex(firstPortionPoint(vi, byStroke, path.getPoint(0)), index);
  }

  void restoreRangeOrigin() {
    TTool::Application *app = TTool::getApplication();
    if (!app || !app->getCurrentFrame()) return;
    if (app->getCurrentFrame()->isEditingScene()) {
      if (app->getCurrentColumn())
        app->getCurrentColumn()->setColumnIndex(m_currCell.first);
      app->getCurrentFrame()->setFrame(m_currCell.second);
    } else
      app->getCurrentFrame()->setFid(m_veryFirstFrameId);
  }

  UndoHideLine *ensureUndo(const TVectorImageP &image) {
    if (m_undo) return m_undo;
    TXshSimpleLevel *level =
        TTool::getApplication()->getCurrentLevel()->getSimpleLevel();
    if (!level && m_rangeLevel) level = m_rangeLevel.getPointer();
    if (!level) return nullptr;

    const TFrameId fid =
        m_useExplicitUndoFid ? m_explicitUndoFid : m_tool.getCurrentFid();
    m_undo = new UndoHideLine(level, fid, image);
    return m_undo;
  }

  void commitUndo() {
    if (m_undo && !m_undo->empty()) {
      TUndoManager::manager()->add(m_undo);
    } else if (m_undo) {
      delete m_undo;
    }
    m_undo = nullptr;
  }

  void applyRangesToStroke(const TVectorImageP &vi, int strokeIndex,
                           const std::vector<DoublePair> &ranges,
                           THideLineMode mode, bool unhide) {
    if (ranges.empty()) return;
    UndoHideLine *undo = ensureUndo(vi);
    if (!undo) return;
    std::vector<THideLineSegment> oldSegs =
        vi->getHideLineSegments(strokeIndex);
    if (unhide) {
      vi->removeHideLineSegmentsDuringEdit(strokeIndex, ranges);
    } else {
      vi->appendHideLineSegmentsDuringEdit(strokeIndex, ranges, mode);
    }
    const auto &updated = vi->getHideLineSegments(strokeIndex);
    if (updated.size() == oldSegs.size() &&
        std::equal(updated.begin(), updated.end(), oldSegs.begin(),
                   [](const THideLineSegment &a, const THideLineSegment &b) {
                     return a.m_mode == b.m_mode && a.m_w0 == b.m_w0 &&
                            a.m_w1 == b.m_w1;
                   }))
      return;
    undo->addStrokeChange(strokeIndex, oldSegs, updated);
  }

  void applyRangesToStroke(const TVectorImageP &vi, int strokeIndex,
                           const std::vector<DoublePair> &ranges,
                           THideLineMode mode) {
    applyRangesToStroke(vi, strokeIndex, ranges, mode, false);
  }

  bool isUnhideMode() const { return m_unhide.getValue(); }

  bool isNormalType() const { return m_hideType.getValue() == NORMAL_HIDE; }

  bool isLassoMode() const { return isNormalType() && m_lasso.getValue(); }

  int livePairIndex() const {
    if (!hasPendingRange()) return 0;
    if (atRangeStart()) return m_rangeCtrl ? (int)m_startRangeGuides.size() : 0;
    return (int)m_endRangeGuides.size();
  }

  bool isFrameRangeType() const {
    return m_hideType.getValue() == NORMAL_HIDE ||
           m_hideType.getValue() == SEGMENT_HIDE ||
           m_hideType.getValue() == FREEHAND_HIDE;
  }

  TInbetween::TweenAlgorithm interpolationAlgorithm() const {
    if (m_interpolation.getValue() == EASE_IN_INTERPOLATION)
      return TInbetween::EaseInInterpolation;
    if (m_interpolation.getValue() == EASE_OUT_INTERPOLATION)
      return TInbetween::EaseOutInterpolation;
    if (m_interpolation.getValue() == EASE_IN_OUT_INTERPOLATION)
      return TInbetween::EaseInOutInterpolation;
    return TInbetween::LinearInterpolation;
  }

  void hideAtBrushUnlocked(const TVectorImageP &vi, const TPointD &pos,
                           double radius) {
    int colorStyle     = TTool::getApplication()->getCurrentLevelStyleIndex();
    THideLineMode mode = toHideLineMode(m_hideMode.getValue());

    TRectD circumscribedSquare(pos.x - radius, pos.y - radius, pos.x + radius,
                               pos.y + radius);
    if (!circumscribedSquare.overlaps(vi->getBBox())) return;
    ArtLayer::Filter artFilter(*vi);

    for (UINT i = 0; i < vi->getStrokeCount(); ++i) {
      if (!vi->inCurrentGroup(i) || !artFilter.isEditable(i)) continue;
      TStroke *stroke = vi->getStroke(i);
      if (m_selective.getValue() && stroke->getStyle() != colorStyle) continue;

      std::vector<DoublePair> ranges =
          computeBrushHiddenRanges(stroke, pos, radius);
      applyRangesToStroke(vi, i, ranges, mode, isUnhideMode());
    }
  }

  void hideAtBrush(const TVectorImageP &vi, const TPointD &pos) {
    if (!vi) return;
    QMutexLocker lock(vi->getMutex());
    hideAtBrushUnlocked(vi, pos, m_pointSize);
  }

  void hideAlongBrushPath(const TVectorImageP &vi, TStroke *path,
                          double radius) {
    if (!vi || !path) return;
    if (radius <= 0) radius = m_pointSize;

    QMutexLocker lock(vi->getMutex());
    const double length = path->getLength();
    if (length <= 1e-6) {
      hideAtBrushUnlocked(vi, path->getPoint(0), radius);
      return;
    }

    const double step = radius > 0 ? radius * 0.5 : 1.0;
    for (double len = 0; len < length; len += step)
      hideAtBrushUnlocked(vi, path->getPointAtLength(len), radius);
    hideAtBrushUnlocked(vi, path->getPointAtLength(length), radius);
  }

  void hideSegments(const TVectorImageP &vi, TStroke *lineStroke) {
    if (!vi || !lineStroke) return;

    int colorStyle = TTool::getApplication()->getCurrentLevelStyleIndex();
    std::vector<StrokeSegmentRanges> touched = computeSegmentTouchRanges(
        vi, lineStroke, m_selective.getValue(), colorStyle,
        m_tool.getPixelSize(),
        isUnhideMode() ? SegmentScope::Masked : SegmentScope::Source);
    if (touched.empty()) return;

    THideLineMode mode = toHideLineMode(m_hideMode.getValue());
    QMutexLocker lock(vi->getMutex());
    for (const StrokeSegmentRanges &item : touched)
      applyRangesToStroke(vi, item.strokeIndex, item.ranges, mode,
                          isUnhideMode());
  }

  void hideRegion(const TVectorImageP &vi, TStroke *boundaryStroke) {
    if (!vi || !boundaryStroke) return;

    int colorStyle = TTool::getApplication()->getCurrentLevelStyleIndex();
    std::vector<int> strokeIndices = findStrokesInClosedRegion(
        vi, boundaryStroke, m_selective.getValue(), colorStyle);
    if (strokeIndices.empty()) return;

    THideLineMode mode = toHideLineMode(m_hideMode.getValue());
    const std::vector<DoublePair> fullStrokeRange = {DoublePair(0.0, 1.0)};

    QMutexLocker lock(vi->getMutex());
    for (int index : strokeIndices)
      applyRangesToStroke(vi, index, fullStrokeRange, mode, isUnhideMode());
  }

  void hidePortions(const TVectorImageP &vi, TStroke *boundaryStroke) {
    if (!vi || !boundaryStroke) return;

    int colorStyle = TTool::getApplication()->getCurrentLevelStyleIndex();
    std::vector<StrokeSegmentRanges> touched = computeRegionPortionRanges(
        vi, boundaryStroke, m_selective.getValue(), colorStyle);
    if (touched.empty()) return;

    THideLineMode mode = toHideLineMode(m_hideMode.getValue());
    QMutexLocker lock(vi->getMutex());
    for (const StrokeSegmentRanges &item : touched)
      applyRangesToStroke(vi, item.strokeIndex, item.ranges, mode,
                          isUnhideMode());
  }

  void applyFrameRange(const TFrameId &lastFrameId,
                       FrameRangeOperation operation) {
    if (!m_rangeLevel || m_startRangeGuides.empty() ||
        m_startRangeGuides.size() != m_endRangeGuides.size())
      return;

    const auto samples = vectorEraserSamples(
        m_rangeLevel.getPointer(), m_rangeSheet.getPointer(), m_currCell.first,
        m_firstRangeRow, m_lastRangeRow, m_firstRangeFrameId, lastFrameId,
        interpolationAlgorithm());
    if (samples.empty()) return;

    const size_t pairCount = m_startRangeGuides.size();
    std::vector<TVectorImageP> firstGuides(pairCount);
    std::vector<TVectorImageP> lastGuides(pairCount);
    for (size_t p = 0; p < pairCount; ++p) {
      firstGuides[p] = new TVectorImage();
      lastGuides[p]  = new TVectorImage();
      firstGuides[p]->addStroke(new TStroke(*m_startRangeGuides[p]));
      lastGuides[p]->addStroke(new TStroke(*m_endRangeGuides[p]));
    }

    bool started = false;
    for (const auto &entry : samples) {
      const TFrameId &fid = entry.first;
      TVectorImageP image = m_rangeLevel->getFrame(fid, true);
      if (!image) continue;

      m_useExplicitUndoFid = true;
      m_explicitUndoFid    = fid;

      for (const double t : entry.second) {
        for (size_t p = 0; p < pairCount; ++p) {
          TStroke *guideStroke = nullptr;
          std::unique_ptr<TStroke> tapGuide;
          TVectorImageP tweenGuide;
          if (t <= 0.0) {
            guideStroke = firstGuides[p]->getStroke(0);
          } else if (t >= 1.0) {
            guideStroke = lastGuides[p]->getStroke(0);
          } else {
            TStroke *firstS = firstGuides[p]->getStroke(0);
            TStroke *lastS  = lastGuides[p]->getStroke(0);
            if (!firstS || !lastS) continue;
            if (operation == FrameRangeOperation::Segment)
              tapGuide = tweenSegmentTap(*firstS, *lastS, t);
            if (tapGuide)
              guideStroke = tapGuide.get();
            else if (firstS->getLength() < 1e-3 || lastS->getLength() < 1e-3)
              guideStroke = t < 0.5 ? firstS : lastS;
            else {
              tweenGuide  = TInbetween(firstGuides[p], lastGuides[p]).tween(t);
              guideStroke = tweenGuide ? tweenGuide->getStroke(0) : nullptr;
            }
          }
          if (!guideStroke) continue;

          if (operation == FrameRangeOperation::Segment)
            hideSegments(image, guideStroke);
          else if (operation == FrameRangeOperation::Region)
            hideRegion(image, guideStroke);
          else if (operation == FrameRangeOperation::Brush) {
            const double r0 = p < m_startRangeRadii.size()
                                  ? m_startRangeRadii[p]
                                  : m_pointSize;
            const double r1 =
                p < m_endRangeRadii.size() ? m_endRangeRadii[p] : m_pointSize;
            hideAlongBrushPath(image, guideStroke, r0 * (1.0 - t) + r1 * t);
          } else
            hidePortions(image, guideStroke);
        }
      }

      if (!m_undo || m_undo->empty()) {
        commitUndo();
        continue;
      }
      // Opening even an empty block would discard the redo stack.
      if (!started) {
        TUndoManager::manager()->beginBlock();
        started = true;
      }
      image->notifyHideLineFillChanged(m_undo->changedStrokeIndices());
      commitUndo();
      m_rangeLevel->setFrame(fid, image);
      m_rangeLevel->touchFrame(fid);
      m_tool.notifyImageChanged(fid, m_rangeLevel.getPointer());
    }

    m_useExplicitUndoFid = false;
    if (started) TUndoManager::manager()->endBlock();
    m_tool.invalidate();
  }

  void beginRangeGuides(TStroke *stroke, const TXshSimpleLevelP &level,
                        const TFrameId &fid, double radius) {
    resetFrameRange();
    m_startRangeGuides.push_back(new TStroke(*stroke));
    m_startRangeRadii.push_back(radius);
    m_firstRangeFrameId = fid;
    m_rangeLevel        = level;
    rememberRangeOrigin();
  }

  void handleFrameRange(TStroke *stroke, FrameRangeOperation operation,
                        bool shift, bool ctrl, double radius = 0) {
    if (!stroke) return;

    TTool::Application *application = TTool::getApplication();
    if (!application) return;

    TXshLevelHandle *levelHandle = application->getCurrentLevel();
    if (!levelHandle) {
      resetFrameRange();
      return;
    }
    TXshSimpleLevelP level = levelHandle->getSimpleLevel();
    if (!level) {
      resetFrameRange();
      return;
    }

    const TFrameId fid = m_tool.getCurrentFid();

    if (!hasPendingRange() || !sameRangeContext(level.getPointer())) {
      beginRangeGuides(stroke, level, fid, radius);
      m_tool.invalidate();
      return;
    }

    if (atRangeStart()) {
      if (ctrl) {
        m_startRangeGuides.push_back(new TStroke(*stroke));
        m_startRangeRadii.push_back(radius);
      } else
        beginRangeGuides(stroke, level, fid, radius);
      m_tool.invalidate();
      return;
    }

    const int row = m_rangeSheet ? m_tool.getFrame() : -1;
    if (!m_endRangeGuides.empty() &&
        (fid != m_lastRangeFrameId || row != m_lastRangeRow)) {
      deleteRangeGuides(m_endRangeGuides);
      m_endRangeRadii.clear();
    }

    m_lastRangeFrameId = fid;
    m_lastRangeRow     = row;
    m_endRangeGuides.push_back(new TStroke(*stroke));
    m_endRangeRadii.push_back(radius);

    if (m_endRangeGuides.size() == m_startRangeGuides.size()) {
      applyFrameRange(fid, operation);
      if (shift) {
        deleteRangeGuides(m_startRangeGuides);
        m_startRangeGuides.swap(m_endRangeGuides);
        m_startRangeRadii.swap(m_endRangeRadii);
        m_endRangeRadii.clear();
        m_firstRangeFrameId = fid;
        m_firstRangeRow     = row;
      } else {
        restoreRangeOrigin();
        resetFrameRange();
      }
    }
    m_tool.invalidate();
  }

  void startFreehandTrack(const TPointD &pos) {
    m_track.clear();
    m_firstPos = pos;
    m_track.add(TThickPoint(pos, m_thick),
                m_tool.getPixelSize() * m_tool.getPixelSize());
  }

  void dragFreehandTrack(const TPointD &pos) {
    m_track.add(TThickPoint(pos, m_thick),
                m_tool.getPixelSize() * m_tool.getPixelSize());
    m_tool.invalidate(m_track.getModifiedRegion());
  }

  void closeFreehandTrack() {
    if (m_track.isEmpty()) return;
    m_track.add(TThickPoint(m_firstPos, m_thick),
                m_tool.getPixelSize() * m_tool.getPixelSize());
    m_track.filterPoints();
  }

  TStroke *makeTrackStroke(bool closeLoop) {
    if (m_track.isEmpty()) return nullptr;
    if (closeLoop) closeFreehandTrack();

    double error =
        (30.0 / 11) * sqrt(m_tool.getPixelSize() * m_tool.getPixelSize());
    TStroke *stroke = m_track.makeStroke(error);
    if (stroke) stroke->setStyle(1);
    return stroke;
  }

  void finishEdit(const TVectorImageP &vi) {
    const bool changed = vi && m_undo && !m_undo->empty();
    // The artist may have switched cells during a live brush gesture.
    // Dirty the drawing that was actually edited, even on deactivation.
    TXshSimpleLevelP editedLevel;
    TFrameId editedFrame;
    if (changed) {
      editedLevel = m_undo->level();
      editedFrame = m_undo->frameId();
      vi->notifyHideLineFillChanged(m_undo->changedStrokeIndices());
    }
    commitUndo();
    m_track.clear();
    m_brushImage = TVectorImageP();
    if (editedLevel) {
      editedLevel->touchFrame(editedFrame);
      m_tool.notifyImageChanged(editedFrame, editedLevel.getPointer());
    }
    m_tool.invalidate();
  }

public:
  HideLineTool(TTool &owner, TPropertyGroup &properties, TEnumProperty &mode,
               TEnumProperty &type, TDoubleProperty &size,
               TBoolProperty &selective, TEnumProperty &frameRange)
      : m_tool(owner)
      , m_hideMode(mode)
      , m_hideType(type)
      , m_toolSize(size)
      , m_selective(selective)
      , m_interpolation(frameRange)
      , m_unhide("Unhide", false)
      , m_lasso("Lasso", false)
      , m_followInk("Follow Ink", false)
      , m_stroke(nullptr)
      , m_undo(nullptr)
      , m_currCell(-1, -1)
      , m_useExplicitUndoFid(false)
      , m_rangeCtrl(false)
      , m_active(false)
      , m_thick(1.0)
      , m_pointSize(-1)
      , m_distance2(0.0) {
    properties.bind(m_unhide);
    properties.bind(m_lasso);
    properties.bind(m_followInk);
    m_unhide.setId("Unhide");
    m_lasso.setId("Lasso");
    m_followInk.setId("FollowInk");
  }

  ~HideLineTool() override {
    resetFrameRange();
    delete m_stroke;
    delete m_undo;
  }

  bool onPropertyChanged(std::string propertyName) override {
    auto &prefs = m_tool.getName() == T_HideLine ? hidePrefs : erasePrefs;
    if (m_active && propertyName != m_toolSize.getName() &&
        propertyName != m_followInk.getName())
      onDeactivate();
    if (hasPendingRange() && propertyName != m_followInk.getName() &&
        (propertyName != m_interpolation.getName() || !useFrameRange()))
      resetFrameRange();
    // Presets and shortcuts may bypass the disabled combo entries.
    if (!isFrameRangeType()) m_hideType.setValue(SEGMENT_HIDE);

    prefs.size          = m_toolSize.getValue();
    prefs.type          = ::to_string(m_hideType.getValue());
    prefs.selective     = m_selective.getValue();
    prefs.unhide        = m_unhide.getValue();
    prefs.lasso         = m_lasso.getValue();
    prefs.followInk     = m_followInk.getValue();
    prefs.range         = useFrameRange();
    if (useFrameRange())
      prefs.interpolation = ::to_string(m_interpolation.getValue());
    updateBrushSize();
    m_tool.invalidate();
    return true;
  }

  void onActivate() override {
    loadMaskSettings();
    updateBrushSize();
    m_tool.invalidate();
  }

  void updateTranslation() override {
    m_lasso.setQStringName(tr("Lasso"));
    m_followInk.setQStringName(tr("Follow Ink"));
    m_hideMode.setQStringName(tr("Mode:"));
    m_hideMode.setItemUIName(INVISIBLE_MODE, tr("Invisible"));
    m_hideMode.setItemUIName(HIDDEN_MODE, tr("Hidden"));
    m_hideMode.setItemToolTip(INVISIBLE_MODE, tr("Fill-block"));
    m_hideMode.setItemToolTip(HIDDEN_MODE, tr("Fill-through"));
    m_unhide.setQStringName(tr("Unhide"));
  }

  void draw() override {
    updateBrushSize();
    m_rangeBalloons.clear();

    TVectorImageP vi = TImageP(TTool::getImage(false));

    if (useFrameRange() && hasPendingRange()) {
      const int nextIndex = (int)m_endRangeGuides.size();
      for (int i = 0; i < (int)m_startRangeGuides.size(); ++i) {
        const double radius =
            i < (int)m_startRangeRadii.size() ? m_startRangeRadii[i] : 0;
        drawPendingRangeOverlay(vi, m_startRangeGuides[i], radius, i,
                                i == nextIndex);
      }
      for (int i = 0; i < (int)m_endRangeGuides.size(); ++i) {
        const double radius =
            i < (int)m_endRangeRadii.size() ? m_endRangeRadii[i] : 0;
        drawPendingRangeOverlay(vi, m_endRangeGuides[i], radius, i, false);
      }
    }

    if (m_pointSize <= 0 && !isLassoMode()) return;

    double pixelSize2 = m_tool.getPixelSize() * m_tool.getPixelSize();
    m_thick           = pixelSize2 / 2.0;

    if (!vi) return;

    if (m_active && m_tool.getViewer()) {
      const bool hidden = m_hideMode.getValue() == HIDDEN_MODE;
      const auto label  = isUnhideMode()
                              ? tr("Unhide")
                              : (hidden ? tr("Hidden") : tr("Invisible"));
      const auto color  = isUnhideMode() ? TPixel32(120, 200, 255)
                                         : (hidden ? TPixel32(90, 230, 150)
                                                   : TPixel32(255, 182, 90));
      drawBalloon(m_mousePos, label.toStdString(), color, TPoint(24, -25),
                  m_tool.getPixelSize(), false, &m_rangeBalloons);
    }

    if (isNormalType()) {
      const int pairIndex = livePairIndex();
      if (isLassoMode()) {
        if (!m_track.isEmpty()) {
          tglColor(useFrameRange() ? rangeGuideColor(pairIndex)
                                   : TPixel32::Black);
          glPushMatrix();
          m_track.drawAllFragments();
          glPopMatrix();
        }
        return;
      }

      if (m_pointSize > 0) {
        if (useFrameRange())
          tglColor(rangeGuideColor(pairIndex));
        else
          tglColor(TPixel32(255, 0, 255));
        tglDrawCircle(m_brushPos, m_pointSize);
        if (useFrameRange()) drawRangeIndex(m_brushPos, pairIndex);
      }

      if (useFrameRange() && !m_track.isEmpty()) {
        TStroke *live = makeTrackStroke(false);
        if (live) {
          drawRangeBrushEffect(vi, *live, m_pointSize, pairIndex, false, false);
          delete live;
        }
      }
      return;
    }

    if (m_track.isEmpty()) return;
    if (useFrameRange() && isFrameRangeType()) {
      int colorIndex = 0;
      if (hasPendingRange()) {
        if (atRangeStart())
          colorIndex = m_rangeCtrl ? (int)m_startRangeGuides.size() : 0;
        else
          colorIndex = (int)m_endRangeGuides.size();
      }
      tglColor(rangeGuideColor(colorIndex));
    } else {
      tglColor(TPixel32::Black);
    }
    glPushMatrix();
    m_track.drawAllFragments();
    glPopMatrix();
    if (m_active && m_hideType.getValue() == SEGMENT_HIDE) {
      std::unique_ptr<TStroke> guide(makeTrackStroke(false));
      std::map<int, std::vector<DoublePair>> targets;
      collectSegmentPreviewRanges(vi, guide.get(), targets);
      drawAffectedPortions(vi, targets, livePairIndex(), true);
    }
  }

  void mouseMove(const TPointD &pos, const TMouseEvent &e) override {
    struct Locals {
      HideLineTool *m_this;

      void setValue(TDoubleProperty &prop, double value) {
        prop.setValue(value);
        m_this->onPropertyChanged(prop.getName());
        TTool::getApplication()->getCurrentTool()->notifyToolChanged();
      }

      void addValue(TDoubleProperty &prop, double add) {
        const TDoubleProperty::Range &range = prop.getRange();
        setValue(prop, tcrop(prop.getValue() + add, range.first, range.second));
      }
    } locals = {this};

    switch (e.getModifiersMask()) {
    case TMouseEvent::ALT_KEY: {
      const TPointD &diff = pos - m_mousePos;
      double add          = (fabs(diff.x) > fabs(diff.y)) ? diff.x : diff.y;
      locals.addValue(m_toolSize, add);
      break;
    }
    default:
      m_brushPos = pos;
      break;
    }

    m_oldMousePos = m_mousePos = pos;
    m_tool.invalidate();
  }

  void leftButtonDown(const TPointD &pos, const TMouseEvent &e) override {
    m_active    = true;
    m_rangeCtrl = e.isCtrlPressed();
    m_brushPos = m_mousePos = pos;

    if (isNormalType()) {
      m_oldMousePos = pos;
      m_distance2   = 0;
      if (isLassoMode() || useFrameRange()) {
        startFreehandTrack(pos);
        return;
      }
      m_brushImage = TImageP(TTool::getImage(true));
      if (m_brushImage) hideAtBrush(m_brushImage, pos);
      return;
    }

    startFreehandTrack(pos);
    if (m_hideType.getValue() == SEGMENT_HIDE) m_tool.invalidate();
  }

  void leftButtonDrag(const TPointD &pos, const TMouseEvent &) override {
    if (!m_active) return;
    m_brushPos = m_mousePos = pos;

    if (isNormalType()) {
      if (isLassoMode() || useFrameRange()) {
        dragFreehandTrack(pos);
        return;
      }
      m_distance2 += tdistance2(m_oldMousePos, pos);
      if (m_distance2 <
          minDistance2 * m_tool.getPixelSize() * m_tool.getPixelSize())
        return;
      m_distance2   = 0;
      m_oldMousePos = pos;
      if (m_brushImage) {
        hideAtBrush(m_brushImage, pos);
        m_tool.invalidate(m_brushImage->getBBox());
      }
      return;
    }

    dragFreehandTrack(pos);
    if (m_hideType.getValue() == SEGMENT_HIDE) m_tool.invalidate();
  }

  void leftButtonUp(const TPointD &pos, const TMouseEvent &e) override {
    if (!m_active) return;
    m_active   = false;
    m_brushPos = m_mousePos = pos;

    TVectorImageP vi = TImageP(TTool::getImage(true));
    if (!vi) {
      commitUndo();
      m_track.clear();
      m_tool.invalidate();
      return;
    }

    if (isNormalType()) {
      if (isLassoMode()) {
        if (m_stroke) delete m_stroke;
        m_stroke = makeTrackStroke(true);
        if (m_stroke && useFrameRange()) {
          handleFrameRange(m_stroke, FrameRangeOperation::Portion,
                           e.isShiftPressed(), e.isCtrlPressed());
          m_track.clear();
          m_tool.invalidate();
          return;
        }
        if (m_stroke) hidePortions(vi, m_stroke);
        finishEdit(vi);
        return;
      }

      if (useFrameRange()) {
        if (m_stroke) delete m_stroke;
        m_stroke = makeTrackStroke(false);
        if (!m_stroke) {
          std::vector<TThickPoint> points;
          points.push_back(TThickPoint(pos, 1));
          points.push_back(TThickPoint(pos, 1));
          m_stroke = new TStroke(points);
        }
        handleFrameRange(m_stroke, FrameRangeOperation::Brush,
                         e.isShiftPressed(), e.isCtrlPressed(), m_pointSize);
        m_track.clear();
        m_tool.invalidate();
        return;
      }
      finishEdit(vi);
      return;
    }

    if (m_hideType.getValue() == SEGMENT_HIDE) {
      if (m_stroke) delete m_stroke;
      dragFreehandTrack(pos);
      m_stroke = makeTrackStroke(false);

      if (m_stroke && useFrameRange() && isFrameRangeType()) {
        handleFrameRange(m_stroke, FrameRangeOperation::Segment,
                         e.isShiftPressed(), e.isCtrlPressed());
        m_track.clear();
        m_tool.invalidate();
        return;
      }

      if (m_stroke) hideSegments(vi, m_stroke);
      if (!m_undo) {
        m_track.clear();
        m_tool.invalidate();
        return;
      }
      finishEdit(vi);
      return;
    }

    if (m_hideType.getValue() == FREEHAND_HIDE) {
      if (m_stroke) delete m_stroke;
      m_stroke = makeTrackStroke(true);

      if (m_stroke && useFrameRange() && isFrameRangeType()) {
        handleFrameRange(m_stroke, FrameRangeOperation::Region,
                         e.isShiftPressed(), e.isCtrlPressed());
        m_track.clear();
        m_tool.invalidate();
        return;
      }

      if (m_stroke) hideRegion(vi, m_stroke);
      finishEdit(vi);
    }
  }

  void onImageChanged() override {
    if (m_active) onDeactivate();
    TTool::Application *app = TTool::getApplication();
    if (!app || !app->getCurrentLevel()) return;
    TXshSimpleLevel *level = app->getCurrentLevel()->getSimpleLevel();
    if (hasPendingRange() && !sameRangeContext(level)) resetFrameRange();
  }

  void onDeactivate() override {
    m_active = false;
    // Finish live Normal ink before switching modes. A guide or lasso still
    // awaiting release has no edits and can simply be discarded.
    if (m_brushImage) {
      TVectorImageP image = m_brushImage;
      finishEdit(image);
    }
    m_track.clear();
    resetFrameRange();
    if (m_stroke) {
      delete m_stroke;
      m_stroke = nullptr;
    }
    commitUndo();
    m_pointSize = -1;
    m_tool.invalidate();
  }
};

}  // namespace

// Resolve in gesture order before easing. A hold contributes one sample.
// A re-exposure after a gap or another drawing contributes a new sample.
VectorEraserSamples vectorEraserSamples(TXshSimpleLevel *level, TXsheet *sheet,
                                        int column, int firstRow, int lastRow,
                                        const TFrameId &firstFid,
                                        const TFrameId &lastFid,
                                        TInbetween::TweenAlgorithm algorithm) {
  if (!level) return {};
  std::vector<TFrameId> fids;
  if (sheet) {
    const int step = firstRow <= lastRow ? 1 : -1;
    bool held      = false;
    for (int row = firstRow;; row += step) {
      const auto &cell = sheet->getCell(row, column);
      if (cell.isEmpty() || cell.getSimpleLevel() != level) {
        held = false;
      } else {
        if (!held || fids.back() != cell.getFrameId())
          fids.push_back(cell.getFrameId());
        held = true;
      }
      if (row == lastRow) break;
    }
  } else {
    std::vector<TFrameId> all;
    level->getFids(all);
    const auto &low  = std::min(firstFid, lastFid);
    const auto &high = std::max(firstFid, lastFid);
    for (const auto &fid : all)
      if (fid >= low && fid <= high) fids.push_back(fid);
    if (firstFid > lastFid) std::reverse(fids.begin(), fids.end());
  }
  VectorEraserSamples samples;
  for (size_t i = 0; i < fids.size(); ++i) {
    const double t = fids.size() > 1 ? double(i) / (fids.size() - 1) : 0.5;
    samples[fids[i]].push_back(TInbetween::interpolation(t, algorithm));
  }
  return samples;
}

std::unique_ptr<VectorEraserMasks> makeVectorEraserMasks(
    TTool &owner, TPropertyGroup &properties, TEnumProperty &mode,
    TEnumProperty &type, TDoubleProperty &size, TBoolProperty &selective,
    TEnumProperty &frameRange) {
  return std::make_unique<HideLineTool>(owner, properties, mode, type, size,
                                        selective, frameRange);
}
