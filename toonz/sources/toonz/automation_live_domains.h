#pragma once

// The live domains' tools behind the live service (the seam W4 gap item 5's
// registry fills): the protocol lists their descriptors through
// setDomainCatalog(), the service runs their writes here. A domain adds its
// tools in its own file; this header and its source list the domains.

#include "automation.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

namespace GroundzeroAutomation {
namespace Live {

class SceneState;

// Every domain tool descriptor, in a fixed order. Needs no GUI.
const QJsonArray& domainCatalog();
// The domain tools listed only when the person granted a folder (R-F1).
const QJsonArray& domainFileCatalog();
bool isDomainTool(const QString& method);
// GUI thread, inside the service's commit interval: admit and run one domain
// write. Throws Error like every live write.
QJsonObject runDomainTool(SceneState& state, const QString& method,
                          const QJsonObject& params);

}  // namespace Live
}  // namespace GroundzeroAutomation
