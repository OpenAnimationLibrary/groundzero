

#include "toonzqt/tselectionhandle.h"
#include "toonzqt/selection.h"

//=============================================================================
// TSelectionHandle
//-----------------------------------------------------------------------------

TSelectionHandle::TSelectionHandle() { m_selectionStack.push_back(0); }

//-----------------------------------------------------------------------------

TSelectionHandle::~TSelectionHandle() {}

//-----------------------------------------------------------------------------

TSelection *TSelectionHandle::getSelection() const {
  return m_selectionStack.back();
}

//-----------------------------------------------------------------------------

void TSelectionHandle::setSelection(TSelection *selection) {
  if (getSelection() == selection) return;
  TSelection* oldSelection = getSelection();
  if (oldSelection) oldSelection->selectNone();
  m_selectionStack.back() = selection;
  updateSelectionCommands(oldSelection, selection);
  emit selectionSwitched(oldSelection, selection);
  CommandManager::instance()->refreshRepeatAction();
}

// A browser or a temporary editing command may have pushed a new selection
// above the one being destroyed. Keep stack depth and the active selection.
void TSelectionHandle::forgetSelection(TSelection* selection) {
  if (!selection) return;
  if (getSelection() == selection) setSelection(nullptr);
  bool removed = false;
  for (auto*& saved : m_selectionStack) {
    if (saved != selection) continue;
    saved   = nullptr;
    removed = true;
  }
  if (!removed) return;
  // pushSelection leaves the previous handlers installed. Rebind only the
  // current live selection and never reactivate a deleted panel on pop.
  updateSelectionCommands(selection, getSelection());
  CommandManager::instance()->refreshRepeatAction();
}

void TSelectionHandle::updateSelectionCommands(TSelection* oldSelection,
                                               TSelection* selection) {
  CommandManager *commandManager = CommandManager::instance();
  if (oldSelection) {
    // disable selection related commands
    int i;
    for (i = 0; i < (int)m_enabledCommandIds.size(); i++)
      commandManager->setHandler(m_enabledCommandIds[i].c_str(), 0);
    m_enabledCommandIds.clear();

    // revert alternative command names to original ones kept in the icon texts
    for (auto commandId : oldSelection->alternativeCommandNames().keys()) {
      QAction *action = commandManager->getAction(commandId);
      if (action) action->setText(action->iconText());
    }
  }
  if (selection) {
    selection->enableCommands();

    // set alternative command names
    QMap<CommandId, QString>::const_iterator i =
        selection->alternativeCommandNames().constBegin();
    while (i != selection->alternativeCommandNames().constEnd()) {
      QAction *action = commandManager->getAction(i.key());
      if (action) action->setText(i.value());
      ++i;
    }
  }
}

//-----------------------------------------------------------------------------

void TSelectionHandle::pushSelection() {
  // NOTE
  //  We push 0, and NOT a copy of the last item. I think this is done on
  //  purpose,
  //  as having it copied and then selecting a different one invokes
  //  selectNone()
  //  on the former.
  m_selectionStack.push_back(0);
}

//-----------------------------------------------------------------------------

void TSelectionHandle::popSelection() {
  if (m_selectionStack.size() > 1) m_selectionStack.pop_back();
  TSelection *selection = getSelection();
  if (selection) selection->enableCommands();
}

//-----------------------------------------------------------------------------

void TSelectionHandle::enableCommand(std::string cmdId,
                                     CommandHandlerInterface *handler) {
  CommandManager::instance()->setHandler(cmdId.c_str(), handler);
  m_enabledCommandIds.push_back(cmdId);
}

//-----------------------------------------------------------------------------

void TSelectionHandle::notifySelectionChanged() {
  emit selectionChanged(m_selectionStack.back());
  CommandManager::instance()->refreshRepeatAction();
}

//-----------------------------------------------------------------------------

TSelectionHandle *TSelectionHandle::getCurrent() {
  static TSelectionHandle _currentSelection;
  return &_currentSelection;
}
