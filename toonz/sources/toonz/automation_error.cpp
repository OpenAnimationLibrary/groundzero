#include "automation.h"

#include <utility>

namespace GroundzeroAutomation {

Error::Error(QString errorCode, QString errorMessage, QJsonObject errorDetails)
    : std::runtime_error(errorMessage.toStdString())
    , code(std::move(errorCode))
    , message(std::move(errorMessage))
    , details(std::move(errorDetails)) {}

QStringList unavailableAreas() {
#ifdef _WIN32
  return {"in_place_replace", "output_roots", "resource_store"};
#else
  return {};
#endif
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
