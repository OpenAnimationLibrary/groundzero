#include "functioneditorvectoraction.h"

#include "floatingpanelcommand.h"
#include "pane.h"
#include "tapp.h"
#include "texception.h"
#include "toonz/tframehandle.h"
#include "toonz/txshcell.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/vectoraction.h"
#include "toonzqt/dvdialog.h"
#include "toonzqt/functionkeytrack.h"
#include "toonzqt/functionviewer.h"

#include <cmath>
#include <limits>
#include <memory>

namespace {

bool validFrame(double frame) {
  return std::isfinite(frame) && frame >= 0 &&
         frame < (std::numeric_limits<int>::max)();
}

QString sourceId(const void *owner, qlonglong id) {
  return QString::number(quintptr(owner), 16) + ':' + QString::number(id);
}

class VectorActionKeyTrack final : public FunctionKeyTrack {
  TXshLevelColumnP m_column;
  TXshCell m_cell;
  VectorAction::Point m_point;
  TFilePath m_actionPath;
  std::vector<int> m_topology;

  VectorActionBinding binding() const {
    auto *xsheet    = TApp::instance()->getCurrentXsheet()->getXsheet();
    const int index = m_column->getIndex();
    if (!xsheet || m_column->getXsheet() != xsheet || index < 0 ||
        xsheet->getColumn(index) != m_column.getPointer())
      return {};
    auto current = m_column->getVectorAction();
    return current.matches(m_cell) && current.path == m_actionPath &&
                   current.action->topology == m_topology
               ? current
               : VectorActionBinding{};
  }

public:
  VectorActionKeyTrack(TXshLevelColumn *column,
                       const VectorActionBinding &binding,
                       VectorAction::Point point)
      : m_column(column)
      , m_cell(binding.level, binding.fid)
      , m_point(point)
      , m_actionPath(binding.path)
      , m_topology(binding.action->topology) {}

  Snapshot read() const override {
    Snapshot result;
    const auto current = binding();
    result.available   = bool(current.action);
    if (!current.action) return result;
    const auto channel = current.action->channels.find(m_point);
    if (channel == current.action->channels.end()) return result;
    auto *xsheet = m_column->getXsheet();
    for (const auto &[seconds, point] : channel->second) {
      double frame = vectorActionFrame(xsheet, current.startRow, seconds);
      if (!validFrame(frame)) continue;
      const double integer = std::round(frame);
      if (vectorActionTime(xsheet, current.startRow, integer) == seconds)
        frame = integer;
      result.keys.emplace(frame, Value{point.x, point.y, 0, 0});
    }
    return result;
  }

  std::optional<double> valueAt(int component, double frame) const override {
    if (component < 0 || component > 1 || !std::isfinite(frame)) return {};
    const auto current = binding();
    if (!current.action) return {};
    // The attached Action has no effect before its start row. Elsewhere the
    // graph samples the same linear offsets as the renderer, including holds
    // beyond the last stored key.
    if (frame < current.startRow) return 0.0;
    const auto point = current.action->sample(
        m_point,
        vectorActionTime(m_column->getXsheet(), current.startRow, frame));
    return component == 0 ? point.x : point.y;
  }

  void addInterpolationActions(QMenu &, double) const override {
    // Vector Action channels currently store linear keys only. Palette timing
    // and color-space interpolation remain owned by the palette track.
  }

  bool canEdit() const override {
    return !TApp::instance()->getCurrentFrame()->isPlaying() &&
           !m_column->isLocked() && bool(binding().action);
  }

  bool edit(int component, const std::vector<Edit> &edits) override {
    if (!canEdit() || edits.empty() || component < 0 || component > 1)
      return false;
    auto current       = binding();
    auto action        = std::make_shared<VectorAction>(*current.action);
    const auto channel = action->channels.find(m_point);
    const auto before = channel == action->channels.end() ? VectorAction::Keys()
                                                          : channel->second;
    auto after        = before;
    const auto time   = [&](double frame) {
      return vectorActionTime(m_column->getXsheet(), current.startRow, frame);
    };

    // Vacate the whole selection before inserting destinations, so adjacent
    // grouped keys can move without colliding with their original positions.
    for (const auto &edit : edits) {
      if ((!edit.from && !edit.to) ||
          (edit.from &&
           (!validFrame(*edit.from) || *edit.from < current.startRow)) ||
          (edit.to && (!validFrame(*edit.to) || *edit.to < current.startRow)) ||
          (edit.value && !std::isfinite(*edit.value)))
        return false;
      if (edit.from && after.erase(time(*edit.from)) != 1) return false;
    }
    for (const auto &edit : edits) {
      if (!edit.to) continue;
      const double seconds = time(*edit.to);
      if (after.count(seconds)) return false;
      auto value = edit.from ? before.at(time(*edit.from))
                             : action->sample(m_point, seconds);
      if (edit.value) (component == 0 ? value.x : value.y) = *edit.value;
      after.emplace(seconds, value);
    }
    if (after == before) return false;
    try {
      action->replaceKeys(m_point, std::move(after));
    } catch (const TException &error) {
      DVGui::warning(QString::fromStdWString(error.getMessage()));
      return false;
    }
    current.action = std::move(action);
    auto *app      = TApp::instance();
    changeVectorActionBinding(m_column.getPointer(), current,
                              app->getCurrentScene(), app->getCurrentXsheet(),
                              QObject::tr("Edit Vector Action Keys"));
    return true;
  }
};

}  // namespace

void showVectorActionInFunctionEditor(TXshLevelColumn *column,
                                      std::pair<int, int> point) {
  if (!column) return;
  const auto binding = column->getVectorAction();
  if (!binding.action || !binding.action->channels.count(point)) return;
  auto *panel = OpenFloatingPanel::getOrOpenFloatingPanel("FunctionEditor");
  auto *editor =
      panel ? qobject_cast<FunctionViewer *>(panel->widget()) : nullptr;
  if (!editor) return;
  const QString label =
      QObject::tr("%1 · Column %2 · Stroke %3, Point %4")
          .arg(QString::fromStdWString(binding.level->getName()))
          .arg(column->getIndex() + 1)
          .arg(point.first + 1)
          .arg(point.second + 1);
  const auto id =
      sourceId(column, point.first) + ':' + QString::number(point.second) +
      ':' + sourceId(binding.level.getPointer(), binding.fid.getNumber()) +
      ':' + binding.fid.getLetter();
  editor->showKeyTrack(
      "vectorAction:" + id + ":" + binding.path.getQString(),
       QObject::tr("Actions"), label,
      {QObject::tr("X Offset"), QObject::tr("Y Offset")},
      std::make_shared<VectorActionKeyTrack>(column, binding, point));
}
