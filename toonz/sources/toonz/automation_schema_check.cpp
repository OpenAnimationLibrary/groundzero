#include "automation_schema_check.h"

#include <QHash>
#include <QJsonArray>
#include <QRegularExpression>

#include <cmath>

namespace GroundzeroAutomation {
namespace {

void validateValue(const QJsonValue& value, const QJsonObject& schema,
                   const QString& path, int depth);

void reject(const QString& path, const QString& reason) {
  throw Error("invalid_params", path + ": " + reason);
}

bool hasType(const QJsonValue& value, const QString& type) {
  static const QHash<QString, QJsonValue::Type> types = {
      {"object", QJsonValue::Object}, {"array", QJsonValue::Array},
      {"string", QJsonValue::String}, {"boolean", QJsonValue::Bool},
      {"null", QJsonValue::Null},     {"number", QJsonValue::Double},
      {"integer", QJsonValue::Double}};
  auto expected = types.constFind(type);
  if (expected == types.constEnd() || value.type() != expected.value())
    return false;
  if (!value.isDouble()) return true;
  if (!std::isfinite(value.toDouble())) return false;
  return type != "integer" || std::floor(value.toDouble()) == value.toDouble();
}

void validateAlternatives(const QJsonValue& value,
                          const QJsonArray& alternatives, const QString& path,
                          int depth) {
  int matches = 0;
  for (const QJsonValue& candidate : alternatives) {
    try {
      validateValue(value, candidate.toObject(), path, depth + 1);
      ++matches;
    } catch (const Error& error) {
      if (error.code != "invalid_params") throw;
    }
  }
  if (matches != 1)
    reject(path, "Value must match exactly one supported shape.");
}

void validateObject(const QJsonObject& value, const QJsonObject& schema,
                    const QString& path, int depth) {
  const QJsonObject properties = schema.value("properties").toObject();
  for (const QJsonValue& key : schema.value("required").toArray())
    if (!value.contains(key.toString()))
      reject(path, "Missing field: " + key.toString());
  for (auto it = value.constBegin(); it != value.constEnd(); ++it) {
    if (!properties.contains(it.key())) {
      if (schema.value("additionalProperties") == QJsonValue(false))
        reject(path, "Unknown field: " + it.key());
      continue;
    }
    validateValue(it.value(), properties.value(it.key()).toObject(),
                  path + "." + it.key(), depth + 1);
  }
}

void validateArray(const QJsonArray& value, const QJsonObject& schema,
                   const QString& path, int depth) {
  if (schema.contains("minItems") &&
      value.size() < schema.value("minItems").toInt())
    reject(path, "Too few array items.");
  if (schema.contains("maxItems") &&
      value.size() > schema.value("maxItems").toInt())
    reject(path, "Too many array items.");
  if (!schema.value("items").isObject()) return;
  for (int index = 0; index < value.size(); ++index)
    validateValue(value.at(index), schema.value("items").toObject(),
                  path + "[" + QString::number(index) + "]", depth + 1);
}

void validateChoices(const QJsonValue& value, const QJsonObject& schema,
                     const QString& path) {
  if (schema.contains("type") &&
      !hasType(value, schema.value("type").toString()))
    reject(path, "Expected type " + schema.value("type").toString());
  if (schema.contains("enum") &&
      !schema.value("enum").toArray().contains(value))
    reject(path, "Value is not in the supported enumeration.");
  if (schema.contains("const") && schema.value("const") != value)
    reject(path, "Value does not match the required constant.");
}

int codePoints(const QString& value, const QString& path) {
  int size = 0;
  for (int index = 0; index < value.size(); ++index) {
    const QChar unit = value.at(index);
    if (unit.isHighSurrogate()) {
      if (++index == value.size() || !value.at(index).isLowSurrogate())
        reject(path, "String contains an unpaired Unicode surrogate.");
    } else if (unit.isLowSurrogate()) {
      reject(path, "String contains an unpaired Unicode surrogate.");
    }
    ++size;
  }
  return size;
}

// The dispatcher validates on one thread, so the cache needs no lock.
const QRegularExpression& wholeStringPattern(const QString& pattern) {
  static QHash<QString, QRegularExpression> compiled;
  auto found = compiled.find(pattern);
  if (found == compiled.end()) {
    const QRegularExpression expression(
        QRegularExpression::anchoredPattern(pattern));
    if (!expression.isValid())
      throw Error("internal_error",
                  "A published schema pattern is not a valid expression.");
    found = compiled.insert(pattern, expression);
  }
  return found.value();
}

void validateString(const QString& value, const QJsonObject& schema,
                    const QString& path) {
  const int size = codePoints(value, path);
  if (schema.contains("minLength") && size < schema.value("minLength").toInt())
    reject(path, "String is too short.");
  if (schema.contains("maxLength") && size > schema.value("maxLength").toInt())
    reject(path, "String is too long.");
  if (schema.contains("pattern") &&
      !wholeStringPattern(schema.value("pattern").toString())
           .match(value)
           .hasMatch())
    reject(path, "String does not match its published pattern.");
}

void validateNumber(double value, const QJsonObject& schema,
                    const QString& path) {
  if (schema.contains("minimum") && value < schema.value("minimum").toDouble())
    reject(path, "Number is below the supported minimum.");
  if (schema.contains("maximum") && value > schema.value("maximum").toDouble())
    reject(path, "Number is above the supported maximum.");
}

void validateValue(const QJsonValue& value, const QJsonObject& schema,
                   const QString& path, int depth) {
  if (depth > 32) reject(path, "JSON nesting exceeds the supported limit.");
  if (schema.contains("oneOf"))
    validateAlternatives(value, schema.value("oneOf").toArray(), path, depth);
  validateChoices(value, schema, path);
  if (value.isObject()) validateObject(value.toObject(), schema, path, depth);
  if (value.isArray()) validateArray(value.toArray(), schema, path, depth);
  if (value.isString()) validateString(value.toString(), schema, path);
  if (value.isDouble()) validateNumber(value.toDouble(), schema, path);
}

}  // namespace

void validate(const QJsonValue& value, const QJsonObject& schema,
              const QString& path, int depth) {
  validateValue(value, schema, path, depth);
}

int unicodeLength(const QString& value, const QString& path) {
  return codePoints(value, path);
}

}  // namespace GroundzeroAutomation
