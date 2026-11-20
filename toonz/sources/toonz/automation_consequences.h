#pragma once

#include "automation.h"

#include <QJsonObject>
#include <QStringList>

namespace GroundzeroAutomation {

/// The consequence protocol shared by the W5 writes that can lose something
/// (w5-vector D-VW-2, w5-styles-raster): `dry_run` returns the plan and its
/// digest and changes nothing; a write whose plan has unrequested
/// consequences runs only when the call quotes the plan's digest and lists
/// every unrequested kind in `accept_losses`.
struct ConsequenceRequest final {
  bool dryRun = false;
  /// Empty when the call quotes no digest.
  QString planDigest;
  QStringList acceptLosses;
};

/// A computed plan: the reported form (each list at most 256 rows), the
/// digest over the full form and the unrequested kinds in it.
struct Plan final {
  QJsonObject reported;
  QString digest;
  QStringList unrequested;
};

/// The protocol's input fields: `dry_run`, `plan_digest` and `accept_losses`
/// (1 to `kinds.size()` distinct kinds, named in its description rather than
/// an enum, so the brief tool listing stays small), for a tool's input schema.
QJsonObject consequenceInputProperties(const QStringList& kinds);

/// Read the protocol's inputs. Unknown kinds and repeated kinds are
/// invalid_params.
ConsequenceRequest consequenceRequest(const QJsonObject& params,
                                      const QStringList& kinds);

/// "sha256:" and the SHA-256 of the compact JSON of `full`, the plan with
/// untruncated lists.
QString planDigest(const QJsonObject& full);

/// Refuse a write whose plan is not accepted, before anything changes.
///
/// Throws:
///   Error: plan_changed with details.plan_digest when the call quotes a
///   digest other than the plan's; losses_not_accepted with details
///   {missing, plan, plan_digest} when the plan has unrequested kinds and the
///   call quotes no digest (every kind is then missing) or does not list each
///   of them in accept_losses.
void requireAcceptedPlan(const Plan& plan, const ConsequenceRequest& request);

}  // namespace GroundzeroAutomation
