#pragma once

#include <QtGlobal>

namespace GroundzeroAutomation {

// Whether a process with this id is running on this host. A process the caller
// may not signal or query still counts as running; an id of zero or less never
// does.
bool automationProcessAlive(qint64 pid);

}  // namespace GroundzeroAutomation
