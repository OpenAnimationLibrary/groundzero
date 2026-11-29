#pragma once

// The live domains' tools behind the live service (the seam W4 gap item 5's
// registry fills): the protocol lists their descriptors through
// setDomainCatalog(), the service runs their writes here. A domain adds its
// tools in its own file; this header and its source list the domains.

#include "automation.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <memory>

namespace GroundzeroAutomation {
namespace Live {

class SceneState;

// Every domain tool descriptor, in a fixed order. Needs no GUI.
const QJsonArray& domainCatalog();
// The domain tools listed only when the person granted a folder (R-F1).
const QJsonArray& domainFileCatalog();
bool isDomainTool(const QString& method);
// A domain write in three steps (contract w5-live-drawing, AM-LD-1-6): its
// admission and its commit on the GUI thread, each held to the commit-time
// rule, and between them the long part on a worker thread, which reads only
// what the admission copied. The client's call ends with finish().
class DomainJob {
public:
  virtual ~DomainJob() = default;
  // Any thread; never throws (a failure is kept for finish()).
  virtual void compute() noexcept = 0;
  // GUI thread: the freshness check again, then the commit.
  virtual QJsonObject finish(SceneState& state) = 0;
};
// Whether a domain write runs in three steps.
bool isDeferredDomainTool(const QString& method);
// GUI thread, inside the service's commit interval: admit a three-step write
// and take its private copy. Throws Error like every live write.
std::shared_ptr<DomainJob> beginDomainJob(SceneState& state,
                                          const QString& method,
                                          const QJsonObject& params);
// GUI thread, inside the service's commit interval: admit and run one domain
// write (a three-step one with every step on this thread). Throws Error like
// every live write.
QJsonObject runDomainTool(SceneState& state, const QString& method,
                          const QJsonObject& params);

}  // namespace Live
}  // namespace GroundzeroAutomation
