#include "storyboardtiming.h"
#include "storyboardtimingcore.h"
#include "tapp.h"
#include "tundo.h"
#include "toonz/tscenehandle.h"
#include "toonz/txsheet.h"
#include "toonz/txsheethandle.h"

#include <QObject>

#include <memory>
#include <stdexcept>

namespace {

// The editor's history entry: the core's before/after snapshots, then the
// dirty flag and the xsheet notification the core leaves to its caller.
class StoryboardTimingUndo final : public TUndo {
  std::unique_ptr<StoryboardTiming::Transaction> m_transaction;

  void apply(bool after) const {
    m_transaction->apply(after);
    TApp::instance()->getCurrentScene()->setDirtyFlag(true);
    TApp::instance()->getCurrentXsheet()->notifyXsheetChanged();
  }

public:
  explicit StoryboardTimingUndo(std::unique_ptr<StoryboardTiming::Transaction> transaction)
      : m_transaction(std::move(transaction)) {}
  void undo() const override { apply(false); }
  void redo() const override { apply(true); }
  QString getHistoryString() override { return QObject::tr("Move Storyboard Timing"); }
  int getSize() const override { return m_transaction->size(); }
};

}  // namespace

bool moveStoryboardTiming(TXsheet *sheet, int first, int last, int insertion,
                          QString *error, bool allowBake) {
  if (error) error->clear();
  auto reject = [error](const QString &text) { if (error) *error = text; return false; };
  if (!sheet || sheet != TApp::instance()->getCurrentXsheet()->getXsheet())
    return reject(QObject::tr("The storyboard range is no longer valid. Refresh the panel and try again."));
  const StoryboardTiming::Plan plan =
      StoryboardTiming::planMove(sheet, first, last, insertion, allowBake);
  if (plan.inPlace) return false;
  if (!plan.blockers.empty()) return reject(plan.blockers.front().text);
  std::unique_ptr<StoryboardTiming::Transaction> transaction;
  try {
    transaction = StoryboardTiming::prepareMove(sheet, plan);
  } catch (const std::exception &failure) {
    return reject(QObject::tr("A timing sample could not be prepared: %1. Correct the affected expression or data file, then retry. No tracks were moved.")
                      .arg(QString::fromUtf8(failure.what())));
  } catch (...) {
    return reject(QObject::tr("A timing sample could not be prepared. Resolve invalid expressions or reduce the scene size, then retry. No tracks were moved."));
  }
  auto *undo = new StoryboardTimingUndo(std::move(transaction));
  TUndoManager::manager()->add(undo);
  undo->redo();
  return true;
}
