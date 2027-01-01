

#include "hookselection.h"

#include "toonz/txshlevelhandle.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/txsheethandle.h"
#include "toonz/tstageobjecttree.h"

#include "tools/tool.h"
#include "tools/toolhandle.h"

#include "toonzqt/selectioncommandids.h"

#include <QApplication>
#include <QClipboard>
#include <memory>
#include "toonz/txsheet.h"
#include "toonz/tframehandle.h"

namespace {
TTool *currentTool() {
  auto *app    = TTool::getApplication();
  auto *handle = app ? app->getCurrentTool() : nullptr;
  return handle ? handle->getTool() : nullptr;
}

void invalidateHooks() {
  auto *app    = TTool::getApplication();
  auto *handle = app ? app->getCurrentXsheet() : nullptr;
  auto *sheet  = handle ? handle->getXsheet() : nullptr;
  if (sheet && sheet->getStageObjectTree())
    sheet->getStageObjectTree()->invalidateAll();
}

TXshLevelP hookTarget(TFrameId &fid) {
  auto *app   = TTool::getApplication();
  TTool *tool = currentTool();
  if (!app || !tool || !app->getCurrentLevel() || !app->getCurrentFrame())
    return TXshLevelP();
  if (!app->getCurrentFrame()->isEditingLevel() &&
      (!app->getCurrentColumn() || !app->getCurrentXsheet() ||
       !app->getCurrentXsheet()->getXsheet()))
    return TXshLevelP();

  auto *level = app->getCurrentLevel()->getSimpleLevel();
  if (!level || level->isReadOnly() || !level->getHookSet())
    return TXshLevelP();
  fid = tool->getCurrentFid();
  return TXshLevelP(level);
}
}  // namespace

//=============================================================================
//
// HookUndo
//
//=============================================================================

HookUndo::HookUndo(const TXshLevelP &level) : m_level(level) {
  HookSet *hookSet = m_level->getHookSet();
  assert(hookSet);
  if (hookSet) m_oldHooks = *hookSet;
}

//---------------------------------------------------------------------------

HookUndo::~HookUndo() {}

//---------------------------------------------------------------------------

void HookUndo::onAdd() {
  HookSet *hookSet = m_level->getHookSet();
  assert(hookSet);
  if (hookSet) m_newHooks = *hookSet;
}

//---------------------------------------------------------------------------

void HookUndo::assignHookSet(const HookSet &src) const {
  HookSet *hookSet = m_level->getHookSet();
  assert(hookSet);
  if (hookSet) *hookSet = src;

  invalidateHooks();
  TTool *tool = currentTool();
  if (tool) {
    tool->updateMatrix();
    tool->invalidate();
  }
}

//---------------------------------------------------------------------------

void HookUndo::undo() const { assignHookSet(m_oldHooks); }

//---------------------------------------------------------------------------

void HookUndo::redo() const { assignHookSet(m_newHooks); }

//---------------------------------------------------------------------------

int HookUndo::getSize() const { return sizeof(*this) + 2 * sizeof(HookSet); }

//=============================================================================
//
// HooksData
//
//=============================================================================

HooksData::HooksData(const TXshLevelP &level) : m_level(level) {}

//---------------------------------------------------------------------------

HooksData::~HooksData() {}

//---------------------------------------------------------------------------

HooksData *HooksData::clone() const {
  HooksData *newData       = new HooksData(m_level);
  newData->m_hookPositions = m_hookPositions;
  return newData;
}

//---------------------------------------------------------------------------

bool HooksData::storeHookPositions(const std::vector<int> &ids,
                                   const TFrameId &fid) {
  m_hookPositions.clear();
  HookSet *hooks = m_level ? m_level->getHookSet() : nullptr;
  if (!hooks || ids.empty()) return false;
  for (int id : ids) {
    Hook *hook = hooks->getHook(id);
    if (!hook || hook->isEmpty()) return false;
    m_hookPositions.emplace_back(id, hook->getAPos(fid), hook->getBPos(fid));
  }
  return true;
}

//---------------------------------------------------------------------------

bool HooksData::restoreHookPositions(const TXshLevelP &target,
                                     const TFrameId &fid) const {
  if (!target || target != m_level || m_hookPositions.empty()) return false;
  HookSet *hooks = target->getHookSet();
  if (!hooks) return false;
  for (const auto &pos : m_hookPositions)
    if (!hooks->getHook(pos.m_id)) return false;
  for (const auto &pos : m_hookPositions) {
    Hook *hook = hooks->getHook(pos.m_id);
    hook->setAPos(fid, pos.m_aPos);
    hook->setBPos(fid, pos.m_bPos);
  }
  return true;
}

//===========================================================================
//
// HookSelection
//
//===========================================================================

HookSelection::HookSelection() {}

//---------------------------------------------------------------------------

HookSelection::~HookSelection() {}

//---------------------------------------------------------------------------

TSelection *HookSelection::clone() const { return new HookSelection(*this); }

//---------------------------------------------------------------------------

void HookSelection::select(int id, int side) {
  m_hooks.insert(std::make_pair(id, side));
}

//---------------------------------------------------------------------------

void HookSelection::unselect(int id, int side) {
  m_hooks.erase(std::make_pair(id, side));
}

//---------------------------------------------------------------------------

bool HookSelection::isSelected(int id, int side) const {
  return m_hooks.count(std::make_pair(id, side)) > 0;
}

//---------------------------------------------------------------------------

void HookSelection::invertSelection(int id, int side) {
  if (isSelected(id, side))
    unselect(id, side);
  else
    select(id, side);
}

//---------------------------------------------------------------------------

bool HookSelection::isEmpty() const { return m_hooks.empty(); }

//---------------------------------------------------------------------------

HookSet *HookSelection::getHookSet() const {
  auto *app = TTool::getApplication();
  if (!app || !app->getCurrentLevel()) return nullptr;
  TXshLevel *xl = app->getCurrentLevel()->getLevel();
  if (!xl) return 0;
  return xl->getHookSet();
}

//---------------------------------------------------------------------------

bool HookSelection::select(const TSelection *s) {
  if (const HookSelection *hs = dynamic_cast<const HookSelection *>(s)) {
    m_level = hs->m_level;
    m_hooks = hs->m_hooks;
    return true;
  } else
    return false;
}

//---------------------------------------------------------------------------

void HookSelection::enableCommands() {
  enableRepeatableCommand(this, MI_Clear, &HookSelection::deleteSelectedHooks);
  enableRepeatableCommand(this, MI_Copy, &HookSelection::copySelectedHooks);
  enableRepeatableCommand(this, MI_Cut, &HookSelection::cutSelectedHooks);
  enableRepeatableCommand(this, MI_Paste, &HookSelection::pasteSelectedHooks);
}

//---------------------------------------------------------------------------

void HookSelection::deleteSelectedHooks() {
  TFrameId fid;
  TXshLevelP level = hookTarget(fid);
  if (!level || level != m_level || isEmpty()) return;
  HookSet *hookSet = level->getHookSet();
  std::unique_ptr<HookUndo> undo(new HookUndo(level));

  for (int i = 0; i < hookSet->getHookCount(); i++) {
    Hook *hook = hookSet->getHook(i);
    if (!hook || hook->isEmpty()) continue;
    if (isSelected(i, 1) && isSelected(i, 2))
      hookSet->clearHook(hook);
    else if (isSelected(i, 2))
      hook->setBPos(fid, hook->getAPos(fid));
    else if (isSelected(i, 1))
      hook->setAPos(fid, hook->getBPos(fid));
  }
  TUndoManager::manager()->add(undo.release());
  invalidateHooks();
  if (auto *tool = currentTool()) tool->invalidate();
}

//---------------------------------------------------------------------------

void HookSelection::copySelectedHooks() { copyOrCut(false); }

void HookSelection::cutSelectedHooks() { copyOrCut(true); }

void HookSelection::copyOrCut(bool cut) {
  if (isEmpty()) return;
  TFrameId fid;
  TXshLevelP level = hookTarget(fid);
  if (!level || level != m_level) return;

  std::vector<int> ids;
  for (const auto &entry : m_hooks)
    if (ids.empty() || ids.back() != entry.first) ids.push_back(entry.first);

  // Validate every slot before erasing any frames or replacing the clipboard.
  std::unique_ptr<HooksData> data(new HooksData(level));
  if (!data->storeHookPositions(ids, fid)) return;
  if (cut) {
    std::unique_ptr<HookUndo> undo(new HookUndo(level));
    for (int id : ids) level->getHookSet()->getHook(id)->eraseFrame(fid);
    TUndoManager::manager()->add(undo.release());
  }
  QApplication::clipboard()->setMimeData(data.release());
  if (cut) {
    if (auto *tool = currentTool()) tool->invalidate();
  }
}

//---------------------------------------------------------------------------

void HookSelection::pasteSelectedHooks() {
  TFrameId fid;
  TXshLevelP level = hookTarget(fid);
  if (!level) return;
  const auto *data =
      dynamic_cast<const HooksData *>(QApplication::clipboard()->mimeData());
  if (!data) return;

  std::unique_ptr<HookUndo> undo(new HookUndo(level));
  if (!data->restoreHookPositions(level, fid)) return;
  TUndoManager::manager()->add(undo.release());
  if (auto *tool = currentTool()) tool->invalidate();
}
