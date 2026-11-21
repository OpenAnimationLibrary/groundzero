#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

namespace GroundzeroAutomation {
class Context;

// inbetween.review and inbetween.generate (contract drawing-tools I1 with
// w6-inbetween IA-1 to IA-8): the exact stroke correspondence of two vector
// drawings of one level and the editable inbetweens TInbetween makes from it,
// published canonically, in the inbetween toolset.
QJsonArray inbetweenOperations();
QJsonValue executeInbetween(Context& context, const QString& method,
                            const QJsonObject& params);

#ifdef BUILD_UI_PORT_TESTS
// Test hook: the compute deadline of inbetween.generate in milliseconds; a
// value of 0 or less restores the contract's 10 s.
void setInbetweenDeadlineForTests(int milliseconds);
void runAutomationInbetweenTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
