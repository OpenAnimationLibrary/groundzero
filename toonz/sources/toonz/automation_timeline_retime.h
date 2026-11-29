#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

namespace GroundzeroAutomation {

class Context;

/// timeline.retime (w6-structure Part B, T3): one coordinated shift or
/// stretch of an interval across the tracks of the current sheet, under the
/// consequence protocol.
QJsonArray timelineRetimeOperations();

/// Run timeline.retime after dispatcher validation.
///
/// Throws:
///   Error: invalid_params (reasons missing_field, interval_mismatch,
///   unexpected_field), invalid_handle, locked with every locked target,
///   already_exists for a tag collision, scene_limit, resource_limit,
///   timing_conflict with the plan when a track is blocked, plan_changed and
///   losses_not_accepted, all before any change.
QJsonValue executeTimelineRetime(Context& context, const QString& method,
                                 const QJsonObject& params);

#ifdef BUILD_UI_PORT_TESTS
void runAutomationTimelineRetimeTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
