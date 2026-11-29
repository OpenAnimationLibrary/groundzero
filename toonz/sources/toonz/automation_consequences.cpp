#include "automation_consequences.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>

namespace GroundzeroAutomation {

QJsonObject consequenceInputProperties(const QStringList& kinds) {
  return {
      {"dry_run", QJsonObject{{"type", "boolean"}}},
      {"plan_digest", QJsonObject{{"type", "string"},
                                  {"minLength", 71},
                                  {"maxLength", 71},
                                  {"pattern", "^sha256:[0-9a-f]{64}$"}}},
      // The kinds are named in the description, which tool.describe returns
      // and the brief listing leaves out; consequenceRequest refuses any
      // other kind, as an enum would.
      {"accept_losses",
       QJsonObject{{"type", "array"},
                   {"description", "Loss kinds the call accepts, each once: " +
                                       kinds.join(", ")},
                   {"items", QJsonObject{{"type", "string"},
                                         {"pattern", "^[a-z_]{1,64}$"}}},
                   {"uniqueItems", true},
                   {"minItems", 1},
                   {"maxItems", kinds.size()}}}};
}

ConsequenceRequest consequenceRequest(const QJsonObject& params,
                                      const QStringList& kinds) {
  ConsequenceRequest request;
  if (params.contains("dry_run")) {
    if (!params.value("dry_run").isBool())
      throw Error("invalid_params", "dry_run must be a boolean");
    request.dryRun = params.value("dry_run").toBool();
  }
  if (params.contains("plan_digest")) {
    request.planDigest = params.value("plan_digest").toString();
    static const QRegularExpression digest("^sha256:[0-9a-f]{64}$");
    if (!digest.match(request.planDigest).hasMatch())
      throw Error("invalid_params",
                  "plan_digest must be sha256: and 64 lowercase hex digits");
  }
  if (params.contains("accept_losses")) {
    const QJsonArray values = params.value("accept_losses").toArray();
    if (!params.value("accept_losses").isArray() || values.isEmpty() ||
        values.size() > kinds.size())
      throw Error("invalid_params", "accept_losses lists one to " +
                                        QString::number(kinds.size()) +
                                        " loss kinds");
    for (const QJsonValue& value : values) {
      const QString kind = value.toString();
      if (!kinds.contains(kind) || request.acceptLosses.contains(kind))
        throw Error("invalid_params",
                    "accept_losses lists unknown or repeated kind: " + kind);
      request.acceptLosses.append(kind);
    }
  }
  return request;
}

QString planDigest(const QJsonObject& full) {
  return "sha256:" + QString::fromLatin1(
                         QCryptographicHash::hash(
                             QJsonDocument(full).toJson(QJsonDocument::Compact),
                             QCryptographicHash::Sha256)
                             .toHex());
}

void requireAcceptedPlan(const Plan& plan, const ConsequenceRequest& request) {
  if (!request.planDigest.isEmpty() && request.planDigest != plan.digest)
    throw Error("plan_changed",
                "The consequences differ from the plan the call quotes; "
                "review the current plan and quote its digest.",
                {{"plan_digest", plan.digest}});
  QStringList missing;
  for (const QString& kind : plan.unrequested)
    if (request.planDigest.isEmpty() || !request.acceptLosses.contains(kind))
      missing.append(kind);
  if (missing.isEmpty()) return;
  throw Error("losses_not_accepted",
              "The write has consequences the call did not request; quote "
              "plan_digest and list each missing kind in accept_losses, or "
              "change the request.",
              {{"missing", QJsonArray::fromStringList(missing)},
               {"plan", plan.reported},
               {"plan_digest", plan.digest}});
}

}  // namespace GroundzeroAutomation
