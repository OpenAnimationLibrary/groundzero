#include "functioneditortracks.h"

#include "amaction.h"
#include "amactionmenu.h"
#include "vectoractionmenu.h"
#include "texception.h"
#include "floatingpanelcommand.h"
#include "pane.h"
#include "tapp.h"
#include "tsimplecolorstyles.h"
#include "toonz/amlevelrender.h"
#include "toonz/levelset.h"
#include "toonz/palettecontroller.h"
#include "toonz/tpalettehandle.h"
#include "toonz/tframehandle.h"
#include "toonz/toonzscene.h"
#include "toonz/tscenehandle.h"
#include "toonz/txshamlevel.h"
#include "toonz/txshcell.h"
#include "toonz/vectoraction.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshlevelhandle.h"
#include "toonz/txshsimplelevel.h"
#include "toonzqt/dvdialog.h"
#include "toonzqt/functionkeytrack.h"
#include "toonzqt/functionviewer.h"
#include "tundo.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

FunctionViewer *openEditor() {
  auto *panel = OpenFloatingPanel::getOrOpenFloatingPanel("FunctionEditor");
  return panel ? qobject_cast<FunctionViewer *>(panel->widget()) : nullptr;
}

QString sourceId(const void *owner, qlonglong id) {
  return QString::number(quintptr(owner), 16) + ':' + QString::number(id);
}

bool validFrame(double frame) {
  return std::isfinite(frame) && frame >= 0 &&
         frame < (std::numeric_limits<int>::max)();
}

// Prepare all removals before inserting any destinations. This allows a group
// of adjacent keys to move together and rejects collisions with other keys.
template <typename Map, typename Frame, typename Sample, typename SetValue>
bool editGroupedKeys(const Map &before, Map &after,
                     const std::vector<FunctionKeyTrack::Edit> &edits,
                     Frame nativeFrame, Sample sample, SetValue setValue) {
  for (const auto &edit : edits) {
    if (!edit.from && !edit.to) return false;
    if ((edit.from && !validFrame(*edit.from)) ||
        (edit.to && !validFrame(*edit.to)) ||
        (edit.value && !std::isfinite(*edit.value)))
      return false;
    if (edit.from && after.erase(nativeFrame(*edit.from)) != 1) return false;
  }

  for (const auto &edit : edits) {
    if (!edit.to) continue;
    const auto time = nativeFrame(*edit.to);
    if (after.count(time)) return false;
    auto value = edit.from ? before.at(nativeFrame(*edit.from)) : sample(time);
    if (edit.value) setValue(value, *edit.value);
    after.emplace(time, std::move(value));
  }
  return true;
}

class ActionKeyTrack final : public FunctionKeyTrack {
  TXshLevelColumnP m_column;
  TXshLevelP m_level;
  otam::Id m_point;

  AMActionBinding binding() const {
    auto *xsheet = TApp::instance()->getCurrentXsheet()->getXsheet();
    if (!xsheet || m_column->getXsheet() != xsheet ||
        m_column->getIndex() < 0 ||
        xsheet->getColumn(m_column->getIndex()) != m_column.getPointer())
      return {};
    auto current = m_column->getAMAction();
    return current.level == m_level ? current : AMActionBinding{};
  }

public:
  ActionKeyTrack(TXshLevelColumn *column, TXshLevel *level, otam::Id point)
      : m_column(column), m_level(level), m_point(point) {}

  Snapshot read() const override {
    Snapshot result;
    const auto current = binding();
    result.available   = bool(current.action);
    if (!current.action) return result;
    const auto channel = current.action->channels.find(m_point);
    if (channel == current.action->channels.end()) return result;
    const double secondsPerFrame = amActionTime(m_column->getXsheet(), 0, 1.0);
    for (const auto &[seconds, xyz] : channel->second.keys) {
      double frame = current.startRow + seconds / secondsPerFrame;
      if (!validFrame(frame)) continue;
      const double integer = std::round(frame);
      // Canonical time rounds stored seconds to ticks. A scene-frame key can
      // therefore land a fraction of a tick from the integer graph position.
      if (otam::isActionTimeAt(
              seconds,
              amActionTime(m_column->getXsheet(), current.startRow, integer)))
        frame = integer;
      result.keys.emplace(frame, Value{xyz[0], xyz[1], xyz[2], 0});
    }
    return result;
  }

  std::optional<double> valueAt(int component, double frame) const override {
    if (component < 0 || component > 2 || !std::isfinite(frame)) return {};
    const auto current = binding();
    if (!current.action) return {};
    if (frame < current.startRow) return 0.0;
    return otam::samplePositionOffset(*current.action, m_point,
        amActionTime(m_column->getXsheet(), current.startRow, frame))[component];
  }

  void addInterpolationActions(QMenu &, double) const override {}

  bool canEdit() const override {
    return !TApp::instance()->getCurrentFrame()->isPlaying() &&
           !m_column->isLocked() && binding().action &&
           bool(m_level->getAMLevel()->editableModel());
  }

  bool canReload() const override {
    return canEdit() && !binding().path.isEmpty();
  }

  void reload(QWidget *parent) override {
    if (canReload()) reloadAMActionFromFile(m_column.getPointer(), parent);
  }

  bool edit(int component, const std::vector<Edit> &edits) override {
    if (!canEdit() || edits.empty()) return false;
    auto current = binding();
    auto model   = m_level->getAMLevel()->editableModel();
    if (!current.action || !model) return false;
    for (const auto &edit : edits)
      if (edit.to && *edit.to < current.startRow) return false;

    auto action  = std::make_shared<otam::Action>(*current.action);
    auto channel = action->channels.find(m_point);
    const std::map<double, otam::Vec3> before =
        channel == action->channels.end() ? std::map<double, otam::Vec3>{}
                                          : channel->second.keys;
    auto after = before;
    try {
      const auto time = [&](double frame) {
        return otam::canonicalActionTime(
            amActionTime(m_column->getXsheet(), current.startRow, frame));
      };
      const auto sample = [&](double seconds) {
        return otam::samplePositionOffset(*action, m_point, seconds);
      };
      const auto setValue = [component](otam::Vec3 &value, double v) {
        value[component] = v;
      };
      if (!editGroupedKeys(before, after, edits, time, sample, setValue) ||
          after == before)
        return false;
      if (after.empty()) {
        action->channels.erase(m_point);
      } else if (channel == action->channels.end()) {
        for (const auto &[seconds, value] : after)
          otam::setPositionKey(*action, *model, m_point, seconds, value);
      } else {
        action->duration = std::max(action->duration, after.rbegin()->first);
        channel->second.keys = std::move(after);
      }
      otam::validateAction(*action, *model);
    } catch (const std::exception &error) {
      DVGui::warning(QString::fromUtf8(error.what()));
      return false;
    }

    current.action = std::move(action);
    changeAMActionBinding(m_column.getPointer(), std::move(current),
                          QObject::tr("Edit A:M Action Keys"));
    return true;
  }
};

}  // namespace

void showAMActionInFunctionEditor(TXshLevelColumn *column,
                                  const std::vector<std::int64_t> &pointIds) {
  const auto binding = column->getAMAction();
  if (!binding.action || pointIds.empty()) return;
  auto *editor = openEditor();
  if (!editor) return;
  for (auto id : pointIds) {
    const QString label =
        QObject::tr("%1 · Column %2 · CP %3")
            .arg(QString::fromStdWString(binding.level->getName()))
            .arg(column->getIndex() + 1)
            .arg(qlonglong(id));
    editor->showKeyTrack(
        "action:" + sourceId(column, id) + ':' +
            QString::number(quintptr(binding.level.getPointer()), 16),
        QObject::tr("Actions"), label,
        {QObject::tr("X Offset"), QObject::tr("Y Offset"),
         QObject::tr("Z Offset")},
        std::make_shared<ActionKeyTrack>(column, binding.level.getPointer(),
                                         id));
  }
}
