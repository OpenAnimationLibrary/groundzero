

#include "tools/vectoreraserbuilder.h"

#include "tmathutil.h"
#include "tregion.h"
#include "tstroke.h"

#include <QMutexLocker>

#include <cassert>
#include <cmath>
#include <exception>
#include <utility>

namespace {

const double minDistance2 = 16.0;  // 4 pixels

}  // namespace

//-----------------------------------------------------------------------------

void VectorEraser::Gesture::start(const TVectorImageP& vi, const TPointD& pos,
                                  double pixelSize) {
  UINT size = vi->getStrokeCount();
  m_indexes.resize(size);
  for (UINT i = 0; i < size; i++) m_indexes[i] = i;

  m_oldPosition = pos;
  m_distance2   = minDistance2 * pixelSize * pixelSize;
}

//-----------------------------------------------------------------------------

VectorEraser::Gesture::Result VectorEraser::Gesture::erase(
    const TVectorImageP& vi, const TPointD& pos, double pointSize,
    double pixelSize, const Options& options, Record& record,
    QString& problem) {
  m_distance2 += tdistance2(m_oldPosition, pos);
  if (m_distance2 < minDistance2 * pixelSize * pixelSize) return Throttled;
  m_distance2   = 0;
  m_oldPosition = pos;
  const TRectD outer(pos.x - pointSize, pos.y - pointSize, pos.x + pointSize,
                     pos.y + pointSize);
  if (!outer.overlaps(vi->getBBox())) return Erased;
  const double innerRadius = pointSize * M_SQRT1_2;
  const TRectD inner(pos.x - innerRadius, pos.y - innerRadius,
                     pos.x + innerRadius, pos.y + innerRadius);
  const double radius2 = sq(pointSize);
  const int style      = options.styleId;
  struct Edit {
    int index;
    std::vector<DoublePair> ranges;
  };
  std::vector<Edit> edits;
  QMutexLocker lock(vi->getMutex());
  const ArtLayer::Filter filter(*vi, options.artTarget);
  // Plan the whole sample before deleting even a fully covered stroke. A
  // later closed-stroke split may exceed the native opacity-envelope limit.
  try {
    for (int i = 0; i < vi->getStrokeCount(); ++i) {
      const TStroke* stroke = vi->getStroke(i);
      if (!vi->inCurrentGroup(i) || !filter.isEditable(i) ||
          (options.selective && stroke->getStyle() != style) ||
          !outer.overlaps(stroke->getBBox()))
        continue;
      if (inner.contains(stroke->getBBox())) {
        edits.push_back({i, {}});
        continue;
      }
      std::vector<double> intersections;
      intersect(*stroke, pos, pointSize, intersections);
      if (intersections.empty()) {
        if (tdistance2(stroke->getPoint(0), pos) < radius2 &&
            tdistance2(stroke->getPoint(1), pos) < radius2)
          edits.push_back({i, {}});
        continue;
      }
      if ((stroke->isSelfLoop() && (intersections.size() & 1)) ||
          (intersections.size() == 2 && intersections[0] == intersections[1]))
        continue;
      std::vector<DoublePair> ranges;
      if (intersections.size() == 1) {
        const double cut = intersections.front();
        if (tdistance2(stroke->getPoint(0), pos) < radius2) {
          if (cut < 1.) ranges.emplace_back(cut, 1.);
        } else if (cut > 0.)
          ranges.emplace_back(0., cut);
      } else {
        if (tdistance2(stroke->getPoint(0), pos) > radius2) {
          if (intersections.front() == 0.)
            intersections.erase(intersections.begin());
          else
            intersections.insert(intersections.begin(), 0.);
        }
        if (!intersections.empty() && intersections.back() != 1.)
          intersections.push_back(1.);
        for (size_t j = 0; j + 1 < intersections.size(); j += 2)
          if (intersections[j] < intersections[j + 1])
            ranges.emplace_back(intersections[j], intersections[j + 1]);
      }
      if (!ranges.empty()) vi->validateStrokeSplit(i, ranges);
      edits.push_back({i, std::move(ranges)});
    }
  } catch (const std::exception& error) {
    problem = QString::fromUtf8(error.what());
    return Refused;
  }
  // Descending indices keep the original index map valid throughout commit.
  for (auto edit = edits.rbegin(); edit != edits.rend(); ++edit) {
    const int i = edit->index;
    if (m_indexes[i] != -1) record.oldStroke(m_indexes[i], vi->getVIStroke(i));
    if (edit->ranges.empty()) {
      vi->removeStrokes(std::vector<int>{i}, true, true);
      m_indexes.erase(m_indexes.begin() + i);
    } else {
      const int oldCount = vi->getStrokeCount();
      vi->splitStroke(i, edit->ranges);
      const int added = vi->getStrokeCount() - oldCount + 1;
      m_indexes[i]    = -1;
      m_indexes.insert(m_indexes.begin() + i, added - 1, -1);
    }
  }
  return Erased;
}

//-----------------------------------------------------------------------------

void VectorEraser::Gesture::finish(const TVectorImageP& vi, Record& record) {
  UINT size = m_indexes.size();

  assert(size == vi->getStrokeCount());
  UINT i = 0;
  for (; i < size; i++) {
    if (m_indexes[i] == -1) record.newStroke(i, vi->getVIStroke(i));
  }
}

//-----------------------------------------------------------------------------

void VectorEraser::eraseRect(const TVectorImageP& vi, const TRectD& rect,
                             bool invert, const Options& options,
                             Record& record) {
  int i     = 0;
  int index = options.styleId;
  std::vector<int> eraseStrokes;

  ArtLayer::Filter artFilter(*vi, options.artTarget);
  for (i = 0; i < (int)vi->getStrokeCount(); i++) {
    if (!vi->inCurrentGroup(i)) continue;
    TStroke* stroke = vi->getStroke(i);
    if (!artFilter.isEditable(i)) continue;
    if (!invert) {
      if ((!options.selective || stroke->getStyle() == index) &&
          rect.contains(stroke->getBBox())) {
        record.oldStroke(i, vi->getVIStroke(i));
        eraseStrokes.push_back(i);
      }
    } else {
      if ((!options.selective || stroke->getStyle() == index) &&
          !rect.contains(stroke->getBBox())) {
        record.oldStroke(i, vi->getVIStroke(i));
        eraseStrokes.push_back(i);
      }
    }
  }
  for (i = (int)eraseStrokes.size() - 1; i >= 0; i--)
    vi->deleteStroke(eraseStrokes[i]);
}

//-----------------------------------------------------------------------------

void VectorEraser::eraseArea(const TVectorImageP& vi, const TStroke& stroke,
                             bool invert, const Options& options,
                             Record& record) {
  TVectorImage eraseImg;
  TStroke* eraseStroke = new TStroke(stroke);
  eraseImg.addStroke(eraseStroke);
  eraseImg.findRegions();
  int strokeIndex, regionIndex, colorStyle;
  colorStyle = options.styleId;
  std::vector<int> eraseStrokes;

  ArtLayer::Filter artFilter(*vi, options.artTarget);
  if (!invert) {
    for (strokeIndex = 0; strokeIndex < (int)vi->getStrokeCount();
         strokeIndex++) {
      if (!vi->inCurrentGroup(strokeIndex)) continue;
      TStroke* currentStroke = vi->getStroke(strokeIndex);
      if (!artFilter.isEditable(strokeIndex)) continue;
      for (regionIndex = 0; regionIndex < (int)eraseImg.getRegionCount();
           regionIndex++) {
        TRegion* region = eraseImg.getRegion(regionIndex);
        if ((!options.selective ||
             (options.selective && currentStroke->getStyle() == colorStyle)) &&
            region->contains(*currentStroke, true)) {
          eraseStrokes.push_back(strokeIndex);
          record.oldStroke(strokeIndex, vi->getVIStroke(strokeIndex));
        }
      }
    }
  } else {
    for (strokeIndex = 0; strokeIndex < (int)vi->getStrokeCount();
         strokeIndex++) {
      TStroke* currentStroke = vi->getStroke(strokeIndex);
      if (!artFilter.isEditable(strokeIndex)) continue;
      bool eraseIt = false;
      for (regionIndex = 0; regionIndex < (int)eraseImg.getRegionCount();
           regionIndex++) {
        TRegion* region = eraseImg.getRegion(regionIndex);
        if (!options.selective ||
            (options.selective && currentStroke->getStyle() == colorStyle))
          eraseIt = true;
        if (region->contains(*currentStroke, true)) {
          eraseIt = false;
          break;
        }
      }
      if (eraseIt) {
        record.oldStroke(strokeIndex, vi->getVIStroke(strokeIndex));
        eraseStrokes.push_back(strokeIndex);
      }
    }
  }
  int i;
  for (i = (int)eraseStrokes.size() - 1; i >= 0; i--)
    vi->deleteStroke(eraseStrokes[i]);
}
