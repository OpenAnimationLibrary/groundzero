#include "automation.h"
#include "automation_expression.h"
#include "automation_fx.h"
#include "automation_files.h"
#include "automation_scene_host.h"
#include "automation_fx_profile.h"
#include "automation_fx_journal.h"
#include "automation_fx_parameter.h"
#include "automation_macro.h"
#include "tmacrofx.h"
#include "tseexprfx.h"

#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "tfx.h"
#include "tconst.h"
#include "tfxattributes.h"
#include "tnotanimatableparam.h"
#include "tparamcontainer.h"
#include "tparamset.h"
#include "tstream.h"
#include "trasterfx.h"
#include "tzeraryfx.h"
#include "toonz/fxdag.h"
#include "toonz/tcolumnfx.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"
#include "toonz/txshzeraryfxcolumn.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QTemporaryDir>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <set>
#include <vector>

namespace GroundzeroAutomation {
namespace {

const QStringList& allowedTypes() { return automationFxProfileTypes(); }

QJsonObject stringSchema() { return {{"type", "string"}, {"minLength", 1}}; }

QJsonObject frameSchema() {
  return {{"type", "integer"},
          {"minimum", 0},
          {"maximum", 1000000},
          {"description", "Zero-based scene frame."}};
}

FxDag* dag(Document& document) {
  return document.scene->getXsheet()->getFxDag();
}

TFx* parameterFx(TFx* fx) {
  auto* wrapper = dynamic_cast<TZeraryColumnFx*>(fx);
  if (!wrapper) return fx;
  if (!wrapper->getZeraryFx())
    throw Error("INVALID_GRAPH", "Generator column has no effect.");
  return wrapper->getZeraryFx();
}

std::set<TFx*> sheetMembers(TXsheet* sheet) {
  std::set<TFx*> members;
  FxDag* graph = sheet->getFxDag();
  graph->getInternalFxs()->getFxs(members);
  members.insert(graph->getXsheetFx());
  for (int index = 0; index < graph->getOutputFxCount(); ++index)
    members.insert(graph->getOutputFx(index));
  for (int index = 0; index < sheet->getColumnCount(); ++index) {
    TXshColumn* column = sheet->getColumn(index);
    if (column && column->getFx()) members.insert(column->getFx());
  }
  return members;
}

std::set<TFx*> sceneMembers(ToonzScene& scene) {
  return sheetMembers(scene.getXsheet());
}

std::set<TFx*> graphMembers(Document& document) {
  return sceneMembers(*document.scene);
}

size_t graphNodeCount(Document& document) {
  const auto members = graphMembers(document);
  size_t count       = members.size();
  for (TFx* fx : members) {
    auto* macro = dynamic_cast<TMacroFx*>(fx);
    if (!macro) continue;
    const size_t children = macro->getFxs().size();
    if (children < 2 || children > 64)
      throw Error("INVALID_MACRO",
                  "Macro members exceed the admitted profile.");
    count += children;
  }
  return count;
}

TFx* ownedFx(Document& document, const QString& id) {
  TFx* fx = document.fx(id);
  if (graphMembers(document).count(fx) == 0) {
    document.effects.remove(id);
    throw Error("STALE_ENTITY", "Effect no longer belongs to this document.",
                {{"fx_id", id}});
  }
  return fx;
}

void requireEditable(TFx* fx) {
  const QString type = QString::fromStdString(parameterFx(fx)->getFxType());
  if (!allowedTypes().contains(type))
    throw Error("UNSUPPORTED_FX",
                "Effect is outside the builtin automation profile.",
                {{"type", type}});
}

TStageObject* columnObject(TXsheet* sheet, TColumnFx* fx) {
  return sheet->getStageObjectTree()->getStageObject(
      TStageObjectId::ColumnId(fx->getColumnIndex()), false);
}

TStageObject* columnObject(Document& document, TColumnFx* fx) {
  return columnObject(document.scene->getXsheet(), fx);
}

void requireColumnEditable(TXsheet* sheet, TFx* fx) {
  auto* column = dynamic_cast<TColumnFx*>(fx);
  if (!column) return;
  TStageObject* object = columnObject(sheet, column);
  if (!object || !column->getXshColumn())
    throw Error("INVALID_GRAPH",
                "Column effect is missing its column or stage object.");
  if (object->isLocked() || column->getXshColumn()->isLocked())
    throw Error("locked",
                "Unlock the column and stage object before modifying it.");
}

void requireColumnEditable(Document& document, TFx* fx) {
  requireColumnEditable(document.scene->getXsheet(), fx);
}

// The name of a curve of param that the editor has locked, or a null
// string. A lock is editor session state (TDoubleParam::isEditorLocked); the
// worker refuses to change a locked curve as the Function Editor does.
QString lockedCurve(TParam* param, const QString& name, int depth = 0) {
  if (auto* number = dynamic_cast<TDoubleParam*>(param))
    return number->isEditorLocked() ? name : QString();
  auto* set = dynamic_cast<TParamSet*>(param);
  if (!set || depth > 16) return {};
  for (int index = 0; index < set->getParamCount(); ++index) {
    const QString locked = lockedCurve(
        set->getParam(index).getPointer(),
        name + "." + QString::fromStdString(set->getParamName(index)),
        depth + 1);
    if (!locked.isNull()) return locked;
  }
  return {};
}

void requireUnlockedCurve(TParam* param, const QString& name,
                          const QString& fxId) {
  const QString channel = lockedCurve(param, name);
  if (channel.isNull()) return;
  throw Error("locked", "The curve is locked in the editor; unlock it first.",
              {{"reason", "curve_locked"},
               {"fx_id", fxId},
               {"parameter", name},
               {"channel", channel}});
}

void requireUnlockedCurve(Document& document, TFx* fx, TParam* param,
                          const QString& name) {
  requireUnlockedCurve(param, name, document.idForFx(fx));
}

void requireUnlockedCurves(Document& document, TFx* fx) {
  TParamContainer* params = parameterFx(fx)->getParams();
  for (int index = 0; index < params->getParamCount(); ++index)
    requireUnlockedCurve(document, fx, params->getParam(index),
                         QString::fromStdString(params->getParamName(index)));
}

// The nodes that share fx's parameters, fx included, in ring order. A
// parameter edit of one is an edit of all, so each must be editable.
std::vector<TFx*> linkedNodes(TFx* fx) {
  TFx* native = parameterFx(fx);
  std::vector<TFx*> nodes{fx};
  TFx* member = native->getLinkedFx();
  for (int guard = 0; member && member != native && guard < 1024; ++guard) {
    auto* zerary = dynamic_cast<TZeraryFx*>(member);
    nodes.push_back(zerary && zerary->getColumnFx() ? zerary->getColumnFx()
                                                    : member);
    member = member->getLinkedFx();
  }
  return nodes;
}

// Every member of fx's linked group is in an unlocked column; the result's
// affected_fx_ids lists them in creation order with the group id.
void requireLinkedEditable(TXsheet* sheet, TFx* fx) {
  for (TFx* node : linkedNodes(fx)) requireColumnEditable(sheet, node);
}

void requireLinkedEditable(Document& document, TFx* fx) {
  requireLinkedEditable(document.scene->getXsheet(), fx);
}

void addAffected(Document& document, TFx* fx, QJsonObject& result) {
  const QJsonValue group = automationFxLinkedGroup(document, fx);
  result["linked_group_id"] =
      group.isNull() ? QJsonValue() : group.toObject().value("group_id");
  result["affected_fx_ids"] = group.isNull()
                                  ? QJsonArray{document.idForFx(fx)}
                                  : group.toObject().value("fx_ids").toArray();
}

// Names the affected effect in a constraint failure raised by action.
template <typename Action>
auto constraintForFx(Document& document, TFx* node, Action action) {
  try {
    return action();
  } catch (Error& error) {
    if (error.code == "PARAMETER_CONSTRAINT")
      error.details.insert("fx_id", document.idForFx(node));
    throw;
  }
}

// A SeExpr effect cannot exist while the worker's function registry is not
// the pinned one (its profile refuses it), so the type is unavailable here,
// as a catalog and a recipe report one that is not registered. It is the
// answer of fx.create and of scene.open for a package that holds one.
void validateAvailableEffect(TFx* fx) {
  try {
    validateAutomationFxProfile(fx);
  } catch (const Error& error) {
    if (error.code != "PARAMETER_CONSTRAINT" ||
        error.details.value("reason").toString() != "registry_changed")
      throw;
    throw Error(
        "UNAVAILABLE_FX",
        "The worker's SeExpr function registry is not the one "
        "procedure policy 1 pins, so this effect is not available.",
        {{"type", QString::fromStdString(fx->getFxType())},
         {"cause", "registry_changed"}});
  }
}

TFxP makeEffect(const QString& type) {
  if (!allowedTypes().contains(type))
    throw Error("UNSUPPORTED_FX",
                "Effect creation requires an allowed builtin type.",
                {{"type", type}});
  std::vector<TFxInfo> registered;
  TFx::listFxs(registered);
  const std::string name = type.toStdString();
  const auto found       = std::find_if(
      registered.begin(), registered.end(),
      [&name](const TFxInfo& info) { return info.m_name == name; });
  if (found == registered.end())
    throw Error("UNAVAILABLE_FX",
                "Builtin effect is not registered in this worker.",
                {{"type", type}});
  // TPersist never falls back to TFx's external-program factory.
  std::unique_ptr<TPersist> object(TPersist::create(name));
  TFx* fx = dynamic_cast<TFx*>(object.get());
  if (!fx || fx->getFxType() != name)
    throw Error("NATIVE_FAILURE",
                "Builtin factory returned an unexpected effect.");
  validateAvailableEffect(fx);
  object.release();
  return TFxP(fx);
}

bool typeAvailable(const QString& type) {
  try {
    makeEffect(type);
    return true;
  } catch (const Error& error) {
    if (error.code != "UNAVAILABLE_FX") throw;
    return false;
  }
}

TFxP makeOutput() {
  // The registered factory constructs inside toonzlib; its constructor is not
  // part of that DLL's public API on Windows.
  std::unique_ptr<TPersist> object(TPersist::create("Toonz_outputFx"));
  auto* output = dynamic_cast<TOutputFx*>(object.get());
  if (!output || output->getFxType() != "Toonz_outputFx")
    throw Error("NATIVE_FAILURE",
                "Native output factory returned an unexpected effect.");
  TFxP effect(output);
  object.release();
  return effect;
}

QJsonObject profileSchema(TFx* fx, TParam* param, const QString& name) {
  return automationFxParameterSchema(parameterFx(fx), param,
                                     name.toStdString());
}

// The value fx.parameter.* reports at frame; null for a parameter no kind
// takes.
QJsonValue parameterValue(TFx* fx, TParam* param, const QString& name,
                          double frame) {
  const AutomationFxParameterKind* kind =
      automationFxKindOf(parameterFx(fx), param, name.toStdString());
  return kind ? kind->value(param, frame) : QJsonValue();
}

QJsonObject parameterDescription(TFx* fx, TParam* param, const QString& name,
                                 double frame) {
  const QJsonObject schema = profileSchema(fx, param, name);
  QJsonObject result =
      automationFxParameterFacts(parameterFx(fx), param, name.toStdString());
  result.insert("name", name);
  result.insert("animatable", param->isAnimatable());
  result.insert("supported", !schema.isEmpty());
  result.insert("schema", schema);
  if (schema.isEmpty()) {
    result["unsupported_reason"] =
        "Complex or external-resource parameter is not editable.";
    return result;
  }
  result["value"] = parameterValue(fx, param, name, frame);
  QJsonArray keys;
  std::set<double> frames;
  param->getKeyframes(frames);
  for (double key : frames) keys.append(key);
  result["keyframes"] = keys;
  return result;
}

QJsonArray parameterDescriptions(TFx* fx, double frame) {
  QJsonArray result;
  TParamContainer* params = parameterFx(fx)->getParams();
  for (int index = 0; index < params->getParamCount(); ++index) {
    const TParamVar* entry = params->getParamVar(index);
    if (entry->isHidden() || entry->isObsolete() ||
        automationFxPrivateWriter(parameterFx(fx), entry->getName()) ||
        automationFxHiddenParameter(parameterFx(fx), entry->getName()))
      continue;
    result.append(parameterDescription(fx, entry->getParam(),
                                       QString::fromStdString(entry->getName()),
                                       frame));
  }
  return result;
}

// The group a port belongs to and its position in it, or null. fx is the
// effect that owns the port.
QJsonValue portGroup(TFx* fx, TFxPort* port) {
  const int group = port->getGroupIndex();
  if (group < 0 || group >= fx->dynamicPortGroupsCount()) return QJsonValue();
  const TFxPortDG* ports = fx->dynamicPortGroup(group);
  const auto& members    = ports->ports();
  const auto found       = std::find(members.begin(), members.end(), port);
  return QJsonObject{{"prefix", QString::fromStdString(ports->portsPrefix())},
                     {"position", static_cast<int>(found - members.begin())}};
}

// sourceName names each connected source; without it sources are omitted.
QJsonArray portsDescription(
    TFx* node, const std::function<QString(TFx*)>& sourceName = {}) {
  TFx* fx = parameterFx(node);
  QJsonArray ports;
  for (int index = 0; index < fx->getInputPortCount(); ++index) {
    TFxPort* port = fx->getInputPort(index);
    QJsonObject entry{
        {"name", QString::fromStdString(fx->getInputPortName(index))},
        {"type", "raster"},
        {"control", port->isaControlPort()},
        {"connected", port->isConnected()},
        {"group", portGroup(fx, port)}};
    if (sourceName && port->isConnected())
      entry["source_fx_id"] = sourceName(port->getFx());
    ports.append(entry);
  }
  return ports;
}

// A node's dynamic port groups: prefix, the native minimum, the most
// fx.port_group.set accepts and whether the worker edits the group.
QJsonArray portGroupsDescription(TFx* node) {
  TFx* fx = parameterFx(node);
  QJsonArray groups;
  for (int group = 0; group < fx->dynamicPortGroupsCount(); ++group) {
    const TFxPortDG* ports = fx->dynamicPortGroup(group);
    const int maximum      = automationFxPortGroupMaximum(
        fx->getFxType(), ports->portsPrefix());
    groups.append(
        QJsonObject{{"prefix", QString::fromStdString(ports->portsPrefix())},
                    {"min_ports", ports->minPortsCount()},
                    {"max_ports", std::max(maximum, ports->minPortsCount())},
                    {"editable", maximum > 0}});
  }
  return groups;
}

// A catalog entry is a summary (identity, origin, parameter count, replay
// class and seeds) unless the call named the type; named entries carry the ports,
// authoring operations, parameter descriptors and the profile's rules.
QJsonObject catalogEntry(const QString& type, const EffectFactory& factory,
                         bool full) {
  TFxP fx                     = factory(type);
  const QJsonArray parameters = parameterDescriptions(fx.getPointer(), 0);
  const std::string plugin    = fx->getPluginId();
  QJsonObject entry{
      {"type", type},
      {"available", true},
      {"origin",
       QJsonObject{
           {"kind", "builtin"},
           {"plugin_id", plugin.empty()
                             ? QJsonValue()
                             : QJsonValue(QString::fromStdString(plugin))}}},
      {"hidden", TFx::getFxInfo(type.toStdString()).m_isHidden},
      {"native_fx_version", fx->getFxVersion()},
      {"generator", dynamic_cast<TZeraryFx*>(fx.getPointer()) != nullptr},
      {"parameter_count", parameters.size()},
      {"parameters_listed", full}};
  const QJsonObject profile = automationFxProfileDescription(type);
  if (!full) {
    for (const char* key : {"replay_class", "seed_parameters"})
      entry.insert(key, profile.value(key));
    return entry;
  }
  entry.insert("authoring", QJsonArray{"rename", "enabled.set", "duplicate",
                                       "preset.save", "preset.apply"});
  entry.insert("ports", portsDescription(fx.getPointer()));
  entry.insert("port_groups", portGroupsDescription(fx.getPointer()));
  entry.insert("parameters", parameters);
  for (auto field = profile.begin(); field != profile.end(); ++field)
    entry.insert(field.key(), field.value());
  return entry;
}

// The admitted types a call asks for, in catalog order; all without types.
QStringList requestedTypes(const QJsonObject& params) {
  if (!params.contains("types")) return allowedTypes();
  QStringList requested;
  for (const QJsonValue& type : params.value("types").toArray())
    requested.append(type.toString());
  QStringList unknown;
  for (const QString& type : requested)
    if (!allowedTypes().contains(type)) unknown.append(type);
  if (!unknown.isEmpty())
    throw Error("invalid_params", "types names effects outside the profile.",
                {{"types", QJsonArray::fromStringList(unknown)}});
  QStringList result;
  for (const QString& type : allowedTypes())
    if (requested.contains(type)) result.append(type);
  return result;
}

constexpr int kCatalogPage = 64;

// Without types: summary entries, kCatalogPage a page; next_offset is null on
// the last page. With types: full entries for those types, in one page.
QJsonValue effectCatalog(const EffectFactory& factory,
                         const QJsonObject& params) {
  const bool named = params.contains("types");
  if (named && (params.contains("offset") || params.contains("limit")))
    throw Error("invalid_params",
                "offset and limit page the catalog; they cannot be combined "
                "with types.");
  const QStringList all = requestedTypes(params);
  const int offset      = integerParam(params, "offset", 0, 4096, 0);
  const int limit =
      integerParam(params, "limit", 1, kCatalogPage, kCatalogPage);
  if (offset > 0 && offset >= all.size())
    throw Error("invalid_params", "offset is past the last effect type.",
                {{"type_count", all.size()}});
  const int end =
      named ? all.size() : std::min<int>(all.size(), offset + limit);
  QJsonArray effects;
  for (int index = offset; index < end; ++index) {
    const QString& type = all.at(index);
    try {
      effects.append(catalogEntry(type, factory, named));
    } catch (const Error& error) {
      if (error.code != "UNAVAILABLE_FX") throw;
      effects.append(QJsonObject{
          {"type", type}, {"available", false}, {"reason", error.message}});
    }
  }
  return QJsonObject{{"profile", automationFxProfileName()},
                     {"menu_categories", "not_reported"},
                     {"external_dependencies", QJsonArray{}},
                     {"effects", effects},
                     {"next_offset", end < all.size() ? QJsonValue(end)
                                                      : QJsonValue()},
                     {"output_creation_type", "output"}};
}

QJsonArray diagnostics(TFx* fx) { return automationFxProfileDiagnostics(fx); }

QJsonObject describeNamedFx(TFx* fx, FxDag* graph,
                            const AutomationFxNames& names) {
  TFx* native = parameterFx(fx);
  QJsonObject result{{"fx_id", names.fx(fx)},
                     {"type", QString::fromStdString(native->getFxType())},
                     {"name", QString::fromStdWString(native->getName())},
                     {"enabled", fx->getAttributes()->isEnabled() &&
                                     native->getAttributes()->isEnabled()},
                     {"native_fx_version", native->getFxVersion()},
                     {"ports", portsDescription(fx, names.fx)},
                     {"port_groups", portGroupsDescription(fx)},
                     {"terminal", graph->getTerminalFxs()->containsFx(fx)},
                     {"diagnostics", diagnostics(native)}};
  if (auto* column = dynamic_cast<TColumnFx*>(fx)) {
    result["column_id"]         = names.column(column->getXshColumn());
    result["column_index"]      = column->getColumnIndex();
    result["generator_wrapper"] = dynamic_cast<TZeraryColumnFx*>(fx) != nullptr;
  }
  return result;
}

AutomationFxNames documentNames(Document& document) {
  return {
      [&document](TFx* fx) { return document.idForFx(fx); },
      [&document](TXshColumn* column) { return document.idForColumn(column); }};
}

// graph is the sheet graph that holds fx; null means the current sheet's.
QJsonObject describeFx(Document& document, TFx* fx, FxDag* graph = nullptr) {
  if (!graph) graph = dag(document);
  QJsonObject result = describeNamedFx(fx, graph, documentNames(document));
  if (auto* macro = dynamic_cast<TMacroFx*>(fx))
    result["macro"] = describeAutomationMacro(document, macro);
  return result;
}

// Read-only documents describe effects outside the profile without their
// parameters or diagnostics.
QJsonObject reducedFx(Document& document, TFx* fx, FxDag* graph) {
  auto* wrapper = dynamic_cast<TZeraryColumnFx*>(fx);
  TFx* native = wrapper && wrapper->getZeraryFx() ? wrapper->getZeraryFx() : fx;
  QJsonObject result{
      {"fx_id", document.idForFx(fx)},
      {"type", QString::fromStdString(native->getFxType())},
      {"name", QString::fromStdWString(native->getName())},
      {"enabled", fx->getAttributes()->isEnabled() &&
                      native->getAttributes()->isEnabled()},
      {"ports", portsDescription(fx, documentNames(document).fx)},
      {"terminal", graph->getTerminalFxs()->containsFx(fx)}};
  if (auto* column = dynamic_cast<TColumnFx*>(fx)) {
    TXshColumn* owner = column->getXshColumn();
    result["column_id"] =
        owner ? QJsonValue(document.idForColumn(owner)) : QJsonValue();
    result["column_index"]      = column->getColumnIndex();
    result["generator_wrapper"] = wrapper != nullptr;
  }
  return result;
}

QJsonValue nodePosition(TFx* fx) {
  const TPointD point = fx->getAttributes()->getDagNodePos();
  if (point == TConst::nowhere) return QJsonValue();
  return QJsonObject{{"x", point.x}, {"y", point.y}};
}

// Schematic placement, groups (innermost first) and the linked group, read
// from the journal's view of the top sheet.
void addLayout(QJsonObject& entry, const QJsonObject& view) {
  const QJsonObject state = view.value("nodes")
                                .toObject()
                                .value(entry.value("fx_id").toString())
                                .toObject();
  entry.insert("position", state.value("position"));
  entry.insert("group_ids", state.value("group_ids").toArray());
  entry.insert("linked_group_id", state.value("linked_group_id"));
}

QJsonArray linkedGroups(const QJsonObject& view) {
  QJsonArray groups;
  const QJsonObject linked = view.value("linked_groups").toObject();
  for (auto it = linked.begin(); it != linked.end(); ++it)
    groups.append(QJsonObject{{"group_id", it.key()}, {"fx_ids", it.value()}});
  return groups;
}

std::vector<TFx*> creationOrder(Document& document, TXsheet* sheet) {
  const std::set<TFx*> members = sheetMembers(sheet);
  std::vector<std::pair<quint64, TFx*>> ordered;
  for (TFx* fx : members)
    if (fx) ordered.push_back({automationFxSequence(document, fx), fx});
  std::sort(ordered.begin(), ordered.end());
  std::vector<TFx*> result;
  for (const auto& entry : ordered) result.push_back(entry.second);
  return result;
}

QJsonObject graphEntry(Document& document, TFx* fx, FxDag* graph) {
  QJsonObject entry;
  if (!document.readOnly) {
    entry = describeFx(document, fx, graph);
  } else {
    try {
      entry = fxAdmitted(fx) ? describeFx(document, fx, graph)
                             : reducedFx(document, fx, graph);
    } catch (const Error&) {
      entry = reducedFx(document, fx, graph);
    }
  }
  entry.insert("admission", fxAdmission(document, fx));
  return entry;
}

// sheet_path names a sub-xsheet instance; without it, the current sheet.
constexpr int kDefaultGraphPage   = 64;
constexpr int kMaximumGraphPage   = 512;
constexpr int kMaximumPageBytes   = 1024 * 1024;
constexpr int kMaximumGraphNodes  = 4096;
constexpr int kReadOnlyGraphNodes = 16384;

// A page after the first, or any page naming expected_revision, is bound to
// the revision the caller started from.
void requireGraphRevision(Document& document, const QJsonObject& params,
                          int offset) {
  const bool named = params.contains("expected_revision");
  if (!named && offset == 0) return;
  if (named &&
      params.value("expected_revision").toString() == document.revisionText())
    return;
  throw Error("stale_revision",
              named ? "The document changed since the first page; read "
                      "fx.graph again from offset 0."
                    : "Pages after the first need expected_revision.",
              {{"revision", document.revisionText()}});
}

// Every node a document counts toward its limit: effects and macro members.
int countedNodes(const std::vector<TFx*>& effects) {
  int count = 0;
  for (TFx* fx : effects) {
    ++count;
    if (auto* macro = dynamic_cast<TMacroFx*>(fx))
      count += static_cast<int>(macro->getFxs().size());
  }
  return count;
}

// What constrains a write to an effect's parameters, at most eight reasons:
// a locked column or an effect outside the profile refuses it, and a linked
// group (via its id) makes it a write to every member.
QJsonArray editConstraints(Document& document, TFx* fx,
                           const QJsonObject& entry) {
  QJsonArray constraints;
  auto add = [&constraints](const char* kind, const QJsonValue& via) {
    constraints.append(QJsonObject{
        {"kind", kind}, {"via", via}, {"parameters", QJsonValue()}});
  };
  const QJsonValue linked = automationFxLinkedGroup(document, fx);
  if (linked.isObject())
    add("linked_parameters", linked.toObject().value("group_id"));
  if (auto* column = dynamic_cast<TColumnFx*>(fx)) {
    TStageObject* object = columnObject(document, column);
    if ((object && object->isLocked()) ||
        (column->getXshColumn() && column->getXshColumn()->isLocked()))
      add("locked_column", entry.value("column_id"));
  }
  const QJsonValue admission = entry.value("admission");
  if (admission.isObject() && !admission.toObject().value("editable").toBool())
    add("outside_profile", QJsonValue());
  return constraints;
}

// The schematic and linked groups that have a member on this page.
QJsonArray pageGroups(const QJsonArray& groups, const QSet<QString>& page) {
  QJsonArray result;
  for (const QJsonValue& value : groups)
    for (const QJsonValue& member : value.toObject().value("fx_ids").toArray())
      if (page.contains(member.toString())) {
        result.append(value);
        break;
      }
  return result;
}

QJsonObject graphPage(Document& document, TXsheet* sheet, int offset,
                      int limit) {
  FxDag* graph   = sheet->getFxDag();
  const bool top = sheet == document.scene->getXsheet();
  const QJsonObject view =
      top ? automationFxGraphView(document) : QJsonObject();
  const std::vector<TFx*> ordered = creationOrder(document, sheet);
  QJsonArray effects;
  QSet<QString> page;
  for (size_t index = offset; index < ordered.size() && effects.size() < limit;
       ++index) {
    QJsonObject entry = graphEntry(document, ordered[index], graph);
    if (top) addLayout(entry, view);
    entry.insert("edit_constraints",
                 editConstraints(document, ordered[index], entry));
    page.insert(entry.value("fx_id").toString());
    effects.append(entry);
  }
  const int next = offset + effects.size();
  QJsonObject result{
      {"document_id", document.id},
      {"revision", document.revisionText()},
      {"effects", effects},
      {"total_effects", static_cast<int>(ordered.size())},
      {"node_count", countedNodes(ordered)},
      {"offset", offset},
      {"limit", limit},
      {"next_offset", next < static_cast<int>(ordered.size()) ? QJsonValue(next)
                                                              : QJsonValue()},
      {"limits", QJsonObject{{"nodes", document.readOnly ? kReadOnlyGraphNodes
                                                         : kMaximumGraphNodes},
                             {"page_bytes", kMaximumPageBytes}}},
      {"linked_groups",
       top ? pageGroups(linkedGroups(view), page) : QJsonArray()}};
  if (top)
    result.insert("groups", pageGroups(automationFxGroups(document), page));
  return result;
}

// sheet_path names a sub-xsheet instance; without it, the current sheet.
// Effects come a page at a time in creation order; next_offset is null on
// the last page.
QJsonValue inspectGraph(Document& document, const QJsonObject& params) {
  TXsheet* sheet =
      params.contains("sheet_path")
          ? resolveSheetPath(document, params.value("sheet_path").toArray())
          : document.scene->getXsheet();
  const int offset = integerParam(params, "offset", 0, 16384, 0);
  const int limit =
      integerParam(params, "limit", 1, kMaximumGraphPage, kDefaultGraphPage);
  requireGraphRevision(document, params, offset);
  if (!document.readOnly) validateAutomationFxGraph(*document.scene);
  FxDag* graph       = sheet->getFxDag();
  TFx* output        = graph->getCurrentOutputFx();
  QJsonObject result = graphPage(document, sheet, offset, limit);
  result.insert("xsheet_fx_id", document.idForFx(graph->getXsheetFx()));
  result.insert("current_output_fx_id",
                output ? QJsonValue(document.idForFx(output)) : QJsonValue());
  result.insert("delta_window", automationFxDeltaWindow(document));
  if (QJsonDocument(result).toJson(QJsonDocument::Compact).size() >
      kMaximumPageBytes)
    throw Error("resource_limit",
                "This fx.graph page exceeds 1 MiB; ask for a smaller limit.",
                {{"limit", "page_bytes"}});
  return result;
}

// Where a generator goes: the first slot after the last used column that
// holds no column object. The editor's placement (pasteFxs, AM-LF-1) takes
// the first free index even when a column made there (column.create) is
// still empty, which would drop that column's handle and keys (BUGS
// W6E-9); such columns are kept and the generator goes after them.
int generatorColumnIndex(TXsheet& sheet) {
  int index = sheet.getFirstFreeColumnIndex();
  while (index < sheet.getColumnCount() && sheet.getColumn(index)) ++index;
  return index;
}

// A generator takes the empty slot at `index` (insertGenerator): that
// slot's stage object goes away and no other column moves.
std::vector<ExpressionTextRewrite> planGeneratorColumn(Document& document,
                                                       TXsheet& sheet,
                                                       int index) {
  return planColumnRenumbering(
      &document, sheet,
      [index](int column) { return column == index ? -1 : column; },
      sheet.getStageObjectTree()->getStageObject(
          TStageObjectId::ColumnId(index), false));
}

void assignGrammar(TParam* param, TXsheet* sheet) {
  if (auto* number = dynamic_cast<TDoubleParam*>(param)) {
    sheet->getStageObjectTree()->setGrammar(number);
  } else if (auto* parameters = dynamic_cast<TParamSet*>(param)) {
    for (int index = 0; index < parameters->getParamCount(); ++index)
      assignGrammar(parameters->getParam(index).getPointer(), sheet);
  }
}

TFx* insertGenerator(Document& document, TFx* fx, int frameCount, int index,
                     const std::vector<ExpressionTextRewrite>& rewrites) {
  TXsheet* sheet             = document.scene->getXsheet();
  TXshZeraryFxColumnP column = new TXshZeraryFxColumn(frameCount);
  TZeraryColumnFx* wrapper   = column->getZeraryColumnFx();
  wrapper->setZeraryFx(fx);
  sheet->removeColumn(index);
  sheet->insertColumn(index, column.getPointer());
  applyExpressionTextRewrites(rewrites);
  // New nodes are deliberately disconnected; routing is a separate explicit
  // operation.
  dag(document)->removeFromXsheet(wrapper);
  sheet->updateFrameCount();
  if (sheet->getColumn(index) != column.getPointer() ||
      wrapper->getZeraryFx() != fx)
    throw Error("NATIVE_FAILURE",
                "Generator column insertion did not take effect.");
  return wrapper;
}

TFx* insertEffect(Context& context, Document& document, TFx* fx, int frames) {
  TXsheet* sheet = document.scene->getXsheet();
  for (int index = 0; index < fx->getParams()->getParamCount(); ++index)
    assignGrammar(fx->getParams()->getParam(index), sheet);
  std::vector<ExpressionTextRewrite> rewrites;
  const int generatorIndex = generatorColumnIndex(*sheet);
  if (dynamic_cast<TZeraryFx*>(fx))
    rewrites = planGeneratorColumn(document, *sheet, generatorIndex);
  context.markMutationStarted();
  // The editor's Create Output gives the node no fx id (CreateOutputFxUndo),
  // so a worker-made output saves none either (M15).
  auto* output = dynamic_cast<TOutputFx*>(fx);
  if (!output) dag(document)->assignUniqueId(fx);
  fx->setNewIdentifier();
  if (output)
    dag(document)->addOutputFx(output);
  else if (dynamic_cast<TZeraryFx*>(fx))
    fx = insertGenerator(document, fx, frames, generatorIndex, rewrites);
  else
    dag(document)->getInternalFxs()->addFx(fx);
  if (graphMembers(document).count(fx) == 0)
    throw Error("NATIVE_FAILURE",
                "Created effect was not inserted into the scene graph.");
  return fx;
}

QString authoringName(const QJsonObject& params);

QJsonValue createEffect(Context& context, Document& document,
                        const QJsonObject& params) {
  const QString type = requiredString(params, "type");
  const int frames   = integerParam(params, "frame_count", 1, 10000, 1);
  if (graphNodeCount(document) >= 4096)
    throw Error("RESOURCE_LIMIT",
                "The automation graph is limited to 4096 effect nodes.");
  TFxP effect = type == "output" ? makeOutput() : makeEffect(type);
  if (params.contains("name"))
    effect->setName(authoringName(params).toStdWString());
  return describeFx(
      document, insertEffect(context, document, effect.getPointer(), frames));
}

QString authoringName(const QJsonObject& params) {
  const QString name = requiredString(params, "name");
  if (name.toUcs4().size() > 256)
    throw Error("INVALID_PARAMS",
                "Effect names are limited to 256 Unicode characters.");
  for (QChar character : name)
    if (character.isNull() || character.category() == QChar::Other_Control)
      throw Error("INVALID_PARAMS",
                  "Effect names cannot contain control characters.");
  return name;
}

QJsonValue renameEffect(Context& context, Document& document,
                        const QJsonObject& params) {
  TFx* fx = ownedFx(document, requiredString(params, "fx_id"));
  if (!dynamic_cast<TMacroFx*>(fx)) requireEditable(fx);
  requireColumnEditable(document, fx);
  const auto name    = authoringName(params).toStdWString();
  TFx* native        = parameterFx(fx);
  const bool changed = native->getName() != name;
  if (changed) {
    context.markMutationStarted();
    native->setName(name);
    if (native->getName() != name)
      throw Error("NATIVE_FAILURE",
                  "Native effect rename did not take effect.");
  }
  auto result       = describeFx(document, fx);
  result["changed"] = changed;
  return result;
}

QJsonValue enableEffect(Context& context, Document& document,
                        const QJsonObject& params) {
  TFx* fx = ownedFx(document, requiredString(params, "fx_id"));
  requireEditable(fx);
  requireColumnEditable(document, fx);
  if (!params.value("enabled").isBool())
    throw Error("INVALID_PARAMS", "enabled must be a boolean.");
  const bool enabled = params.value("enabled").toBool();
  TFx* native        = parameterFx(fx);
  const bool changed = fx->getAttributes()->isEnabled() != enabled ||
                       native->getAttributes()->isEnabled() != enabled;
  if (changed) {
    context.markMutationStarted();
    fx->getAttributes()->enable(enabled);
    native->getAttributes()->enable(enabled);
  }
  if (fx->getAttributes()->isEnabled() != enabled ||
      native->getAttributes()->isEnabled() != enabled)
    throw Error("NATIVE_FAILURE",
                "Native effect enable state did not take effect.");
  auto result       = describeFx(document, fx);
  result["enabled"] = enabled;
  result["changed"] = changed;
  return result;
}

// A new effect of native's type with its parameters. A SeExpr effect's
// parameters follow its program, so only its own clone rebuilds the controls
// of the document (w8-procedures section 4); the clone's schematic attributes
// stay behind, as a fresh effect has none.
TFxP duplicateNative(TFx* native, const QString& type) {
  if (!dynamic_cast<TFxSeExprSource*>(native)) {
    TFxP copy = makeEffect(type);
    copy->setFxVersion(native->getFxVersion());
    copy->getParams()->copy(native->getParams());
    return copy;
  }
  TFxP copy(native->clone(false));
  copy->setFxVersion(native->getFxVersion());
  *copy->getAttributes() = TFxAttributes();
  return copy;
}

QJsonValue duplicateEffect(Context& context, Document& document,
                           const QJsonObject& params) {
  TFx* source = ownedFx(document, requiredString(params, "fx_id"));
  requireEditable(source);
  requireColumnEditable(document, source);
  const int frames = integerParam(params, "frame_count", 1, 10000, 1);
  if (graphNodeCount(document) >= 4096)
    throw Error("RESOURCE_LIMIT",
                "The automation graph is limited to 4096 effect nodes.");
  TFx* native = parameterFx(source);
  if (params.contains("frame_count") && !dynamic_cast<TZeraryFx*>(native))
    throw Error("INVALID_PARAMS",
                "frame_count applies only to a duplicated generator.");
  const auto type = QString::fromStdString(native->getFxType());
  const auto name = params.contains("name")
                        ? authoringName(params).toStdWString()
                        : native->getName();
  constraintForFx(document, source,
                  [native] { validateAutomationFxProfile(native); });
  TFxP copy = duplicateNative(native, type);
  copy->setName(name);
  const bool enabled = source->getAttributes()->isEnabled() &&
                       native->getAttributes()->isEnabled();
  copy->getAttributes()->enable(enabled);
  TFx* inserted = insertEffect(context, document, copy.getPointer(), frames);
  inserted->getAttributes()->enable(enabled);
  auto result            = describeFx(document, inserted);
  result["source_fx_id"] = document.idForFx(source);
  result["enabled"]      = enabled;
  result["changed"]      = true;
  return result;
}

constexpr qint64 maximumPresetBytes = 1024 * 1024;

struct PublishedPreset final {
  QJsonObject manifest;
  QByteArray manifestBytes;
};

std::map<QString, PublishedPreset> publishedPresets;

QByteArray presetDigest(const QByteArray& bytes) {
  return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
}

void requirePresetKeyBudget(TFx* fx) {
  std::vector<TParam*> pending;
  for (int index = 0; index < fx->getParams()->getParamCount(); ++index)
    pending.push_back(fx->getParams()->getParam(index));
  qint64 keys = 0;
  int visited = 0;
  while (!pending.empty()) {
    TParam* param = pending.back();
    pending.pop_back();
    if (++visited > 4096)
      throw Error("RESOURCE_LIMIT", "Preset parameter structure is too large.");
    if (auto* number = dynamic_cast<TDoubleParam*>(param))
      keys += number->getKeyframeCount();
    if (auto* set = dynamic_cast<TParamSet*>(param))
      for (int index = 0; index < set->getParamCount(); ++index)
        pending.push_back(set->getParam(index).getPointer());
    if (keys > 4096)
      throw Error("RESOURCE_LIMIT", "Presets are limited to 4096 scalar keys.");
  }
}

QByteArray readPresetFile(const QString& path) {
  const QFileInfo info(path);
  if (!info.isFile() || info.isSymLink() ||
      info.canonicalFilePath() != QDir::cleanPath(path))
    throw Error("INVALID_PRESET", "Preset files must be regular owned files.");
  if (info.size() > maximumPresetBytes)
    throw Error("RESOURCE_LIMIT", "Preset files are limited to 1 MiB.");
  QFile file;
  if (openApprovedFile(file, path) != OpenResult::Opened)
    throw Error("PRESET_READ_FAILED", "Cannot open the preset file.");
  const QByteArray bytes = file.read(maximumPresetBytes + 1);
  if (file.error() != QFileDevice::NoError || bytes.size() != info.size())
    throw Error("PRESET_READ_FAILED", "Cannot read the complete preset file.");
  return bytes;
}

void writePresetFile(const QString& path, const QByteArray& bytes) {
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
      file.write(bytes) != bytes.size() || !file.flush())
    throw Error("PRESET_WRITE_FAILED", "Cannot write the private preset file.");
}

QByteArray saveNativePreset(TFx* fx, const QString& path) {
  validateAutomationFxProfile(fx);
  requirePresetKeyBudget(fx);
  try {
    TOStream stream(TFilePath(path.toStdWString()));
    if (!stream)
      throw Error("PRESET_WRITE_FAILED",
                  "Cannot create a native preset stream.");
    stream.setFullPrecision(true);
    fx->savePreset(stream);
  } catch (const TException&) {
    throw Error("PRESET_WRITE_FAILED", "Native preset serialization failed.");
  }
  return readPresetFile(path);
}

TFxP verifiedPreset(Document& document, TFx* source, const QByteArray& bytes,
                    const QString& staging) {
  TFxP candidate = makeEffect(QString::fromStdString(source->getFxType()));
  candidate->setFxVersion(source->getFxVersion());
  for (int index = 0; index < candidate->getParams()->getParamCount(); ++index)
    assignGrammar(candidate->getParams()->getParam(index),
                  document.scene->getXsheet());
  const QString path = staging + "/input.preset";
  writePresetFile(path, bytes);
  try {
    TIStream stream(TFilePath(path.toStdWString()));
    if (!stream)
      throw Error("INVALID_PRESET", "Cannot open the native preset stream.");
    candidate->loadPreset(stream);
  } catch (const TException&) {
    throw Error("INVALID_PRESET", "Native preset loading failed.");
  }
  if (saveNativePreset(candidate.getPointer(), staging + "/verified.preset") !=
      bytes)
    throw Error(
        "INVALID_PRESET",
        "The native preset did not preserve every serialized parameter.");
  return candidate;
}

QJsonObject presetManifest(Document& document, TFx* native,
                           const QByteArray& bytes) {
  return {{"format_version", 1},
          {"type", QString::fromStdString(native->getFxType())},
          {"native_fx_version", native->getFxVersion()},
          {"sha256", QString::fromLatin1(presetDigest(bytes))},
          {"size_bytes", bytes.size()},
          {"source_revision", document.revisionText()}};
}

QString newPresetDirectory(Context& context, const QJsonObject& params) {
  const QString requested = requiredString(params, "directory");
  if (!QDir::isAbsolutePath(requested))
    throw Error("INVALID_PARAMS",
                "Preset directory must be an absolute workspace path.");
  const QString path = context.resolvePath(requested, true);
  const QFileInfo target(path);
  if (target.exists() || target.isSymLink())
    throw Error(
        "ALREADY_EXISTS",
        "Choose a new preset directory; existing paths are not overwritten.");
  if (!QDir(target.absolutePath()).exists())
    throw Error("MISSING_PARENT", "Create the preset parent directory first.");
  if (!QFileInfo(target.absolutePath()).isWritable())
    throw Error("PRESET_WRITE_FAILED",
                "The preset parent directory is not writable.");
  if (publishedPresets.size() >= 128)
    throw Error("RESOURCE_LIMIT",
                "This worker has reached its 128 published preset limit.");
  return path;
}

QJsonValue savePreset(Context& context, Document& document,
                      const QJsonObject& params) {
  TFx* fx = ownedFx(document, requiredString(params, "fx_id"));
  requireEditable(fx);
  TFx* native             = parameterFx(fx);
  const QString directory = newPresetDirectory(context, params);
  PrivateDirectory staging(context.runtimeDirectory + "/preset-XXXXXX");
  if (!staging.isValid())
    throw Error("PRESET_WRITE_FAILED",
                "Cannot create a private preset staging directory.");
  const QByteArray bytes =
      saveNativePreset(native, staging.path() + "/effect.preset");
  PrivateDirectory verification(context.scratchDirectory() +
                                "/preset-check-XXXXXX");
  if (!verification.isValid())
    throw Error("PRESET_WRITE_FAILED",
                "Cannot create a private preset verification directory.");
  verifiedPreset(document, native, bytes, verification.path());
  const QJsonObject manifest = presetManifest(document, native, bytes);
  const QByteArray manifestBytes =
      QJsonDocument(manifest).toJson(QJsonDocument::Compact);
  writePresetFile(staging.path() + "/manifest.json", manifestBytes);
  publishStaged(context, staging.path(), directory, "PRESET_WRITE_FAILED",
                "Cannot publish the verified preset directory.");
  staging.setAutoRemove(false);
  publishedPresets.emplace(directory, PublishedPreset{manifest, manifestBytes});
  return QJsonObject{{"preset_directory", directory},
                     {"manifest", manifest},
                     {"fx_id", document.idForFx(fx)}};
}

void requirePresetIdentity(const QJsonObject& manifest, TFx* native) {
  if (manifest.value("type") != QString::fromStdString(native->getFxType()) ||
      manifest.value("native_fx_version") != native->getFxVersion())
    throw Error("INCOMPATIBLE_PRESET",
                "Preset effect type and native version must match the target.");
}

QByteArray admittedPreset(Context& context, TFx* native,
                          const QJsonObject& params) {
  const QString requested = requiredString(params, "directory");
  if (!QDir::isAbsolutePath(requested))
    throw Error("INVALID_PARAMS",
                "Preset directory must be an absolute workspace path.");
  const QString directory = context.resolvePath(requested, false);
  const auto found        = publishedPresets.find(directory);
  if (found == publishedPresets.end())
    throw Error("UNREGISTERED_PRESET",
                "Apply only a preset published by this worker.");
  const auto& preset = found->second;
  if (readPresetFile(directory + "/manifest.json") != preset.manifestBytes)
    throw Error("INVALID_PRESET",
                "The preset manifest changed after publication.");
  if (QDir(directory).entryList(QDir::AllEntries | QDir::Hidden | QDir::System |
                                QDir::NoDotAndDotDot) !=
      QStringList{"effect.preset", "manifest.json"})
    throw Error("INVALID_PRESET",
                "The preset directory contains unexpected entries.");
  const auto& manifest = preset.manifest;
  requirePresetIdentity(manifest, native);
  const QByteArray bytes = readPresetFile(directory + "/effect.preset");
  if (bytes.size() != manifest.value("size_bytes").toInt() ||
      QString::fromLatin1(presetDigest(bytes)) !=
          manifest.value("sha256").toString())
    throw Error("INVALID_PRESET",
                "The native preset changed after publication.");
  return bytes;
}

void replacePresetParameters(TFx* target, TFx* candidate, TFx* backup,
                             const QByteArray& bytes, const QString& staging) {
  try {
    target->getParams()->copy(candidate->getParams());
    if (saveNativePreset(target, staging + "/applied.preset") != bytes)
      throw Error("NATIVE_FAILURE",
                  "Applied preset failed its native parameter readback.");
  } catch (...) {
    target->getParams()->copy(backup->getParams());
    throw;
  }
}

// A preset of a SeExpr effect carries values, not a program: the effect
// rebuilds its controls only when its program is set (fx.seexpr.apply), so a
// preset applies only to an effect that holds the program the preset was saved
// with.
void requireSameProgram(TFx* native, TFx* candidate) {
  auto* target = dynamic_cast<TFxSeExprSource*>(native);
  auto* source = dynamic_cast<TFxSeExprSource*>(candidate);
  if (!target && !source) return;
  if (target && source &&
      target->seExprDocumentParam()->getValue() ==
          source->seExprDocumentParam()->getValue())
    return;
  throw Error("INCOMPATIBLE_PRESET",
              "A preset of a SeExpr effect applies only to an effect with the "
              "same program; set the program with fx.seexpr.apply.");
}

QJsonValue applyPreset(Context& context, Document& document,
                       const QJsonObject& params) {
  TFx* fx = ownedFx(document, requiredString(params, "fx_id"));
  requireEditable(fx);
  requireLinkedEditable(document, fx);
  requireUnlockedCurves(document, fx);
  TFx* native            = parameterFx(fx);
  const QByteArray bytes = admittedPreset(context, native, params);
  PrivateDirectory staging(context.scratchDirectory() + "/preset-apply-XXXXXX");
  if (!staging.isValid())
    throw Error("PRESET_WRITE_FAILED",
                "Cannot create a private preset verification directory.");
  TFxP candidate = constraintForFx(document, fx, [&] {
    return verifiedPreset(document, native, bytes, staging.path());
  });
  requireSameProgram(native, candidate.getPointer());
  const bool changed =
      saveNativePreset(native, staging.path() + "/previous.preset") != bytes;
  if (changed) {
    TFxP backup =
        duplicateNative(native, QString::fromStdString(native->getFxType()));
    context.markMutationStarted();
    replacePresetParameters(native, candidate.getPointer(), backup.getPointer(),
                            bytes, staging.path());
  }
  QJsonObject result{{"changed", changed},
                     {"fx_id", document.idForFx(fx)},
                     {"sha256", QString::fromLatin1(presetDigest(bytes))}};
  addAffected(document, fx, result);
  result.remove("linked_group_id");
  return result;
}

void appendInputs(TFx* fx, FxDag* graph, std::vector<TFx*>& pending) {
  if (fx == graph->getXsheetFx()) {
    TFxSet* terminals = graph->getTerminalFxs();
    for (int index = 0; index < terminals->getFxCount(); ++index)
      pending.push_back(terminals->getFx(index));
    return;
  }
  fx = parameterFx(fx);
  for (int index = 0; index < fx->getInputPortCount(); ++index) {
    TFx* input = fx->getInputPort(index)->getFx();
    if (input) pending.push_back(input);
  }
}

bool dependsOn(TFx* fx, TFx* target, FxDag* graph) {
  std::vector<TFx*> pending{fx};
  std::set<TFx*> visited;
  while (!pending.empty()) {
    TFx* current = pending.back();
    pending.pop_back();
    if (current == target) return true;
    if (!visited.insert(current).second) continue;
    appendInputs(current, graph, pending);
  }
  return false;
}

void validateColumnOwnership(TColumnFx* fx, TXsheet* sheet) {
  TXshColumn* column = fx->getXshColumn();
  if (!column)
    throw Error("INVALID_GRAPH",
                "Column effect is missing a scene-owned column.");
  const int index = fx->getColumnIndex();
  if (index < 0 || index >= sheet->getColumnCount())
    throw Error("INVALID_GRAPH",
                "Column effect is missing a scene-owned column.");
  if (sheet->getColumn(index) != column || column->getFx() != fx)
    throw Error("INVALID_GRAPH",
                "Column effect and scene column ownership disagree.");
  if (auto* wrapper = dynamic_cast<TZeraryColumnFx*>(fx)) {
    requireEditable(wrapper);
    if (wrapper->getZeraryFx()->getColumnFx() != wrapper)
      throw Error("INVALID_GRAPH",
                  "Generator does not belong to its column wrapper.");
    validateAvailableEffect(wrapper->getZeraryFx());
  }
}

void validateOutputOwnership(TOutputFx* fx, FxDag* graph) {
  for (int index = 0; index < graph->getOutputFxCount(); ++index)
    if (graph->getOutputFx(index) == fx) return;
  throw Error("INVALID_GRAPH",
              "Output effect is not registered as a scene output.");
}

void validateNode(TFx* fx, TXsheet* sheet) {
  FxDag* graph = sheet->getFxDag();
  if (fx == graph->getXsheetFx()) return;
  if (auto* output = dynamic_cast<TOutputFx*>(fx)) {
    validateOutputOwnership(output, graph);
    return;
  }
  if (auto* column = dynamic_cast<TColumnFx*>(fx)) {
    validateColumnOwnership(column, sheet);
    return;
  }
  if (dynamic_cast<TMacroFx*>(fx)) return;
  if (dynamic_cast<TZeraryFx*>(fx))
    throw Error("INVALID_GRAPH",
                "A generator must be owned by a scene column wrapper.");
  requireEditable(fx);
  validateAvailableEffect(fx);
}

// `ordered` is in scene order: the first problem found is the error thrown.
void validateEdges(const std::vector<TFx*>& ordered, FxDag* graph) {
  const std::set<TFx*> members(ordered.begin(), ordered.end());
  std::set<TFx*> visited, active;
  for (TFx* root : ordered) {
    std::vector<std::pair<TFx*, bool>> pending{{root, false}};
    while (!pending.empty()) {
      const auto entry = pending.back();
      pending.pop_back();
      TFx* fx = entry.first;
      if (entry.second) {
        active.erase(fx);
        continue;
      }
      if (active.count(fx))
        throw Error("GRAPH_CYCLE", "Native effect graph contains a cycle.");
      if (!visited.insert(fx).second) continue;
      active.insert(fx);
      pending.emplace_back(fx, true);
      std::vector<TFx*> inputs;
      appendInputs(fx, graph, inputs);
      for (TFx* input : inputs) {
        if (members.count(input) == 0)
          throw Error("INVALID_GRAPH",
                      "An input references an effect outside the scene graph.");
        pending.emplace_back(input, false);
      }
    }
  }
}

TFxPort* editablePort(TFx* node, const QString& name) {
  if (!dynamic_cast<TOutputFx*>(node) && !dynamic_cast<TMacroFx*>(node))
    requireEditable(node);
  TFx* fx       = parameterFx(node);
  TFxPort* port = fx->getInputPort(name.toStdString());
  if (port) return port;
  QJsonObject details{{"port", name}};
  for (int group = 0; group < fx->dynamicPortGroupsCount(); ++group) {
    const QString prefix =
        QString::fromStdString(fx->dynamicPortGroup(group)->portsPrefix());
    if (!name.startsWith(prefix)) continue;
    details["port_group"] = prefix;
    details["use"]        = "fx.port_group.set";
  }
  throw Error("UNKNOWN_PORT", "Effect has no input port with this exact name.",
              details);
}

std::string inputPortName(TFx* fx, TFxPort* port) {
  for (int index = 0; index < fx->getInputPortCount(); ++index)
    if (fx->getInputPort(index) == port) return fx->getInputPortName(index);
  return {};
}

void validateConnection(FxDag* graph, TFx* destination, TFxPort* port,
                        TFx* source) {
  if (!source) return;
  // A generator's ports belong to its effect, not to its column node.
  TFx* owner             = parameterFx(destination);
  const std::string name = inputPortName(owner, port);
  if (!automationFxPortAdmitted(owner->getFxType(), name))
    throw Error("PORT_NOT_ADMITTED",
                "This effect does not admit a link on this port; connect the "
                "source to another port.",
                {{"reason", "port_not_admitted"},
                 {"port", QString::fromStdString(name)},
                 {"type", QString::fromStdString(owner->getFxType())}});
  if (dynamic_cast<TOutputFx*>(source))
    throw Error("INVALID_CONNECTION",
                "An output node cannot be used as an input source.");
  if (!dynamic_cast<TRasterFx*>(source) || !port->accepts(source))
    throw Error("PORT_TYPE_MISMATCH",
                "Input port does not accept this source effect.");
  if (dependsOn(source, destination, graph))
    throw Error(
        "GRAPH_CYCLE",
        "Connection would create a cycle, including Xsheet terminal links.");
}

// A native connection that does not take effect is undone: the port gets its
// previous source back, and a refusal that changed nothing is reported as one
// rather than as a partial change. The test fault point native:fx-connect
// makes the native call leave the port empty.
void setPortSource(Context& context, Document& document, TFxPort* port,
                   TFx* source) {
  TFxP previous      = port->getFx();
  const bool started = context.mutationStarted();
  context.markMutationStarted();
  try {
    port->setFx(writeFaultFires(context, "native:fx-connect") ? nullptr
                                                              : source);
    if (port->getFx() == source) return;
  } catch (...) {
    port->setFx(previous.getPointer());
    throw;
  }
  port->setFx(previous.getPointer());
  const bool restored = port->getFx() == previous.getPointer();
  if (restored && !started) context.resetMutationStarted();
  throw Error("NATIVE_FAILURE", "Native port connection did not take effect.",
              {{"reason", "silent_refusal"},
               {"restored", restored},
               {"previous_source_fx_id",
                previous ? QJsonValue(document.idForFx(previous.getPointer()))
                         : QJsonValue()}});
}

QJsonValue connectEffect(Context& context, Document& document,
                         const QJsonObject& params, bool disconnect) {
  validateAutomationFxGraph(*document.scene);
  TFx* destination = ownedFx(document, requiredString(params, "fx_id"));
  TFxPort* port    = editablePort(destination, requiredString(params, "port"));
  TFx* source = disconnect
                    ? nullptr
                    : ownedFx(document, requiredString(params, "source_fx_id"));
  validateConnection(dag(document), destination, port, source);
  if (port->getFx() == source) return describeFx(document, destination);
  setPortSource(context, document, port, source);
  return describeFx(document, destination);
}

// The ports of one dynamic group of fx, in port array order.
std::vector<std::pair<std::string, TFxPort*>> groupPorts(TFx* fx, int group) {
  std::vector<std::pair<std::string, TFxPort*>> ports;
  for (int index = 0; index < fx->getInputPortCount(); ++index)
    if (fx->getInputPort(index)->getGroupIndex() == group)
      ports.push_back({fx->getInputPortName(index), fx->getInputPort(index)});
  return ports;
}

int editableGroup(TFx* fx, const QString& prefix) {
  QJsonArray prefixes;
  for (int group = 0; group < fx->dynamicPortGroupsCount(); ++group) {
    const QString name =
        QString::fromStdString(fx->dynamicPortGroup(group)->portsPrefix());
    const bool editable = automationFxPortGroupMaximum(
                              fx->getFxType(), name.toStdString()) > 0;
    if (editable) prefixes.append(name);
    if (editable && name == prefix) return group;
  }
  throw Error("unknown_port_group",
              "The effect has no editable dynamic port group with this "
              "prefix.",
              {{"group", prefix}, {"groups", prefixes}});
}

std::vector<TFx*> groupSources(Document& document, TFx* fx, TFxPort* sample,
                               const QJsonArray& ids, int maximum) {
  if (ids.size() > maximum)
    throw Error("resource_limit", "Too many sources for this port group.",
                {{"limit", "group_ports"}, {"maximum", maximum}});
  std::vector<TFx*> sources;
  for (const QJsonValue& id : ids) {
    TFx* source = ownedFx(document, id.toString());
    validateConnection(dag(document), fx, sample, source);
    sources.push_back(source);
  }
  return sources;
}

// The editor's normal form: ports reused in array order, port i fed by
// sources[i], one empty port after them, at least the group's minimum.
int targetPortCount(int minimum, int maximum, int sources) {
  return std::max(minimum, std::min(sources + 1, maximum));
}

bool groupMatches(TFx* fx, int group, const std::vector<TFx*>& sources,
                  int count) {
  const auto ports = groupPorts(fx, group);
  if (static_cast<int>(ports.size()) != count) return false;
  for (int index = 0; index < count; ++index)
    if (ports[index].second->getFx() !=
        (index < static_cast<int>(sources.size()) ? sources[index] : nullptr))
      return false;
  return true;
}

// Grows the group to count ports with the editor's names (prefix plus the
// first free number from the group size up), checking each name first: the
// native addInputPort deletes a port whose name exists.
QJsonArray growGroup(TFx* fx, int group, int count) {
  const std::string prefix = fx->dynamicPortGroup(group)->portsPrefix();
  QJsonArray added;
  while (static_cast<int>(groupPorts(fx, group).size()) < count) {
    int number = static_cast<int>(groupPorts(fx, group).size()) + 1;
    while (fx->getInputPort(prefix + std::to_string(number))) ++number;
    if (!fx->addInputPort(prefix + std::to_string(number), new TRasterFxPort,
                          group))
      throw Error("NATIVE_FAILURE",
                  "Native port creation did not take effect.");
    added.append(QString::fromStdString(prefix + std::to_string(number)));
  }
  return added;
}

QJsonArray shrinkGroup(TFx* fx, int group, int count) {
  QJsonArray removed;
  for (auto ports                                    = groupPorts(fx, group);
       static_cast<int>(ports.size()) > count; ports = groupPorts(fx, group)) {
    ports.back().second->setFx(nullptr);
    if (!fx->removeInputPort(ports.back().first))
      throw Error("NATIVE_FAILURE", "Native port removal did not take effect.");
    removed.append(QString::fromStdString(ports.back().first));
  }
  return removed;
}

QJsonValue setPortGroup(Context& context, Document& document,
                        const QJsonObject& params) {
  validateAutomationFxGraph(*document.scene);
  TFx* fx = ownedFx(document, requiredString(params, "fx_id"));
  if (dynamic_cast<TMacroFx*>(fx))
    throw Error("unknown_port_group",
                "Expand the macro to edit its members' port groups.");
  requireEditable(fx);
  requireColumnEditable(document, fx);
  // A generator's ports belong to its effect, not to its column node.
  TFx* owner        = parameterFx(fx);
  const int group   = editableGroup(owner, requiredString(params, "group"));
  const int minimum = owner->dynamicPortGroup(group)->minPortsCount();
  const int maximum = automationFxPortGroupMaximum(
      owner->getFxType(),
      owner->dynamicPortGroup(group)->portsPrefix());
  const auto sources =
      groupSources(document, fx, groupPorts(owner, group).front().second,
                   params.value("sources").toArray(), maximum);
  const int count    = targetPortCount(minimum, maximum, int(sources.size()));
  const bool changed = !groupMatches(owner, group, sources, count);
  QJsonArray added, removed;
  if (changed) {
    context.markMutationStarted();
    added            = growGroup(owner, group, count);
    removed          = shrinkGroup(owner, group, count);
    const auto ports = groupPorts(owner, group);
    for (int index = 0; index < count; ++index)
      ports[index].second->setFx(index < int(sources.size()) ? sources[index]
                                                             : nullptr);
    if (!groupMatches(owner, group, sources, count))
      throw Error("NATIVE_FAILURE",
                  "Native port group edit did not take effect.");
  }
  QJsonArray ports;
  for (const auto& port : groupPorts(owner, group))
    ports.append(QJsonObject{
        {"name", QString::fromStdString(port.first)},
        {"source_fx_id", port.second->getFx() ? QJsonValue(document.idForFx(
                                                    port.second->getFx()))
                                              : QJsonValue()}});
  return QJsonObject{{"changed", changed},
                     {"fx_id", document.idForFx(fx)},
                     {"group", params.value("group")},
                     {"ports", ports},
                     {"ports_added", added},
                     {"ports_removed", removed},
                     {"min_ports", minimum},
                     {"max_ports", maximum}};
}

void requireTerminalEditable(TFx* fx) {
  if (!dynamic_cast<TColumnFx*>(fx) && !dynamic_cast<TMacroFx*>(fx))
    requireEditable(fx);
}

QJsonValue setTerminal(Context& context, Document& document,
                       const QJsonObject& params) {
  TFx* fx = ownedFx(document, requiredString(params, "fx_id"));
  validateAutomationFxGraph(*document.scene);
  requireTerminalEditable(fx);
  requireColumnEditable(document, fx);
  if (!params.value("enabled").isBool())
    throw Error("INVALID_PARAMS", "enabled must be a boolean.");
  const bool enabled = params.value("enabled").toBool();
  FxDag* graph       = dag(document);
  if (enabled && dependsOn(fx, graph->getXsheetFx(), graph))
    throw Error("GRAPH_CYCLE", "Xsheet terminal link would create a cycle.");
  if (graph->getTerminalFxs()->containsFx(fx) == enabled)
    return describeFx(document, fx);
  context.markMutationStarted();
  if (enabled)
    graph->addToXsheet(fx);
  else
    graph->removeFromXsheet(fx);
  if (graph->getTerminalFxs()->containsFx(fx) != enabled)
    throw Error("NATIVE_FAILURE",
                "Native Xsheet terminal update did not take effect.");
  return describeFx(document, fx);
}

QJsonValue selectOutput(Context& context, Document& document,
                        const QJsonObject& params) {
  TFx* fx      = ownedFx(document, requiredString(params, "fx_id"));
  auto* output = dynamic_cast<TOutputFx*>(fx);
  if (!output)
    throw Error("INVALID_OUTPUT",
                "Selected effect is not a scene output node.");
  if (dag(document)->getCurrentOutputFx() == output)
    return QJsonObject{{"current_output_fx_id", document.idForFx(output)}};
  context.markMutationStarted();
  dag(document)->setCurrentOutputFx(output);
  if (dag(document)->getCurrentOutputFx() != output)
    throw Error("NATIVE_FAILURE",
                "Native output selection did not take effect.");
  return QJsonObject{{"current_output_fx_id", document.idForFx(output)}};
}

template <typename T>
void forgetEntity(QHash<QString, T*>& handles, T* value) {
  for (auto entry = handles.begin(); entry != handles.end();) {
    if (entry.value() == value)
      entry = handles.erase(entry);
    else
      ++entry;
  }
}

void removeGenerator(Document& document, TZeraryColumnFx* fx,
                     const std::vector<ExpressionTextRewrite>& rewrites) {
  TXshColumn* column = fx->getXshColumn();
  dag(document)->removeFxId(fx->getZeraryFx());
  forgetEntity(document.effects, static_cast<TFx*>(fx->getZeraryFx()));
  forgetEntity(document.columns, column);
  forgetEntity(document.objects, columnObject(document, fx));
  TXsheet* sheet = document.scene->getXsheet();
  sheet->removeColumn(fx->getColumnIndex());
  sheet->updateFrameCount();
  applyExpressionTextRewrites(rewrites);
}

void requireDeletable(TXsheet* sheet, TFx* fx) {
  if (dynamic_cast<TOutputFx*>(fx)) {
    if (sheet->getFxDag()->getOutputFxCount() == 1)
      throw Error("LAST_OUTPUT",
                  "The scene must retain at least one output node.");
    return;
  }
  requireEditable(fx);
  requireColumnEditable(sheet, fx);
  if (auto* generator = dynamic_cast<TZeraryColumnFx*>(fx)) {
    if (columnObject(sheet, generator)->hasChildren())
      throw Error(
          "has_dependents",
          "Reparent the generator column's children before deleting it.");
  }
}

QJsonValue deleteEffect(Context& context, Document& document,
                        const QJsonObject& params) {
  const QString id = requiredString(params, "fx_id");
  TFxP effect      = ownedFx(document, id);
  TFx* fx          = effect.getPointer();
  auto* output     = dynamic_cast<TOutputFx*>(fx);
  requireDeletable(document.scene->getXsheet(), fx);
  std::vector<ExpressionTextRewrite> rewrites;
  auto* generator = dynamic_cast<TZeraryColumnFx*>(fx);
  // A stage expression reads an effect's curve by the id the zerary effect of
  // a generator carries.
  requireNoExpressionFxReferences(
      document, generator ? static_cast<TFx*>(generator->getZeraryFx()) : fx);
  if (generator)
    rewrites = planColumnRenumbering(
        &document, *document.scene->getXsheet(),
        columnRemovalRenumbering(generator->getColumnIndex()),
        columnObject(document, generator));
  context.markMutationStarted();
  // A member leaving the graph is unlinked first, as the editor does, so no
  // ring keeps an effect the scene no longer saves.
  TFx* native = output ? fx : parameterFx(fx);
  if (native->getLinkedFx() != native) native->unlinkParams();
  while (fx->getOutputConnectionCount() > 0)
    fx->getOutputConnection(0)->setFx(nullptr);
  fx->disconnectAll();
  dag(document)->removeFxId(fx);
  dag(document)->removeFromXsheet(fx);
  if (output)
    dag(document)->removeOutputFx(output);
  else if (generator)
    removeGenerator(document, generator, rewrites);
  else
    dag(document)->getInternalFxs()->removeFx(fx);
  if (graphMembers(document).count(fx) != 0)
    throw Error("NATIVE_FAILURE",
                "Native effect deletion did not remove graph membership.");
  forgetEntity(document.effects, fx);
  return QJsonObject{{"deleted_fx_id", id}};
}

TParam* editableParameter(TFx* fx, const QString& name) {
  requireEditable(fx);
  TParamVar* entry =
      parameterFx(fx)->getParams()->getParamVar(name.toStdString());
  if (!entry || entry->isHidden() || entry->isObsolete() ||
      automationFxHiddenParameter(parameterFx(fx), entry->getName()))
    throw Error("UNKNOWN_PARAMETER",
                "Effect has no public parameter with this exact name.",
                {{"parameter", name}});
  if (const char* writer =
          automationFxPrivateWriter(parameterFx(fx), entry->getName()))
    throw Error("UNKNOWN_PARAMETER",
                "Effect has no public parameter with this exact name; this "
                "one is written only by its own tool.",
                {{"parameter", name}, {"tool", writer}});
  if (profileSchema(fx, entry->getParam(), name).isEmpty())
    throw Error("UNSUPPORTED_PARAMETER",
                "Complex or external-resource parameter is not editable.");
  return entry->getParam();
}

const AutomationFxParameterKind& requireKind(const AutomationFxEdit& edit) {
  if (!edit.kind)
    throw Error("UNSUPPORTED_PARAMETER",
                "Parameter has no supported native setter.");
  return *edit.kind;
}

void validateValue(const AutomationFxEdit& edit, const QJsonValue& value,
                   const QJsonObject& schema) {
  requireKind(edit).validateValue(value, schema, edit);
}

void applyParameter(TParam* param, const QJsonValue& value,
                    const AutomationFxEdit& edit) {
  requireKind(edit).apply(param, value, edit);
}

bool unchangedParameter(TParam* param, const QJsonValue& value,
                        const AutomationFxEdit& edit) {
  return requireKind(edit).unchanged(param, value, edit);
}

void validateParameterEdit(TParam* param, bool key) {
  if (key && !param->isAnimatable())
    throw Error("NOT_ANIMATABLE",
                "Parameter cannot have keyframes; use fx.parameter.set.");
  if (!key && param->hasKeyframes())
    throw Error("ANIMATED_PARAMETER",
                "Parameter has keyframes; use fx.parameter.set_key.");
}

void verifyParameterEdit(TParam* param, const QJsonValue& value,
                         const AutomationFxEdit& edit) {
  if (requireKind(edit).value(param, edit.frame) != value ||
      (edit.key && !param->isKeyframe(edit.frame)))
    throw Error("NATIVE_FAILURE",
                "Native parameter update failed its readback check.");
}

AutomationFxEdit withDocument(AutomationFxEdit edit, Document* document) {
  edit.document = document;
  return edit;
}

// Applies the edit to a detached copy first, so key limits and
// cross-parameter constraints reject it before the document changes.
void validateEditedProfile(TFx* fx, const QString& name,
                           const QJsonValue& value, int frame, bool key,
                           Document* document) {
  TFx* native    = parameterFx(fx);
  TFxP candidate = native->clone(false);
  candidate->setFxVersion(native->getFxVersion());
  applyParameter(
      candidate->getParams()->getParam(name.toStdString()), value,
      withDocument(automationFxEdit(native, name, frame, key), document));
  validateAutomationFxProfile(candidate.getPointer());
}

QJsonValue changeParameter(Context& context, Document& document,
                           const QJsonObject& params, bool key) {
  TFx* fx            = ownedFx(document, requiredString(params, "fx_id"));
  const QString name = requiredString(params, "parameter");
  TParam* param      = editableParameter(fx, name);
  requireLinkedEditable(document, fx);
  requireUnlockedCurve(document, fx, param, name);
  const int frame        = integerParam(params, "frame", 0, 1000000, 0);
  const QJsonValue value      = params.value("value");
  const AutomationFxEdit edit = withDocument(
      automationFxEdit(parameterFx(fx), name, frame, key), &document);
  validateValue(edit, value, profileSchema(fx, param, name));
  validateParameterEdit(param, key);
  constraintForFx(document, fx, [&] {
    validateEditedProfile(fx, name, value, frame, key, &document);
  });
  if (unchangedParameter(param, value, edit)) {
    QJsonObject result = parameterDescription(fx, param, name, frame);
    addAffected(document, fx, result);
    return result;
  }
  TParamP backup = param->clone();
  context.markMutationStarted();
  try {
    applyParameter(param, value, edit);
    verifyParameterEdit(param, value, edit);
  } catch (...) {
    param->copy(backup.getPointer());
    throw;
  }
  QJsonObject result = parameterDescription(fx, param, name, frame);
  addAffected(document, fx, result);
  return result;
}

// Why a write to fx's parameters is refused or reaches further than fx, for
// fx.parameter.get: a locked column of any linked member, an effect outside
// the profile, or a linked group whose members all change; null otherwise.
QJsonValue parameterConstraint(Document& document, TFx* fx) {
  for (TFx* node : linkedNodes(fx)) {
    try {
      requireColumnEditable(document, node);
    } catch (const Error&) {
      auto* column = static_cast<TColumnFx*>(node);
      return QJsonObject{
          {"kind", "locked_column"},
          {"via", column->getXshColumn()
                      ? QJsonValue(document.idForColumn(column->getXshColumn()))
                      : QJsonValue()}};
    }
  }
  if (!allowedTypes().contains(
          QString::fromStdString(parameterFx(fx)->getFxType())))
    return QJsonObject{{"kind", "outside_profile"}, {"via", QJsonValue()}};
  const QJsonValue linked = automationFxLinkedGroup(document, fx);
  if (linked.isObject())
    return QJsonObject{{"kind", "linked_parameters"},
                       {"via", linked.toObject().value("group_id")}};
  return QJsonValue();
}

QJsonValue getParameters(Context&, Document& document,
                         const QJsonObject& params) {
  TFx* fx = ownedFx(document, requiredString(params, "fx_id"));
  if (dynamic_cast<TMacroFx*>(fx))
    throw Error("UNSUPPORTED_PARAMETER",
                "Expand the macro before reading member parameters.");
  const int frame         = integerParam(params, "frame", 0, 1000000, 0);
  const int offset        = integerParam(params, "offset", 0, 4096, 0);
  const int limit         = integerParam(params, "limit", 1, 512, 64);
  const QJsonValue effect = parameterConstraint(document, fx);
  const QJsonArray all    = parameterDescriptions(fx, frame);
  if (offset > 0 && offset >= all.size())
    throw Error("invalid_params", "offset is past the last parameter.",
                {{"parameter_count", all.size()}});
  const int end = std::min<int>(all.size(), offset + limit);
  QJsonArray described;
  for (int index = offset; index < end; ++index) {
    const QJsonValue value = all.at(index);
    QJsonObject item     = value.toObject();
    const bool supported = item.value("supported").toBool();
    TParam* param        = parameterFx(fx)->getParams()->getParam(
        item.value("name").toString().toStdString());
    item.insert("animated", param->hasKeyframes());
    item.insert("sample", supported ? QJsonValue(QJsonObject{
                                          {"frame", frame},
                                          {"value", item.value("value")}})
                                    : QJsonValue());
    item.insert("edit_constraint",
                !effect.isNull() || supported
                    ? effect
                    : QJsonValue(QJsonObject{{"kind", "unsupported_type"},
                                             {"via", QJsonValue()}}));
    described.append(item);
  }
  TFx* native = parameterFx(fx);
  return QJsonObject{
      {"fx_id", document.idForFx(fx)},
      {"revision", document.revisionText()},
      {"type", QString::fromStdString(native->getFxType())},
      {"native_fx_version", native->getFxVersion()},
      {"frame", frame},
      {"parameters", described},
      {"next_offset", end < all.size() ? QJsonValue(end) : QJsonValue()}};
}

QJsonArray authoringOperations() {
  const QJsonObject effect{{"document_id", stringSchema()},
                           {"fx_id", stringSchema()}};
  QJsonObject rename = effect;
  rename["name"]        = boundedNameSchema(256, true);
  QJsonObject enable    = effect;
  enable["enabled"]     = QJsonObject{{"type", "boolean"}};
  QJsonObject duplicate = rename;
  duplicate["frame_count"] =
      QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 10000}};
  QJsonObject preset  = effect;
  preset["directory"] = stringSchema();
  const auto save =
      operation("fx.preset.save",
                "Publish a new native preset package; keep the "
                "document revision unchanged.",
                preset, {"document_id", "fx_id", "directory"}, true);
  return {
      operation("fx.rename", "Rename an admitted builtin effect.", rename,
                {"document_id", "fx_id", "name"}, true),
      operation("fx.enabled.set",
                "Set native enable/bypass state for a builtin effect.", enable,
                {"document_id", "fx_id", "enabled"}, true),
      operation(
          "fx.duplicate",
          "Copy independent parameters into a new disconnected builtin effect. "
          "Generator exposures begin at frame 0; frame_count defaults to 1.",
          duplicate, {"document_id", "fx_id"}, true),
      save,
      operation("fx.preset.apply",
                "Apply an unchanged preset published by this worker to the "
                "same native "
                "effect type/version; preserve names, graph connections and "
                "exposures.",
                preset, {"document_id", "fx_id", "directory"}, true)};
}

}  // namespace

TFxP makeAutomationEffect(const QString& type) { return makeEffect(type); }

QJsonValue automationFxCatalog(const EffectFactory& factory) {
  return effectCatalog(
      factory, QJsonObject{{"types", QJsonArray::fromStringList(allowedTypes())}});
}

QJsonObject describeAutomationFx(Document& document, TFx* fx) {
  return describeFx(document, fx);
}

QByteArray automationFxPresetBytes(TFx* fx, const QString& path) {
  return saveNativePreset(fx, path);
}

QString automationFxName(const QJsonObject& params) {
  return authoringName(params);
}

bool isAutomationFxTypeSupported(const QString& type) {
  return allowedTypes().contains(type);
}

bool isAutomationFxTypeAvailable(const QString& type) {
  return allowedTypes().contains(type) && typeAvailable(type);
}

namespace {
// I-2: a parameter ring links 2 to 64 effects of one type and version, all
// in the scene graph; a ring that a hostile file built otherwise is refused.
void validateLinkRings(const std::vector<TFx*>& ordered) {
  std::set<TFx*> natives;
  std::vector<TFx*> nativeOrder;
  for (TFx* fx : ordered) {
    if (dynamic_cast<TMacroFx*>(fx) || dynamic_cast<TOutputFx*>(fx)) continue;
    TFx* native = parameterFx(fx);
    if (natives.insert(native).second) nativeOrder.push_back(native);
  }
  for (TFx* native : nativeOrder) {
    TFx* member = native->getLinkedFx();
    int size    = 1;
    for (; member && member != native; member = member->getLinkedFx()) {
      if (++size > 64 || natives.count(member) == 0 ||
          member->getFxType() != native->getFxType() ||
          member->getFxVersion() != native->getFxVersion())
        throw Error("INVALID_GRAPH",
                    "A linked parameter group links effects outside the "
                    "graph, of different types, or more than 64.");
    }
    if (!member)
      throw Error("INVALID_GRAPH", "A linked parameter group is not a ring.");
  }
}
}  // namespace

void validateAutomationFxGraph(ToonzScene& scene) {
  const std::set<TFx*> members = sceneMembers(scene);
  if (members.size() > 4096)
    throw Error("RESOURCE_LIMIT",
                "The automation graph is limited to 4096 effect nodes.");
  TXsheet* sheet = scene.getXsheet();
  FxDag* graph   = sheet->getFxDag();
  validateAutomationMacros(scene, members);
  std::vector<TFx*> ordered(members.begin(), members.end());
  sortFxsInSceneOrder(ordered);
  for (TFx* fx : ordered) validateNode(fx, sheet);
  validateLinkRings(ordered);
  validateEdges(ordered, graph);
}

QJsonArray fxRecipeOperations() {
  const QJsonArray categories{
      "background", "title",       "transition", "atmosphere", "cel_finishing",
      "matte",      "stylization", "light",      "particles",  "procedural",
      "shot",       "rig",         "delivery",   "color",      "titles"};
  return {operation(
      "fx.recipe.list",
      "List static recipes (FX, shot, rig and delivery): atomic tool-call "
      "steps that run with the existing tools, with brief, required "
      "capabilities, ownership, deliverables labelled editable, approximated "
      "or baked, and a review the client must complete before it reports "
      "success. An argument whose whole value is ${input.<name>} or "
      "${steps.<id>.<path>} (dotted fields and array indexes) takes that JSON "
      "value; a step with poll repeats until its field is terminal; supply "
      "expected_revision and operation_id per call where a tool asks for "
      "them. Check frames assume the input defaults.",
      {{"recipe_id", stringSchema()},
       {"category", QJsonObject{{"type", "string"}, {"enum", categories}}}},
      {})};
}

namespace {
QJsonObject revisionSchema() {
  return {{"type", "string"},
          {"minLength", 1},
          {"maxLength", 80},
          {"pattern", "[0-9]{1,20}"}};
}

QJsonObject graphSchema() {
  return {
      {"document_id", stringSchema()},
      {"sheet_path", sheetPathSchema()},
      {"expected_revision",
       QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 80}}},
      {"offset",
       QJsonObject{{"type", "integer"}, {"minimum", 0}, {"maximum", 16384}}},
      {"limit",
       QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 512}}}};
}

QJsonObject deltaSchema() {
  return {
      {"document_id", stringSchema()},
      {"from_revision", revisionSchema()},
      {"expected_revision", revisionSchema()},
      {"sheet_path", sheetPathSchema()},
      {"offset",
       QJsonObject{{"type", "integer"}, {"minimum", 0}, {"maximum", 65536}}},
      {"limit",
       QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 512}}}};
}
}  // namespace

QJsonArray fxOperations() {
  const QJsonObject effect{{"document_id", stringSchema()},
                           {"fx_id", stringSchema()}};
  QJsonObject creation{
      {"document_id", stringSchema()},
      {"type", stringSchema()},
      {"name", boundedNameSchema(256, true)},
      {"frame_count",
       QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 10000}}}};
  QJsonObject port           = effect;
  port["port"]               = stringSchema();
  QJsonObject connection     = port;
  connection["source_fx_id"] = stringSchema();
  QJsonObject terminal       = effect;
  terminal["enabled"]        = QJsonObject{{"type", "boolean"}};
  QJsonObject parameters     = effect;
  parameters["frame"]        = frameSchema();
  parameters["offset"] =
      QJsonObject{{"type", "integer"}, {"minimum", 0}, {"maximum", 4096}};
  parameters["limit"] =
      QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 512}};
  QJsonObject change         = effect;
  change["parameter"]        = stringSchema();
  change["value"]            = QJsonObject{
      {"description", "Value must match the native parameter schema."}};
  QJsonObject key = change;
  key["frame"]    = frameSchema();
  QJsonArray operations{
      operation(
          "fx.catalog",
          "Discover allowed builtin effects and native typed parameters. "
          "Without types: summaries, 64 a page (offset, next_offset); "
          "name types for full entries.",
          {{"offset", QJsonObject{{"type", "integer"},
                                  {"minimum", 0},
                                  {"maximum", 4096}}},
           {"limit", QJsonObject{{"type", "integer"},
                                 {"minimum", 1},
                                 {"maximum", kCatalogPage}}},
           {"types", QJsonObject{{"type", "array"},
                                 {"minItems", 1},
                                 {"maxItems", 64},
                                 {"items", QJsonObject{{"type", "string"},
                                                       {"minLength", 1},
                                                       {"maxLength", 64}}}}}},
          {}),
      operation(
          "fx.graph",
          "Inspect graph, generator columns, ports, terminals, and "
          "current output; sheet_path inspects a sub-xsheet instance "
          "named by scene.inventory. Effects come in creation order, 64 a "
          "page by default (limit up to 512); repeat with next_offset and "
          "expected_revision until next_offset is null.",
          graphSchema(), {"document_id"}),
      operation(
          "fx.graph.delta",
          "Report what changed in the top sheet's FX graph between "
          "from_revision and the current revision: created, removed and "
          "changed effects, edges, terminal links, the current output, "
          "linked groups and schematic groups, net of intermediate steps. "
          "Pages are bound to the current revision; next_offset is null on "
          "the last page.",
          deltaSchema(), {"document_id", "from_revision"}),
      operation(
          "fx.create",
          "Create a disconnected builtin effect, generator column, or output.",
          creation, {"document_id", "type"}, true),
      operation(
          "fx.delete",
          "Delete an effect and disconnect its edges; retain the last output.",
          effect, {"document_id", "fx_id"}, true),
      operation(
          "fx.connect",
          "Connect a named input after checking ownership, type, and cycles.",
          connection, {"document_id", "fx_id", "port", "source_fx_id"}, true),
      operation("fx.disconnect", "Disconnect an effect's named input port.",
                port, {"document_id", "fx_id", "port"}, true),
      operation("fx.terminal.set",
                "Connect or disconnect an effect from the Xsheet composite.",
                terminal, {"document_id", "fx_id", "enabled"}, true),
      operation("fx.output.select", "Select a scene output node for rendering.",
                effect, {"document_id", "fx_id"}, true),
      operation(
          "fx.parameter.get",
          "Read public parameter schemas, values, and keyframe positions, "
          "64 a page by default; repeat with next_offset until it is null.",
          parameters, {"document_id", "fx_id"}),
      operation(
          "fx.parameter.set",
          "Set a supported unanimated parameter with native range checks.",
          change, {"document_id", "fx_id", "parameter", "value"}, true),
      operation(
          "fx.parameter.set_key",
          "Set a linear key on an animatable parameter; frames start at 0.",
          key, {"document_id", "fx_id", "parameter", "value", "frame"}, true)};
  for (const auto& entry : authoringOperations()) operations.append(entry);
  for (const auto& entry : macroOperations()) operations.append(entry);
  return operations;
}

QJsonValue executeFx(Context& context, const QString& method,
                     const QJsonObject& params) {
  if (method == "fx.catalog") return effectCatalog(makeEffect, params);
  if (method == "fx.recipe.list") return listAutomationFxRecipes(params);
  Document& document = context.document(requiredString(params, "document_id"));
  if (method.startsWith("fx.macro."))
    return executeMacro(context, document, method, params);
  if (method == "fx.port_group.set")
    return setPortGroup(context, document, params);
  if (method.startsWith("fx.link."))
    return executeFxLink(context, document, method, params);
  if (method.startsWith("fx.group.") || method == "fx.layout.set")
    return executeFxGraph(context, document, method, params);
  if (method == "fx.graph.delta")
    return automationFxGraphDelta(document, params);
  using Handler = QJsonValue (*)(Context&, Document&, const QJsonObject&);
  static const std::map<QString, Handler> handlers = {
      {"fx.create", createEffect},
      {"fx.rename", renameEffect},
      {"fx.enabled.set", enableEffect},
      {"fx.duplicate", duplicateEffect},
      {"fx.preset.save", savePreset},
      {"fx.preset.apply", applyPreset},
      {"fx.delete", deleteEffect},
      {"fx.terminal.set", setTerminal},
      {"fx.output.select", selectOutput},
      {"fx.parameter.get", getParameters},
      {"fx.connect",
       [](Context& ctx, Document& doc, const QJsonObject& args) {
         return connectEffect(ctx, doc, args, false);
       }},
      {"fx.disconnect",
       [](Context& ctx, Document& doc, const QJsonObject& args) {
         return connectEffect(ctx, doc, args, true);
       }},
      {"fx.parameter.set",
       [](Context& ctx, Document& doc, const QJsonObject& args) {
         return changeParameter(ctx, doc, args, false);
       }},
      {"fx.parameter.set_key",
       [](Context& ctx, Document& doc, const QJsonObject& args) {
         return changeParameter(ctx, doc, args, true);
       }},
      {"fx.graph", [](Context&, Document& doc, const QJsonObject& args) {
         return inspectGraph(doc, args);
       }}};
  const auto handler = handlers.find(method);
  if (handler == handlers.end())
    throw Error("METHOD_NOT_FOUND", "Unknown FX operation.");
  return handler->second(context, document, params);
}

void automationRequireColumnEditable(Document& document, TFx* fx) {
  requireColumnEditable(document, fx);
}

void automationRequireUnlockedCurves(Document& document, TFx* fx) {
  requireUnlockedCurves(document, fx);
}

TFx* automationOwnedFx(Document& document, const QString& id) {
  return ownedFx(document, id);
}

TFx* automationParameterFx(TFx* fx) { return parameterFx(fx); }

namespace {

QJsonObject channelDetails(const AutomationFxChannelNames& name,
                           const AutomationFxChannel& channel) {
  return {{"fx_id", name(channel.fx)},
          {"parameter", channel.parameter},
          {"channel", channel.channel}};
}

AutomationFxChannelNames fxIdsOf(Document& document) {
  return [&document](TFx* fx) { return document.idForFx(fx); };
}

// The curve of channel in native, an effect of the same type: a clone or the
// effect itself.
TDoubleParam* channelCurve(TFx* native, const AutomationFxChannel& channel) {
  TParam* param =
      native->getParams()->getParam(channel.parameter.toStdString());
  if (channel.component < 0) return dynamic_cast<TDoubleParam*>(param);
  auto* set = dynamic_cast<TParamSet*>(param);
  if (!set || channel.component >= set->getParamCount()) return nullptr;
  return dynamic_cast<TDoubleParam*>(
      set->getParam(channel.component).getPointer());
}

}  // namespace

void automationRequireFxChannelWritable(Document& document,
                                        const AutomationFxChannel& channel) {
  automationRequireEffectChannelWritable(document.scene->getXsheet(), channel,
                                         fxIdsOf(document));
}

void automationRequireEffectChannelWritable(
    TXsheet* sheet, const AutomationFxChannel& channel,
    const AutomationFxChannelNames& name) {
  TParam* param = editableParameter(channel.fx, channel.parameter);
  auto* pixel   = dynamic_cast<TPixelParam*>(param);
  if (pixel && channel.component == 3 && !pixel->isMatteEnabled())
    throw Error("UNSUPPORTED_PARAMETER",
                "This color has no native matte: the effect never reads its "
                "alpha channel.",
                channelDetails(name, channel));
  requireLinkedEditable(sheet, channel.fx);
  if (!channel.curve->isEditorLocked()) return;
  QJsonObject details = channelDetails(name, channel);
  details.insert("reason", "curve_locked");
  throw Error("locked", "The curve is locked in the editor; unlock it first.",
              details);
}

void automationValidateFxChannelEdit(
    Document& document, const AutomationFxChannel& channel,
    const std::function<void(TDoubleParam&)>& edit) {
  automationValidateEffectChannelEdit(channel, fxIdsOf(document), edit);
}

void automationValidateEffectChannelEdit(
    const AutomationFxChannel& channel, const AutomationFxChannelNames& name,
    const std::function<void(TDoubleParam&)>& edit) {
  TFx* native    = parameterFx(channel.fx);
  TFxP candidate = native->clone(false);
  candidate->setFxVersion(native->getFxVersion());
  TDoubleParam* curve = channelCurve(candidate.getPointer(), channel);
  if (!curve)
    throw Error("NATIVE_FAILURE", "The effect's copy lacks the edited channel.",
                channelDetails(name, channel));
  edit(*curve);
  try {
    validateAutomationFxProfile(candidate.getPointer());
  } catch (Error& error) {
    error.details.insert("fx_id", name(channel.fx));
    throw;
  }
}

void automationAddFxAffected(Document& document, TFx* fx, QJsonObject& result) {
  result.insert("fx_id", document.idForFx(fx));
  addAffected(document, fx, result);
}

void automationRequireProfileFx(TFx* fx) { requireEditable(fx); }

void automationRequireColumnUnlocked(TXsheet* sheet, TFx* fx) {
  requireColumnEditable(sheet, fx);
}

std::vector<TFx*> automationLinkedNodes(TFx* fx) { return linkedNodes(fx); }

void automationRequireLinkedUnlocked(TXsheet* sheet, TFx* fx) {
  requireLinkedEditable(sheet, fx);
}

void automationRequireUnlockedCurve(TFx*, TParam* param, const QString& name,
                                    const QString& fxId) {
  requireUnlockedCurve(param, name, fxId);
}

TParam* automationEditableParameter(TFx* fx, const QString& name) {
  return editableParameter(fx, name);
}

QJsonObject automationParameterValueSchema(TFx* fx, TParam* param,
                                           const QString& name) {
  return profileSchema(fx, param, name);
}

void automationValidateParameterValue(const AutomationFxEdit& edit,
                                      const QJsonValue& value,
                                      const QJsonObject& schema) {
  validateValue(edit, value, schema);
}

void automationValidateParameterKind(TParam* param, bool key) {
  validateParameterEdit(param, key);
}

void automationValidateEditedProfile(TFx* fx, const QString& name,
                                     const QJsonValue& value, int frame,
                                     bool key) {
  validateEditedProfile(fx, name, value, frame, key, nullptr);
}

bool automationParameterUnchanged(TParam* param, const QJsonValue& value,
                                  const AutomationFxEdit& edit) {
  return unchangedParameter(param, value, edit);
}

void automationApplyParameter(TParam* param, const QJsonValue& value,
                              const AutomationFxEdit& edit) {
  applyParameter(param, value, edit);
}

void automationVerifyParameterEdit(TParam* param, const QJsonValue& value,
                                   const AutomationFxEdit& edit) {
  verifyParameterEdit(param, value, edit);
}

QJsonObject automationDescribeParameter(TFx* fx, TParam* param,
                                        const QString& name, double frame) {
  return parameterDescription(fx, param, name, frame);
}

TFxPort* automationEditablePort(TFx* fx, const QString& name) {
  return editablePort(fx, name);
}

void automationValidateConnection(FxDag* graph, TFx* destination, TFxPort* port,
                                  TFx* source) {
  validateConnection(graph, destination, port, source);
}

bool automationFxDependsOn(TFx* fx, TFx* target, FxDag* graph) {
  return dependsOn(fx, target, graph);
}

void automationRequireTerminalEditable(TFx* fx) { requireTerminalEditable(fx); }

void automationRequireFxDeletable(TXsheet* sheet, TFx* fx) {
  requireDeletable(sheet, fx);
}

int automationGeneratorColumnIndex(TXsheet& sheet) {
  return generatorColumnIndex(sheet);
}

QJsonObject automationDescribeFx(TFx* fx, FxDag* graph,
                                 const AutomationFxNames& names) {
  return describeNamedFx(fx, graph, names);
}

}  // namespace GroundzeroAutomation
