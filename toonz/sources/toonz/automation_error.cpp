#include "automation.h"

#include <utility>

namespace GroundzeroAutomation {

Error::Error(QString errorCode, QString errorMessage, QJsonObject errorDetails)
    : std::runtime_error(errorMessage.toStdString())
    , code(std::move(errorCode))
    , message(std::move(errorMessage))
    , details(std::move(errorDetails)) {}

QStringList unavailableAreas() {
  // Every platform's build has every area now. A build that lacks one lists
  // it here, and its tools refuse naming it (areaUnavailable).
  return {};
}

Error areaUnavailable(const QString& code, const QString& area,
                      QJsonObject details) {
  details.insert("unavailable_area", area);
  return Error(code,
               QString("This platform's build does not have %1 yet; "
                       "automation.capabilities lists it under "
                       "unavailable_areas.")
                   .arg(area),
               details);
}

void requireArea(const QString& code, const QString& area,
                 QJsonObject details) {
  if (unavailableAreas().contains(area))
    throw areaUnavailable(code, area, std::move(details));
}

}  // namespace GroundzeroAutomation
