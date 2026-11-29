#include "automation_live_domains.h"

#include "automation_live_drawing.h"
#include "automation_live_fx.h"
#include "automation_live_intake.h"
#include "automation_live_protocol.h"
#include "automation_live_recovery.h"
#include "automation_live_sheet.h"

namespace GroundzeroAutomation {
namespace Live {
namespace {

// The protocol, the connector and the editor share one catalog; the provider
// is set before main() so every mode of this binary sees it.
[[maybe_unused]] const bool catalogRegistered =
    (setDomainCatalog(&domainCatalog, &domainFileCatalog), true);

}  // namespace

const QJsonArray& domainCatalog() {
  static const QJsonArray catalog = []() {
    QJsonArray result;
    for (const SheetTool& tool : sheetTools())
      result.append(sheetDescriptor(tool));
    for (const QJsonValue& tool : fxOperations()) result.append(tool);
    for (const QJsonValue& tool : intakeOperations()) result.append(tool);
    for (const QJsonValue& tool : liveDrawingOperations()) result.append(tool);
    for (const QJsonValue& tool : liveRecoveryOperations()) result.append(tool);
    return result;
  }();
  return catalog;
}

const QJsonArray& domainFileCatalog() {
  static const QJsonArray catalog = intakeFileOperations();
  return catalog;
}

bool isDomainTool(const QString& method) {
  for (const QJsonArray& catalog : {domainCatalog(), domainFileCatalog()})
    for (const QJsonValue& entry : catalog)
      if (entry.toObject().value("name") == method) return true;
  return false;
}

bool isDeferredDomainTool(const QString& method) {
  return !detachedDrawingTool(method).isEmpty();
}

std::shared_ptr<DomainJob> beginDomainJob(SceneState& state,
                                          const QString& method,
                                          const QJsonObject& params) {
  if (!isDeferredDomainTool(method))
    throw Error("invalid_params", "The live write runs in one step.");
  return beginDrawingTool(state, method, params);
}

QJsonObject runDomainTool(SceneState& state, const QString& method,
                          const QJsonObject& params) {
  if (method.startsWith("live.fx."))
    return runFxTool(state, method, params);
  if (method == "live.level.settings.set")
    return levelSettingsSet(state, params);
  if (method == "live.intake.import") return intakeImport(state, params);
  if (method == "live.recovery.retry") return recoveryRetry(state, params);
  if (!detachedDrawingTool(method).isEmpty())
    return runDrawingTool(state, method, params);
  return runSheetTool(state, method, params);
}

}  // namespace Live
}  // namespace GroundzeroAutomation
