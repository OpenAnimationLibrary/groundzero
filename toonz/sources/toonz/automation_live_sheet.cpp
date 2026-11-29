#include "automation_live_sheet.h"

#include "automation_live.h"
#include "automation_live_core.h"
#include "automation_live_protocol.h"
#include "automation_live_sheet_undo.h"
#include "automation_rig.h"

#include <QSet>

#include <algorithm>
#include <cmath>

namespace GroundzeroAutomation {
namespace Live {
namespace {

// The worker catalogs that hold the detached tools the sheet mirrors.
const QJsonArray& detachedCatalog() {
  static const QJsonArray catalog = []() {
    QJsonArray result;
    for (const QJsonArray& part :
         {sceneOperations(), sheetOperations(), rigOperations()})
      for (const QJsonValue& entry : part) result.append(entry);
    return result;
  }();
  return catalog;
}

[[noreturn]] void badNarrowing(const SchemaNarrowing& narrowing,
                               const QString& why) {
  throw Error("native_error", "A live sheet narrowing of " +
                                  narrowing.path.join('.') + " " + why + ".");
}

QJsonValue boundValue(double value) {
  if (std::floor(value) == value) return QJsonValue(qint64(value));
  return QJsonValue(value);
}

// Removes every occurrence of `value` from `array`.
void removeAll(QJsonArray& array, const QJsonValue& value) {
  for (int index = array.size() - 1; index >= 0; --index)
    if (array.at(index) == value) array.removeAt(index);
}

// Removes the narrowing's values from an enumeration.
void removeValues(QJsonObject& schema, const SchemaNarrowing& narrowing) {
  QJsonArray values = schema.value("enum").toArray();
  for (const QString& value : narrowing.removed) {
    if (!values.contains(value))
      badNarrowing(narrowing, "names a value the enumeration lacks");
    removeAll(values, value);
  }
  if (values.isEmpty()) badNarrowing(narrowing, "would empty the enumeration");
  schema["enum"] = values;
}

// Removes the narrowing's properties from an object and its required list.
void removeProperties(QJsonObject& schema, const SchemaNarrowing& narrowing) {
  QJsonObject properties = schema.value("properties").toObject();
  QJsonArray required    = schema.value("required").toArray();
  for (const QString& name : narrowing.removed) {
    if (!properties.contains(name))
      badNarrowing(narrowing, "names a property the object lacks");
    properties.remove(name);
    removeAll(required, name);
  }
  schema["properties"] = properties;
  if (schema.contains("required")) schema["required"] = required;
}

// The constant `kind` of a oneOf alternative: a const or a one-value enum.
QString alternativeKind(const QJsonObject& alternative) {
  const QJsonObject kind =
      alternative.value("properties").toObject().value("kind").toObject();
  if (kind.value("const").isString()) return kind.value("const").toString();
  const QJsonArray values = kind.value("enum").toArray();
  return values.size() == 1 ? values.first().toString() : QString();
}

// Removes the oneOf alternatives whose kind the narrowing names.
int removeAlternatives(QJsonObject& schema, const SchemaNarrowing& narrowing) {
  if (!schema.value("oneOf").isArray()) return 0;
  QJsonArray kept;
  QSet<QString> matched;
  for (const QJsonValue& alternative : schema.value("oneOf").toArray()) {
    const QString kind = alternativeKind(alternative.toObject());
    if (narrowing.removed.contains(kind))
      matched.insert(kind);
    else
      kept.append(alternative);
  }
  for (const QString& kind : narrowing.removed)
    if (!matched.contains(kind))
      badNarrowing(narrowing, "names an alternative the oneOf lacks");
  if (kept.isEmpty()) badNarrowing(narrowing, "would empty the oneOf");
  schema["oneOf"] = kept;
  return 1;
}

// Applies the narrowing where its path ends.
int narrowHere(QJsonObject& schema, const SchemaNarrowing& narrowing) {
  if (narrowing.keyword == "enum") {
    if (!schema.value("enum").isArray()) return 0;
    removeValues(schema, narrowing);
    return 1;
  }
  if (narrowing.keyword == "properties") {
    if (!schema.value("properties").isObject()) return 0;
    removeProperties(schema, narrowing);
    return 1;
  }
  const QJsonValue current = schema.value(narrowing.keyword);
  if (!current.isDouble()) badNarrowing(narrowing, "names no detached bound");
  if (narrowing.value > current.toDouble())
    badNarrowing(narrowing, "would widen the detached bound");
  schema[narrowing.keyword] = boundValue(narrowing.value);
  return 1;
}

// Narrows `schema` at path[step..]; returns how many parts it changed.
int narrow(QJsonObject& schema, const SchemaNarrowing& narrowing, int step) {
  if (narrowing.keyword == "oneOf" && step == narrowing.path.size())
    return removeAlternatives(schema, narrowing);
  if (schema.contains("oneOf")) {
    QJsonArray alternatives = schema.value("oneOf").toArray();
    int changed             = 0;
    for (int index = 0; index < alternatives.size(); ++index) {
      QJsonObject alternative = alternatives.at(index).toObject();
      changed += narrow(alternative, narrowing, step);
      alternatives[index] = alternative;
    }
    schema["oneOf"] = alternatives;
    return changed;
  }
  if (step == narrowing.path.size()) return narrowHere(schema, narrowing);
  const QString& name     = narrowing.path.at(step);
  const QString container = name == "items" ? "items" : "properties";
  QJsonObject parent      = schema.value(container).toObject();
  QJsonObject child = name == "items" ? parent : parent.value(name).toObject();
  if (child.isEmpty()) return 0;
  const int changed = narrow(child, narrowing, step + 1);
  if (name == "items")
    schema["items"] = child;
  else {
    parent[name]         = child;
    schema["properties"] = parent;
  }
  return changed;
}

const SheetTool& sheetTool(const QString& method) {
  for (const SheetTool& tool : sheetTools())
    if ("live." + tool.mirrors == method) return tool;
  throw Error("invalid_params", "The live write is not in the catalog.");
}

}  // namespace

const QList<SheetTool>& sheetTools() {
  static const QList<SheetTool> tools = []() {
    QList<SheetTool> result;
    for (const QList<SheetTool>& domain :
         {cellsTools(), columnsTools(), settingsTools(), objectsTools(),
          cameraTools(), curvesTools()})
      result.append(domain);
    return result;
  }();
  return tools;
}

QJsonObject detachedDescriptor(const QString& name) {
  for (const QJsonValue& entry : detachedCatalog())
    if (entry.toObject().value("name") == name) return entry.toObject();
  throw Error("native_error",
              "The detached tool " + name + " is not in the worker catalog.");
}

QJsonObject projectInput(const QJsonObject& detachedInput,
                         const QList<SchemaNarrowing>& narrowing) {
  QJsonObject schema       = detachedInput;
  QJsonObject properties   = schema.value("properties").toObject();
  // remap_policy: the live twin of cells.retime refuses a remapped column by
  // name (time_remap_active) until a live remap edit is qualified.
  const QSet<QString> drop = {"document_id", "expected_revision", "sheet_path",
                              "operation_id", "remap_policy"};
  for (const QString& name : drop) properties.remove(name);
  QJsonArray required;
  for (const QJsonValue& name : schema.value("required").toArray())
    if (!drop.contains(name.toString())) required.append(name);
  const QJsonObject live = liveWriteProperties();
  for (auto it = live.begin(); it != live.end(); ++it) {
    properties.insert(it.key(), it.value());
    required.append(it.key());
  }
  schema["properties"] = properties;
  schema["required"]   = required;
  for (const SchemaNarrowing& bound : narrowing)
    if (!narrow(schema, bound, 0)) badNarrowing(bound, "matches no property");
  return schema;
}

QJsonObject sheetDescriptor(const SheetTool& tool) {
  const QJsonObject detached   = detachedDescriptor(tool.mirrors);
  QJsonObject annotations      = detached.value("annotations").toObject();
  annotations["readOnlyHint"]  = false;
  annotations["openWorldHint"] = false;
  return {{"name", "live." + tool.mirrors},
          {"description", tool.description},
          {"inputSchema", projectInput(detached.value("inputSchema").toObject(),
                                       tool.narrowing)},
          {"annotations", annotations}};
}

void admitSheetWrite(SceneState& state, const QStringList& busyReasons,
                     const QJsonObject& params) {
  requireWritable(state, params);
  const QStringList busy = sheetBusyReasons(busyReasons);
  if (!busy.isEmpty())
    throw Error("gui_busy",
                "The person is editing what this tool changes. Reinspect "
                "after the gesture or the settings window closes.",
                {{"reasons", QJsonArray::fromStringList(busy)}});
  requireDocumentFresh(state, params);
}

QJsonObject runSheetTool(SceneState& state, const QString& method,
                         const QJsonObject& params) {
  const SheetTool& tool = sheetTool(method);
  admitSheetWrite(state, tool.busyReasons, params);
  const SheetOutcome outcome = tool.apply(state, params);
  // The edit may have changed a membership; the refresh retires the old
  // handles first, so the result's handles are valid after the edit.
  refreshScene(state);
  QJsonObject result = outcome.fields ? outcome.fields(state) : QJsonObject();
  const bool added   = outcome.history.value("entries_added").toInt() > 0;
  result["changed"]  = added;
  result["undo_entry_added"]   = added;
  result["before_fingerprint"] = params.value("expected_fingerprint");
  result["after_fingerprint"]  = documentFingerprint(state);
  result["observation_serial"] =
      refreshScene(state).value("observation_serial");
  result["history"] = outcome.history;
  if (!outcome.contextReset.isEmpty())
    result["context_reset"] = outcome.contextReset;
  return result;
}

QString LiveNames::object(TStageObject* object) {
  return objectHandle(m_state, object);
}

QString LiveNames::level(TXshLevel* level) {
  return levelHandle(m_state, level);
}

}  // namespace Live
}  // namespace GroundzeroAutomation
