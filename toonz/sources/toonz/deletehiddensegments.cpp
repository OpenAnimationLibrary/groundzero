#include "menubarcommandids.h"
#include "toonzqt/menubarcommand.h"
#include "toonzqt/dvdialog.h"
#include "tools/strokeselection.h"
#include "tools/toolhandle.h"
#include "tools/toolutils.h"
#include "tools/artlayer.h"
#include "tools/vectoreraserbuilder.h"
#include "toonz/tframehandle.h"
#include "toonz/txshlevelhandle.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshleveltypes.h"
#include "tthreadmessage.h"
#include "tstroke.h"
#include "tpalette.h"
#include "../tnztools/vectorsegmentdeletion.h"
#include "../tnztools/vectorhiddencuts.h"

#include <QApplication>
#include <QMessageBox>
#include <QPushButton>
#include <QMutexLocker>
#include <QObject>
#include <cmath>
#include <memory>
#include <stdexcept>

namespace {
QString commandName() { return QObject::tr("Delete Hidden Segments"); }

// Splitting changes edge IDs and can reorder regions. Match painted contours
// and their holes in drawing coordinates, independent of the stroke indices.
struct Contour {
  int style, depth;
  TRectD bounds;
  double length;
  std::vector<double> crossings;
};

using Paint = std::vector<Contour>;
void collectPaint(TRegion *region, int depth, Paint &out) {
  const int style = region->getStyle();
  if (style || depth) {
    double length = 0;
    for (UINT i = 0; i < region->getEdgeCount(); ++i) {
      auto *edge = region->getEdge(i);
      if (!edge->m_s) throw std::runtime_error("Missing fill boundary.");
      length += edge->m_s->getLength(std::min(edge->m_w0, edge->m_w1),
                                     std::max(edge->m_w0, edge->m_w1));
    }
    Contour contour{style, depth, region->getBBox(), length, {}};
    const auto &box = contour.bounds;
    for (int row = 0; row < 16; ++row) {
      std::vector<double> xs;
      region->computeScanlineIntersections(
          box.y0 + (box.y1 - box.y0) * (row + 0.5) / 16, xs);
      std::sort(xs.begin(), xs.end());
      contour.crossings.push_back(double(xs.size()));
      contour.crossings.insert(contour.crossings.end(), xs.begin(), xs.end());
    }
    out.push_back(std::move(contour));
  }
  for (UINT i = 0; i < region->getSubregionCount(); ++i)
    collectPaint(region->getSubregion(i), depth + (style || depth), out);
}

Paint paint(const TVectorImageP &image) {
  Paint result;
  image->findRegions();
  for (UINT i = 0; i < image->getRegionCount(); ++i)
    collectPaint(image->getRegion(i), 0, result);
  return result;
}

bool samePaint(const Paint &before, Paint after) {
  if (before.size() != after.size()) return false;
  for (const auto &a : before) {
    auto match = std::find_if(after.begin(), after.end(), [&](const Contour &b) {
      return a.style == b.style && a.depth == b.depth &&
             std::abs(a.bounds.x0 - b.bounds.x0) < 1e-4 &&
             std::abs(a.bounds.y0 - b.bounds.y0) < 1e-4 &&
             std::abs(a.bounds.x1 - b.bounds.x1) < 1e-4 &&
             std::abs(a.bounds.y1 - b.bounds.y1) < 1e-4 &&
             std::abs(a.length - b.length) < 1e-4 * (1 + a.length) &&
             std::equal(a.crossings.begin(), a.crossings.end(),
                        b.crossings.begin(), b.crossings.end(),
                        [](double x, double y) { return std::abs(x - y) < 1e-4; });
    });
    if (match == after.end()) return false;
    if (match != after.end() - 1) *match = std::move(after.back());
    after.pop_back();
  }
  return true;
}

double invisibleLength(const TVectorImageP &image) {
  double length = 0;
  for (UINT i = 0; i < image->getStrokeCount(); ++i)
    for (const auto &mask : image->getHideLineSegments(i))
      if (mask.m_mode == THideLineMode::Invisible)
        length += image->getStroke(i)->getLength(mask.m_w0, mask.m_w1);
  return length;
}

// Install the verified drawing as a unit. Keep both history snapshots
// detached from subsequent edits and use the level's current palette.
class CleanupUndo final : public TUndo {
  TXshSimpleLevelP m_level;
  TFrameId m_fid;
  TVectorImageP m_before, m_after;

  void install(const TVectorImageP &snapshot) const {
    auto *app = TTool::getApplication();
    TVectorImageP image = snapshot->cloneWithGroupContext();
    image->setPalette(m_level->getPalette());
    auto *selection = dynamic_cast<StrokeSelection *>(TSelection::getCurrent());
    TVectorImageP old = m_level->getFrame(m_fid, false);
    m_level->setFrame(m_fid, image);
    if (selection && old && selection->getImage() == old) {
      selection->selectNone();
      selection->setImage(image);
      selection->notifyView();
    }
    m_level->touchFrame(m_fid);
    app->getCurrentXsheet()->notifyXsheetChanged();
    app->getCurrentTool()->getTool()->notifyImageChanged(m_fid, m_level.getPointer());
  }

public:
  CleanupUndo(TXshSimpleLevel *level, const TFrameId &fid,
              const TVectorImageP &before, const TVectorImageP &after)
      : m_level(level), m_fid(fid), m_before(before), m_after(after) {}
  void undo() const override { install(m_before); }
  void redo() const override { install(m_after); }
  QString getHistoryString() override { return commandName(); }
  int getSize() const override {
    int bytes = sizeof(*this);
    for (const auto &image : {m_before, m_after})
      for (UINT i = 0; i < image->getStrokeCount(); ++i)
        bytes += sizeof(TStroke) +
                 image->getStroke(i)->getControlPointCount() * sizeof(TThickPoint);
    return bytes;
  }
};

bool confirmCleanup(bool selected, int count) {
  QMessageBox box(QMessageBox::Warning, commandName(),
                  selected ? QObject::tr("Delete hidden segments from the selected strokes?")
                           : QObject::tr("Delete hidden segments from the current drawing?"),
                  QMessageBox::Cancel, QApplication::activeWindow());
  box.setInformativeText(QObject::tr(
      "Affected strokes: %1. Invisible segments will be kept.\n"
      "Unhide cannot restore deleted geometry. Use Undo to recover it.")
                             .arg(count));
  auto *remove = box.addButton(QObject::tr("Delete"), QMessageBox::DestructiveRole);
  box.setDefaultButton(QMessageBox::Cancel);
  box.setEscapeButton(QMessageBox::Cancel);
  box.exec();
  return box.clickedButton() == remove;
}

class DeleteHiddenSegments final : public MenuItemHandler {
public:
  DeleteHiddenSegments() : MenuItemHandler(MI_DeleteHiddenSegments) {}
  void execute() override {
    auto *app = TTool::getApplication();
    auto *tool = app->getCurrentTool()->getTool();
    auto *level = app->getCurrentLevel()->getSimpleLevel();
    if (!tool || !level || level->getType() != PLI_XSHLEVEL ||
        app->getCurrentFrame()->isPlaying() || TTool::isShapeTweenCell())
      return;
    auto *current = TSelection::getCurrent();
    auto *selection = dynamic_cast<StrokeSelection *>(current);
    if (current && !selection && !current->isEmpty()) return;
    const TFrameId fid = tool->getCurrentFid();
    TVectorImageP image = TTool::getImage(false);
    if (!image) return;
    TVectorImageP frame = level->getFrame(fid, false);
    if (frame != image || !StrokeSelection().isEditable()) return;
    const bool selected = selection && !selection->isEmpty();
    if (selected && selection->getImage() != image) return;

    try {
      auto collect = [&]() {
        std::vector<ToolUtils::StrokeSegmentRanges> plan;
        ArtLayer::Filter filter(*image);
        for (int i = 0; i < int(image->getStrokeCount()); ++i) {
          if ((selected && !selection->isSelected(i)) || !filter.isEditable(i) ||
              (image->isInsideGroup() && !image->isEnteredGroupStroke(i)))
            continue;
          auto cuts = VectorSegment::hiddenCuts(image->getHideLineSegments(i),
                                                THideLineMode::Hidden);
          if (!cuts.empty()) plan.push_back({i, std::move(cuts)});
        }
        return plan;
      };
      std::vector<ToolUtils::StrokeSegmentRanges> plan;
      {
        QMutexLocker lock(image->getMutex());
        plan = collect();
      }
      if (plan.empty() || !confirmCleanup(selected, int(plan.size()))) return;

      // The modal dialog runs an event loop. Never use a stale target or
      // broaden a selected operation to the whole drawing after it closes.
      if (app->getCurrentTool()->getTool() != tool ||
          app->getCurrentLevel()->getSimpleLevel() != level ||
          app->getCurrentFrame()->isPlaying() || TTool::isShapeTweenCell() ||
          tool->getCurrentFid() != fid || TSelection::getCurrent() != current ||
          TTool::getImage(false) != image.getPointer() ||
          !StrokeSelection().isEditable() ||
          (selection && (selected != !selection->isEmpty() ||
                         (selected && selection->getImage() != image))))
        return;
      TVectorImageP before;
      {
        QMutexLocker lock(image->getMutex());
        const auto fresh = collect();
        if (fresh.size() != plan.size()) return;
        for (std::size_t i = 0; i < plan.size(); ++i)
          if (fresh[i].strokeIndex != plan[i].strokeIndex ||
              fresh[i].ranges != plan[i].ranges)
            return;
        before = image->cloneWithGroupContext();
      }
      const Paint original = paint(before);
      TVectorImageP after = before->cloneWithGroupContext();
      VectorSegment::prepare(after, plan);
      VectorSegment::apply(after, plan, static_cast<VectorEraser::Record *>(nullptr));
      if (!samePaint(original, paint(after)) ||
          std::abs(invisibleLength(before) - invisibleLength(after)) > 1e-4) {
        DVGui::warning(QObject::tr("Cleanup could change a fill or an invisible "
                                   "boundary. The drawing was left unchanged."));
        return;
      }
      auto undo = std::make_unique<CleanupUndo>(level, fid, before, after);
      undo->redo();
      TUndoManager::manager()->add(undo.release());
    } catch (const std::exception &error) {
      DVGui::warning(QString::fromUtf8(error.what()));
    }
  }
} deleteHiddenSegments;
}  // namespace
