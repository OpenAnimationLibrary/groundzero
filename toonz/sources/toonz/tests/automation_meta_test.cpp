#include "automation.h"
#include "automation_dispatch.h"
#include "automation_meta.h"

#include <QJsonDocument>
#include <QSet>

#include <stdexcept>

namespace GroundzeroAutomation {
namespace {

void require(bool value, const QString& message) {
  if (!value) throw std::runtime_error(message.toStdString());
}

QJsonObject response(Dispatcher& dispatcher, const QString& method,
                     const QJsonObject& params) {
  static int sequence = 0;
  return dispatcher.dispatch({{"id", "meta-" + QString::number(++sequence)},
                              {"method", method},
                              {"params", params}});
}

QJsonObject result(Dispatcher& dispatcher, const QString& method,
                   const QJsonObject& params) {
  const QJsonObject answer = response(dispatcher, method, params);
  if (!answer.contains("result"))
    throw std::runtime_error((method + ": " +
                              QString::fromUtf8(QJsonDocument(answer).toJson(
                                  QJsonDocument::Compact)))
                                 .toStdString());
  return answer.value("result").toObject();
}

QSet<QString> names(const QJsonArray& rows) {
  QSet<QString> result;
  for (const QJsonValue& row : rows)
    result.insert(row.toObject().value("name").toString());
  return result;
}

// P-M1: every type of the profile registers in the worker process, its
// prototype builds without a TTool, and the catalog lists its controls.
void typesRegisterInTheWorker(Dispatcher& dispatcher) {
  const QJsonObject catalog = result(dispatcher, "assistants.types", {});
  require(catalog.value("profile") == "assistants-v1" &&
              catalog.value("multiplier_limit") == MetaMultiplierLimit,
          "The type catalog names another profile");
  QJsonObject byName;
  for (const QJsonValue& value : catalog.value("types").toArray())
    byName.insert(value.toObject().value("type").toString(), value);
  const QStringList assistants{"assistantLine", "assistantVanishingPoint",
                               "assistantEllipse", "assistantFisheye",
                               "assistantPerspective"};
  const QStringList replicators{"replicatorMirror", "replicatorGrid",
                                "replicatorAffine", "replicatorStar",
                                "replicatorJitter"};
  for (const QString& type : assistants + replicators) {
    const QJsonObject row = byName.value(type).toObject();
    require(!row.isEmpty(), type + " does not register in the worker");
    const bool replicator = replicators.contains(type);
    require(row.value("family") == (replicator ? "replicator" : "assistant"),
            type + " reports the wrong family");
    const QSet<QString> properties = names(row.value("properties").toArray());
    require(!properties.contains("enabled"),
            type + " lists enabled as a property");
    if (replicator)
      require(
          properties.contains("skipFirst") && properties.contains("skipLast"),
          type + " lacks skipFirst or skipLast");
    else
      require(properties.contains("magnetism"), type + " lacks magnetism");
    const bool jitter = type == "replicatorJitter";
    require(row.value("creatable").toBool() == !jitter &&
                row.value("refusal") ==
                    (jitter ? QJsonValue("nondeterministic") : QJsonValue()),
            type + " has the wrong creatable state");
  }
  const QJsonObject line = byName.value("assistantLine").toObject();
  require(names(line.value("points").toArray()) ==
              QSet<QString>{"a", "b", "grid0", "grid1"},
          "The line assistant lists other points");
  for (const QJsonValue& value : byName.value("replicatorStar")
                                     .toObject()
                                     .value("properties")
                                     .toArray()) {
    const QJsonObject property = value.toObject();
    if (property.value("name") != "count") continue;
    require(property.value("type") == "int" &&
                property.value("minimum").toDouble() >= 1 &&
                property.value("maximum").isDouble(),
            "The star count is not a bounded integer");
  }
  require(result(dispatcher, "assistants.types", {}) == catalog,
          "The type catalog is not deterministic");
  require(response(dispatcher, "assistants.types", {{"extra", 1}})
                  .value("error")
                  .toObject()
                  .value("code") == "invalid_params",
          "assistants.types accepts an unknown argument");
}

}  // namespace

void runAutomationMetaTests(Context& context) {
  Dispatcher dispatcher(context);
  typesRegisterInTheWorker(dispatcher);
}

}  // namespace GroundzeroAutomation
