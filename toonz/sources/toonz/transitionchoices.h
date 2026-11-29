#pragma once

#include <QString>

namespace IoCmd {

//! How a scene transition answers the questions the editor would ask. The
//! default is Ask everywhere, so every editor command behaves as before; a
//! caller that must never reach a prompt (live automation) sets Refuse with a
//! ScopedTransitionChoices, and a refused question stops the transition with
//! a reason instead of showing a dialog.
struct TransitionChoices {
  enum Choice { Ask, Refuse, Accept };
  //! Warnings and questions before or during a save (broken expression
  //! references, failed resources, removed unused levels).
  Choice warnings = Ask;
  //! Replacing an existing scene file.
  Choice overwrite = Ask;
  //! Loading a scene of a project that is not the current one: Refuse stops
  //! the load, Accept makes the scene's project current first.
  Choice project = Ask;
};

//! The choices in force on the GUI thread.
const TransitionChoices& currentTransitionChoices();

//! True when the editor must not show a question or a message now.
bool transitionQuiet();

//! Records why a non-interactive transition stopped or what it skipped.
void transitionStopped(const QString& reason);

class ScopedTransitionChoices {
public:
  explicit ScopedTransitionChoices(const TransitionChoices& choices);
  ~ScopedTransitionChoices();
  ScopedTransitionChoices(const ScopedTransitionChoices&)            = delete;
  ScopedTransitionChoices& operator=(const ScopedTransitionChoices&) = delete;
  //! The first reason recorded while these choices were in force.
  QString stopReason() const { return m_reason; }

private:
  friend void transitionStopped(const QString& reason);
  TransitionChoices m_previous;
  ScopedTransitionChoices* m_outer;
  QString m_reason;
};

}  // namespace IoCmd
