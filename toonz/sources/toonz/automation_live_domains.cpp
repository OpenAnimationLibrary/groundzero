#include "automation_live_domains.h"

#include "automation_live_fx.h"
#include "automation_live_protocol.h"
#include "automation_live_sheet.h"

namespace GroundzeroAutomation {
namespace Live {
namespace {

// The protocol, the connector and the editor share one catalog; the provider
// is set before main() so every mode of this binary sees it.
[[maybe_unused]] const bool catalogRegistered =
    (setDomainCatalog(&domainCatalog), true);

}  // namespace

const QJsonArray& domainCatalog() {
  static const QJsonArray catalog = []() {
    QJsonArray result;
    for (const SheetTool& tool : sheetTools())
      result.append(sheetDescriptor(tool));
    for (const QJsonValue& tool : fxOperations()) result.append(tool);
    return result;
  }();
  return catalog;
}

bool isDomainTool(const QString& method) {
  for (const QJsonValue& entry : domainCatalog())
    if (entry.toObject().value("name") == method) return true;
  return false;
}

QJsonObject runDomainTool(SceneState& state, const QString& method,
                          const QJsonObject& params) {
  if (method.startsWith("live.fx."))
    return runFxTool(state, method, params);
  return runSheetTool(state, method, params);
}

}  // namespace Live
}  // namespace GroundzeroAutomation
