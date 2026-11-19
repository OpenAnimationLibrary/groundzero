#pragma once

#include "automation.h"

namespace GroundzeroAutomation {

// The worker's input validator for the JSON Schema keywords tool schemas use
// (type, enum, const, oneOf, properties, required, additionalProperties,
// items, minItems, maxItems, minLength, maxLength, pattern, minimum,
// maximum). Throws invalid_params naming the path of the first violation.
// The detached dispatcher and the live protocol both use it.
void validate(const QJsonValue& value, const QJsonObject& schema,
              const QString& path, int depth);
// Unicode code points of a string; throws invalid_params on an unpaired
// surrogate.
int unicodeLength(const QString& value, const QString& path);

}  // namespace GroundzeroAutomation
