#include "vectoractioneditor.h"

#include "tools/tool.h"
#include "tools/artlayer.h"
#include "tools/vectorfillreview.h"
#include "drawutil.h"
#include "texception.h"
#include "tstroke.h"
#include "toonzqt/dvdialog.h"
#include "toonz/tcolumnhandle.h"
#include "toonz/tframehandle.h"
#include "toonz/tobjecthandle.h"
#include "toonz/txshcell.h"
#include "toonz/txsheet.h"
#include "toonz/tshapetween.h"
#include "toonz/txsheethandle.h"

#include <QCoreApplication>
#include <QKeyEvent>

namespace {

int editablePointCount(const TStroke &stroke) {
  return stroke.getControlPointCount() - (stroke.isSelfLoop() ? 1 : 0);
}

bool editableStroke(const TVectorImageP &source, const ArtLayer::Filter &filter,
                    int index) {
  return source && index >= 0 && index < int(source->getStrokeCount()) &&
         source->inCurrentGroup(index) && filter.isEditable(index);
}

TPointD arrowDelta(int key) {
  switch (key) {
  case Qt::Key_Left:
    return TPointD(-1, 0);
  case Qt::Key_Right:
    return TPointD(1, 0);
  case Qt::Key_Up:
    return TPointD(0, 1);
  case Qt::Key_Down:
    return TPointD(0, -1);
  default:
    return {};
  }
}

}  // namespace

bool VectorActionEditor::refresh(bool sourceChanged) {
  auto *app = TTool::getApplication();
  if (!app || !app->getCurrentFrame() || !app->getCurrentXsheet() ||
      !app->getCurrentColumn() || !app->getCurrentObject()) {
    reset();
    return false;
  }
  auto *frame     = app->getCurrentFrame();
  auto *xsheet    = app->getCurrentXsheet()->getXsheet();
  const int index = app->getCurrentColumn()->getColumnIndex();
  const int row   = frame->getFrame();
  if (!xsheet || index < 0 || row < 0 || frame->isEditingLevel() ||
      app->getCurrentObject()->isSpline()) {
    reset();
    return false;
  }

  auto *column       = xsheet->getColumn(index);
  auto *owner        = column ? column->getLevelColumn() : nullptr;
  const auto binding = owner ? owner->getVectorAction() : VectorActionBinding();
  // Groundzero's current (editable) column uses the raw cell. Time remapping
  // applies to other preview columns; action keys use the scene/output row.
  const auto cell = owner ? owner->getCell(row) : TXshCell();
  if (!binding.action || !binding.matches(cell) ||
      ShapeTweens::isActive(owner, row)) {
    reset();
    return false;
  }

  const TImageP image = cell.getImage(false);
  const TVectorImageP source(image);
  if (!sourceChanged && owner == m_column.getPointer() &&
      binding.revision == m_binding.revision && row == m_row &&
      source.getPointer() == m_source.getPointer()) {
    pruneSelection();
    if (m_dragging && !canKey()) clearGesture();
    return true;
  }

  ++m_contextGeneration;
  clearGesture();
  if (owner != m_column.getPointer() || binding.level != m_binding.level ||
      binding.fid != m_binding.fid || binding.path != m_binding.path ||
      !m_binding.action ||
      binding.action->topology != m_binding.action->topology) {
    m_selected.clear();
    m_hoveredStroke = -1;
  }
  m_column  = owner;
  m_binding = binding;
  m_row     = row;
  m_source = source;
  const auto indices = binding.action->strokeIndices(source);
  std::map<int, int> resolved;
  for (size_t i = 0; i < indices.size(); ++i)
    if (indices[i] >= 0) resolved.emplace(indices[i], int(i));
  if (resolved != m_actionSlots) {
    m_selected.clear();
    m_hoveredStroke = -1;
    m_actionSlots.swap(resolved);
  }
  if (!m_actionSlots.empty()) {
    m_pose = TVectorImageP(owner->vectorActionPose(cell, image, row));
  } else {
    m_pose = TVectorImageP();
    m_selected.clear();
    m_hoveredStroke = -1;
  }
  pruneSelection();
  return true;
}

void VectorActionEditor::pruneSelection() {
  if (!m_source || !m_pose) {
    m_selected.clear();
    m_hoveredStroke = -1;
    return;
  }
  const ArtLayer::Filter filter(*m_source);
  const auto selectedCount = m_selected.size();
  for (auto it = m_selected.begin(); it != m_selected.end();) {
    const auto [stroke, point] = *it;
    if (!editableStroke(m_source, filter, stroke) ||
        stroke >= int(m_pose->getStrokeCount()) || point < 0 ||
        point >= editablePointCount(*m_pose->getStroke(stroke)))
      it = m_selected.erase(it);
    else
      ++it;
  }
  if (selectedCount != m_selected.size()) clearGesture();
  if (!editableStroke(m_source, filter, m_hoveredStroke)) m_hoveredStroke = -1;
}

void VectorActionEditor::clearGesture() {
  if (m_dragPose && m_column) m_column->setVectorActionPreview(0, 0, TImageP());
  m_dragPose = TVectorImageP();
  m_dragging = false;
  m_selectionRegion.reset();
  m_transform.reset();
}

void VectorActionEditor::reset() {
  ++m_contextGeneration;
  clearGesture();
  m_column  = TXshLevelColumnP();
  m_actionSlots.clear();
  m_binding = VectorActionBinding();
  m_source  = TVectorImageP();
  m_pose    = TVectorImageP();
  m_selected.clear();
  m_row = m_hoveredStroke = -1;
}

std::optional<VectorActionEditor::Point> VectorActionEditor::hit(
    const TPointD &pos) const {
  if (!m_pose || !m_source) return {};
  const ArtLayer::Filter filter(*m_source);
  double best = sq(7 * m_tool.getPixelSize());
  std::optional<Point> nearest;
  for (UINT s = 0; s < m_pose->getStrokeCount(); ++s) {
    if (!m_actionSlots.count(int(s)) || !editableStroke(m_source, filter, int(s))) continue;
    const auto &stroke = *m_pose->getStroke(s);
    for (int i = 0; i < editablePointCount(stroke); ++i) {
      const double distance = norm2(stroke.getControlPoint(i) - pos);
      if (distance < best ||
          (nearest && distance == best && i % 2 == 0 && nearest->second % 2)) {
        nearest = Point(int(s), i);
        best    = distance;
      }
    }
  }
  return nearest;
}

void VectorActionEditor::mouseMove(const TPointD &pos) {
  m_hoveredStroke = -1;
  if (const auto point = hit(pos)) {
    m_hoveredStroke = point->first;
  } else if (m_pose && m_source) {
    const ArtLayer::Filter filter(*m_source);
    double best = sq(8 * m_tool.getPixelSize());
    for (UINT s = 0; s < m_pose->getStrokeCount(); ++s) {
      if (!m_actionSlots.count(int(s)) || !editableStroke(m_source, filter, int(s))) continue;
      double parameter, distance;
      if (m_pose->getStroke(s)->getNearestW(pos, parameter, distance) &&
          distance < best) {
        best            = distance;
        m_hoveredStroke = int(s);
      }
    }
  }
  m_tool.invalidate();
}

void VectorActionEditor::draw() {
  if (!m_pose || TTool::getApplication()->getCurrentFrame()->isPlaying())
    return;
  const auto &pose = m_dragPose ? m_dragPose : m_pose;
  std::set<int> strokes;
  if (m_hoveredStroke >= 0) strokes.insert(m_hoveredStroke);
  for (const auto &point : m_selected) strokes.insert(point.first);

  const double pixel = m_tool.getPixelSize();
  for (int s : strokes) {
    const auto &stroke = *pose->getStroke(s);
    tglColor(TPixel32(156, 130, 255));
    for (int i = 1; i < editablePointCount(stroke); i += 2) {
      tglDrawSegment(stroke.getControlPoint(i - 1), stroke.getControlPoint(i));
      tglDrawSegment(stroke.getControlPoint(i), stroke.getControlPoint(i + 1));
    }
    for (int i = 0; i < editablePointCount(stroke); ++i) {
      const auto point    = stroke.getControlPoint(i);
      const double radius = (i % 2 ? 3.0 : 4.5) * pixel;
      tglColor(m_selected.count({s, i}) ? TPixel32(109, 79, 230)
                                        : TPixel32::White);
      tglFillRect(point.x - radius, point.y - radius, point.x + radius,
                  point.y + radius);
    }
  }
  if (m_selectionRegion) {
    tglColor(TPixel32(123, 232, 229));
    m_selectionRegion->draw();
  } else if (canKey()) {
    if (const auto box = selectionBox(pose)) box->draw();
  }
}

std::optional<ActionPointSelectionBox> VectorActionEditor::selectionBox(
    const TVectorImageP &pose) const {
  if (m_selected.size() < 2) return {};
  std::vector<TPointD> points;
  points.reserve(m_selected.size());
  for (const auto &[stroke, index] : m_selected)
    points.push_back(pose->getStroke(stroke)->getControlPoint(index));
  return ActionPointSelectionBox(points, m_tool.getPixelSize());
}

bool VectorActionEditor::canKey() const {
  auto *app = TTool::getApplication();
  if (!app || !m_column || !m_pose || !m_binding.action ||
      !app->getCurrentFrame() || !app->getCurrentXsheet() ||
      !app->getCurrentColumn() || !app->getCurrentObject())
    return false;
  auto *frame      = app->getCurrentFrame();
  auto *xsheet     = app->getCurrentXsheet()->getXsheet();
  const int column = app->getCurrentColumn()->getColumnIndex();
  const auto cell  = m_column->getCell(m_row);
  const TImageP image = cell.getImage(false);
  const TVectorImageP source(image);
  return m_tool.isEnabled() && xsheet && column >= 0 &&
         xsheet->getColumn(column) == m_column.getPointer() &&
         !frame->isEditingLevel() && !app->getCurrentObject()->isSpline() &&
         frame->getFrame() == m_row && m_row >= m_binding.startRow &&
         !m_column->isLocked() && !frame->isPlaying() &&
         !ShapeTweens::isActive(m_column.getPointer(), m_row) &&
         m_column->getVectorAction().revision == m_binding.revision &&
         m_binding.matches(cell) &&
         source.getPointer() == m_source.getPointer() &&
         m_binding.action->matches(source);
}

void VectorActionEditor::press(const TPointD &pos, const TMouseEvent &event,
                               bool freehand) {
  if (!m_pose) return;
  clearGesture();
  m_press          = pos;
  m_addToSelection = event.isCtrlPressed() || event.isShiftPressed();
  const auto point = hit(pos);
  const auto box =
      canKey() && !event.isCtrlPressed() ? selectionBox(m_pose) : std::nullopt;
  if (box) m_transform = box->hit(pos);
  if (m_transform ||
      (!point && !m_addToSelection && box && box->contains(pos))) {
    m_dragging = true;
  } else if (!point) {
    m_selectionRegion.emplace(pos, freehand);
  } else if (m_addToSelection && m_selected.erase(*point)) {
    m_hoveredStroke = point->first;
  } else {
    if (!m_addToSelection && !m_selected.count(*point)) m_selected.clear();
    m_selected.insert(*point);
    m_hoveredStroke = point->first;
    m_dragging      = canKey();
  }
  m_tool.invalidate();
}

VectorAction::Offsets VectorActionEditor::movement(
    const TAffine &transform) const {
  VectorAction::Offsets offsets;
  if (transform.isIdentity()) return offsets;
  for (const auto &[stroke, index] : m_selected) {
    const auto &curve        = *m_pose->getStroke(stroke);
    const TPointD position   = curve.getControlPoint(index);
    const TPointD delta      = transform * position - position;
    offsets[{stroke, index}] = delta;
    if (index % 2) continue;

    const int count  = editablePointCount(curve);
    const int before = index == 0 && curve.isSelfLoop() ? count - 1 : index - 1;
    for (int handle : {before, index + 1}) {
      const Point handleId(stroke, handle);
      if (handle < 0 || handle >= count || m_selected.count(handleId)) continue;

      const int otherAnchor =
          handle == before ? handle - 1 : (handle + 1) % count;
      const TPointD handlePosition = curve.getControlPoint(handle);
      // Transform a shared handle with both selected anchors. At the boundary
      // of the selection, carry it half the distance of its moving anchor.
      const TPointD handleDelta =
          m_selected.count({stroke, otherAnchor})
              ? transform * handlePosition - handlePosition
              : delta * 0.5;
      if (handleDelta != TPointD()) offsets[handleId] = handleDelta;
    }
  }
  return offsets;
}

VectorAction::Offsets VectorActionEditor::dragOffsets(const TPointD &pos,
                                                      bool uniform) const {
  const TPointD delta = pos - m_press;
  return movement(m_transform ? m_transform->matrix(delta, uniform)
                              : TTranslation(delta));
}

void VectorActionEditor::drag(const TPointD &pos, bool uniform) {
  if (m_dragging) {
    if (!canKey()) {
      clearGesture();
      m_tool.invalidate();
      return;
    }
    m_dragPose = offsetVectorDrawing(m_pose, dragOffsets(pos, uniform));
    m_column->setVectorActionPreview(m_binding.revision, m_row, m_dragPose);
  } else if (m_selectionRegion) {
    m_selectionRegion->update(pos);
  }
  m_tool.invalidate();
}

void VectorActionEditor::commit(const VectorAction::Offsets &deltas) {
  if (deltas.empty() || !canKey()) return;
  auto *app = TTool::getApplication();
  const double time =
      vectorActionTime(m_column->getXsheet(), m_binding.startRow, m_row);
  auto action = std::make_shared<VectorAction>(*m_binding.action);
  VectorAction::Offsets keys;
  for (const auto &[point, offset] : deltas) {
    const auto slot = m_actionSlots.find(point.first);
    if (slot == m_actionSlots.end()) return;
    const Point key(slot->second, point.second);
    keys[key] = offset + action->sample(key, time);
  }
  try {
    action->setKeys(time, keys);
    if (m_reviewFills) {
      // Review detached poses. Rejecting or switching tools/frames leaves both
      // the source drawing and the action binding untouched.
      const auto column          = m_column;
      const auto revision        = m_binding.revision;
      const auto generation      = m_contextGeneration;
      const int row              = m_row;
      const TVectorImageP before = m_pose;
      const TVectorImageP after  = offsetVectorDrawing(before, deltas);
      if (!VectorFillReview::review({VectorFillReview::Entry(
              QString::number(row + 1), before, after)}) ||
          column.getPointer() != m_column.getPointer() || row != m_row ||
          revision != m_binding.revision || generation != m_contextGeneration ||
          !canKey())
        return;
    }
    auto binding   = m_binding;
    binding.action = std::move(action);
    changeVectorActionBinding(m_column.getPointer(), binding,
                              app->getCurrentScene(), app->getCurrentXsheet(),
                              QObject::tr("Key Vector Action Control Points"));
  } catch (const TException &error) {
    DVGui::warning(QString::fromStdWString(error.getMessage()));
  }
  refresh();
}

void VectorActionEditor::release(const TPointD &pos, bool uniform) {
  if (m_selectionRegion && m_pose && m_source) {
    m_selectionRegion->update(pos);
    if (!m_addToSelection) m_selected.clear();
    const ArtLayer::Filter filter(*m_source);
    for (UINT s = 0; s < m_pose->getStrokeCount(); ++s) {
      if (!m_actionSlots.count(int(s)) || !editableStroke(m_source, filter, int(s))) continue;
      const auto &stroke = *m_pose->getStroke(s);
      for (int i = 0; i < editablePointCount(stroke); i += 2)
        if (m_selectionRegion->contains(stroke.getControlPoint(i)))
          m_selected.emplace(s, i);
    }
  }
  const auto offsets =
      m_dragging ? dragOffsets(pos, uniform) : VectorAction::Offsets();
  clearGesture();
  commit(offsets);
  m_tool.invalidate();
}

bool VectorActionEditor::acceptsKey(const QKeyEvent &event) const {
  if (event.key() == Qt::Key_Escape)
    return m_dragging || bool(m_selectionRegion);
  return !m_selected.empty() && canKey() &&
         event.modifiers() == Qt::NoModifier &&
         arrowDelta(event.key()) != TPointD();
}

bool VectorActionEditor::keyDown(const QKeyEvent &event) {
  if (!acceptsKey(event)) return false;
  if (event.key() == Qt::Key_Escape)
    clearGesture();
  else
    commit(movement(TTranslation(arrowDelta(event.key()))));
  m_tool.invalidate();
  return true;
}
