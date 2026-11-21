#include "automation_rig_controls.h"
#include "automation.h"
#include "automation_object.h"
#include "automation_rig.h"

#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"

#include <QUuid>

#include <algorithm>
#include <map>
#include <set>

// Published channels (fork feature, include/toonz/tstageobject.h): named
// ports on a stage object, each the base curve of a channel or the weight of
// an offset layer it finds by name. The worker edits them with the
// TStageObject methods, as the Rig view's commands do
// (TStageObjectCmd::publishChannel, tstageobjectcmd.cpp), without their undo.
namespace GroundzeroAutomation {
namespace {

constexpr int MaxObjectControls = 32;
constexpr int MaxSceneControls  = 1024;

using Port = TStageObject::PublishedChannel;

struct ControlRef final {
  TStageObject* object;
  int index;
};

[[noreturn]] void invalid(const QString& message,
                          const QJsonObject& details = {}) {
  throw Error("invalid_params", message, details);
}

const AutomationRigChannel* exposedChannel(int native) {
  for (const auto& channel : automationRigChannels())
    if (channel.native == native) return &channel;
  return nullptr;
}

const AutomationRigChannel* exposedChannel(const QString& name) {
  for (const auto& channel : automationRigChannels())
    if (name == channel.name) return &channel;
  return nullptr;
}

// Multiplane depth channels stay out of the profile (w6-structure D-AC-3): a
// native port on them is saved without its channel and reloads as T_X.
[[noreturn]] void multiplaneDepth(const QString& channel) {
  throw Error(
      "unsupported_channel",
      "focus_z and aperture act only through Multiplane Depth, which "
      "no tool exposes.",
      {{"channel", channel}, {"reason", "multiplane_depth_not_exposed"}});
}

QString multiplaneName(int native) {
  if (native == TStageObject::T_FocusZ) return "focus_z";
  if (native == TStageObject::T_Aperture) return "aperture";
  return {};
}

int sceneControlCount(const TStageObjectTree& stage) {
  int total = 0;
  for (int index = 0; index < stage.getStageObjectCount(); ++index)
    total += stage.getStageObject(index)->getPublishedChannelCount();
  return total;
}

TStageObjectTree& controlStage(Document& document) {
  return *document.scene->getXsheet()->getStageObjectTree();
}

bool samePort(const Port& left, const Port& right) {
  return left.m_name == right.m_name && left.m_channel == right.m_channel &&
         left.m_layer == right.m_layer;
}

// Handles name objects, which the native API passes as const.
QString ownerId(Document& document, const TStageObject& object) {
  return document.idForObject(const_cast<TStageObject*>(&object));
}

QString controlId(Document& document, const TStageObject& object,
                  const std::wstring& name) {
  const QString owner = ownerId(document, object);
  for (auto entry = document.controls.constBegin();
       entry != document.controls.constEnd(); ++entry)
    if (entry.value().object == owner && entry.value().name == name)
      return entry.key();
  const QString id =
      "control_" + QUuid::createUuid().toString(QUuid::WithoutBraces);
  document.controls.insert(id, {owner, name});
  return id;
}

void forgetControl(Document& document, const TStageObject& object,
                   const std::wstring& name) {
  const QString owner = ownerId(document, object);
  for (auto entry = document.controls.begin();
       entry != document.controls.end();) {
    if (entry.value().object == owner && entry.value().name == name)
      entry = document.controls.erase(entry);
    else
      ++entry;
  }
}

ControlRef resolveControl(Document& document, const QString& id) {
  const auto found = document.controls.constFind(id);
  if (found != document.controls.constEnd()) {
    TStageObject* object = document.objects.value(found.value().object);
    const int index =
        object ? object->findPublishedChannel(found.value().name) : -1;
    if (index >= 0) return {object, index};
  }
  throw Error("invalid_handle",
              "The control handle is unknown, unpublished or belongs to "
              "another document.");
}

QJsonObject controlTargetRecord(Document& document, const TStageObject& object,
                                const Port& port) {
  if (port.isLayerWeight()) {
    const int layer = object.findOffsetLayer(port.m_layer);
    return {{"kind", "layer_weight"},
            {"layer_id", layer < 0 ? QJsonValue()
                                   : QJsonValue(automationLayerId(
                                         document, object, layer))},
            {"layer_name", QString::fromStdWString(port.m_layer)},
            {"unit", "scalar"}};
  }
  const AutomationRigChannel* channel = exposedChannel(port.m_channel);
  if (!channel)
    throw Error("native_error", "A control targets an unexposed channel.");
  return {{"kind", "base_channel"},
          {"channel", channel->name},
          {"unit", channel->unit}};
}

QJsonObject controlRecord(Document& document, const TStageObject& object,
                          int index) {
  const Port& port = object.getPublishedChannel(index);
  return {{"control_id", controlId(document, object, port.m_name)},
          {"object_id", ownerId(document, object)},
          {"name", QString::fromStdWString(port.m_name)},
          {"index", index},
          {"target", controlTargetRecord(document, object, port)},
          {"resolved", object.getPublishedParam(index) != nullptr}};
}

// The port a request asks for, named `name`, on `object`.
Port requestedPort(Document& document, const TStageObject& object,
                   const QString& name, const QJsonObject& target) {
  Port port;
  port.m_name = name.toStdWString();
  if (target.value("kind") == "layer_weight") {
    const auto layer =
        automationLayer(document, requiredString(target, "layer_id"));
    if (layer.object != &object)
      invalid("A weight control's layer must belong to its object.",
              {{"layer_id", target.value("layer_id")}});
    port.m_channel = TStageObject::T_ChannelCount;
    port.m_layer   = layer.object->getOffsetLayer(layer.index).m_name;
    return port;
  }
  const QString channel = target.value("channel").toString();
  if (channel == "focus_z" || channel == "aperture") multiplaneDepth(channel);
  const AutomationRigChannel* exposed = exposedChannel(channel);
  if (!exposed)
    throw Error("unsupported_channel",
                "Controls publish x, y, z, rotation, scale_x, scale_y, scale "
                "or a layer weight.",
                {{"channel", channel}});
  port.m_channel = static_cast<TStageObject::Channel>(exposed->native);
  return port;
}

QString controlName(const QJsonObject& params, const QString& fallback) {
  const QString name = params.value("name").toString(fallback);
  requireAutomationName(name);
  return name;
}

void requireFreeControlName(const TStageObject& object, const QString& name) {
  if (object.findPublishedChannel(name.toStdWString()) >= 0)
    throw Error("name_conflict", "The object already has a control named so.",
                {{"name", name}});
}

QJsonValue publishControl(Context& context, const QJsonObject& params) {
  auto& document       = automationRigDocument(context, params);
  TStageObject* object = document.object(requiredString(params, "object_id"));
  requireAutomationUnlocked(*document.scene, *object);
  const QString name = controlName(params, QString());
  requireFreeControlName(*object, name);
  const Port port =
      requestedPort(document, *object, name, params.value("target").toObject());
  if (object->getPublishedChannelCount() >= MaxObjectControls)
    throw Error("resource_limit", "An object holds at most 32 controls.");
  if (sceneControlCount(controlStage(document)) >= MaxSceneControls)
    throw Error("resource_limit", "A scene holds at most 1024 controls.");
  context.markMutationStarted();
  const int index = object->getPublishedChannelCount();
  object->insertPublishedChannel(index, port);
  if (object->getPublishedChannelCount() != index + 1)
    throw Error("native_error", "The native object refused the control.");
  return QJsonObject{{"control", controlRecord(document, *object, index)}};
}

// Native ports have no rename: the port is removed and the new one inserted
// at the same index, so the list order is kept (RA-2).
QJsonValue updateControl(Context& context, const QJsonObject& params) {
  auto& document   = automationRigDocument(context, params);
  const QString id = requiredString(params, "control_id");
  const auto ref   = resolveControl(document, id);
  requireAutomationUnlocked(*document.scene, *ref.object);
  if (!params.contains("name") && !params.contains("target"))
    invalid("Supply name, target or both.");
  const Port current = ref.object->getPublishedChannel(ref.index);
  const QString name =
      controlName(params, QString::fromStdWString(current.m_name));
  if (name.toStdWString() != current.m_name)
    requireFreeControlName(*ref.object, name);
  Port updated = current;
  if (params.contains("target"))
    updated = requestedPort(document, *ref.object, name,
                            params.value("target").toObject());
  updated.m_name = name.toStdWString();
  if (!samePort(updated, current)) {
    context.markMutationStarted();
    ref.object->removePublishedChannel(ref.index);
    ref.object->insertPublishedChannel(ref.index, updated);
    document.controls[id].name = updated.m_name;
  }
  return QJsonObject{
      {"control", controlRecord(document, *ref.object, ref.index)}};
}

QJsonValue unpublishControl(Context& context, const QJsonObject& params) {
  auto& document   = automationRigDocument(context, params);
  const QString id = requiredString(params, "control_id");
  const auto ref   = resolveControl(document, id);
  requireAutomationUnlocked(*document.scene, *ref.object);
  context.markMutationStarted();
  const Port removed = ref.object->removePublishedChannel(ref.index);
  document.controls.remove(id);
  return QJsonObject{{"control_id", id},
                     {"object_id", document.idForObject(ref.object)},
                     {"removed_name", QString::fromStdWString(removed.m_name)}};
}

QJsonObject targetInputSchema() {
  const QJsonObject base = automationStrictSchema(
      {{"kind", QJsonObject{{"const", "base_channel"}}},
       {"channel",
        QJsonObject{
            {"type", "string"},
            {"enum", QJsonArray{"x", "y", "z", "rotation", "scale_x", "scale_y",
                                "scale", "focus_z", "aperture"}}}}},
      {"kind", "channel"});
  const QJsonObject weight =
      automationStrictSchema({{"kind", QJsonObject{{"const", "layer_weight"}}},
                              {"layer_id", automationIdSchema()}},
                             {"kind", "layer_id"});
  return {{"oneOf", QJsonArray{base, weight}}};
}

}  // namespace

QJsonArray rigControlOperations() {
  QJsonArray catalog;
  const auto id = automationIdSchema();
  addAutomationRigTool(
      catalog, "control.publish",
      "Publish a named control on an object: one of its seven base channels "
      "or an offset layer's weight, found by layer name as the editor's Rig "
      "view does. focus_z and aperture are refused. Reverse with "
      "control.unpublish.",
      {{"object_id", id},
       {"name", boundedNameSchema(256, true)},
       {"target", targetInputSchema()}},
      {"object_id", "name", "target"}, true);
  addAutomationRigTool(
      catalog, "control.update",
      "Rename a control or point it at another target; its position in the "
      "object's control list is kept.",
      {{"control_id", id},
       {"name", boundedNameSchema(256, true)},
       {"target", targetInputSchema()}},
      {"control_id"}, true);
  addAutomationRigTool(
      catalog, "control.unpublish",
      "Remove a control. The curve it exposed is left as it is.",
      {{"control_id", id}}, {"control_id"}, true);
  return catalog;
}

QJsonValue executeRigControls(Context& context, const QString& method,
                              const QJsonObject& params) {
  static const std::map<QString, QJsonValue (*)(Context&, const QJsonObject&)>
      handlers{{"control.publish", publishControl},
               {"control.update", updateControl},
               {"control.unpublish", unpublishControl}};
  const auto found = handlers.find(method);
  if (found == handlers.end()) return executeObject(context, method, params);
  return found->second(context, params);
}

void validateAutomationControls(const TStageObject& object, int& total) {
  for (const int native : {TStageObject::T_FocusZ, TStageObject::T_Aperture})
    if (!object.getParam(static_cast<TStageObject::Channel>(native))
             ->isDefault())
      multiplaneDepth(multiplaneName(native));
  const int count = object.getPublishedChannelCount();
  if (count > MaxObjectControls)
    throw Error("resource_limit", "An object holds at most 32 controls.");
  total += count;
  if (total > MaxSceneControls)
    throw Error("resource_limit", "A scene holds at most 1024 controls.");
  std::set<std::wstring> names;
  for (int index = 0; index < count; ++index) {
    const Port& port = object.getPublishedChannel(index);
    requireAutomationName(QString::fromStdWString(port.m_name));
    if (!names.insert(port.m_name).second)
      invalid("Control names must be unique on their object.",
              {{"name", QString::fromStdWString(port.m_name)}});
    if (port.isLayerWeight()) {
      if (object.findOffsetLayer(port.m_layer) < 0)
        invalid("A weight control names an offset layer its object lacks.",
                {{"name", QString::fromStdWString(port.m_name)},
                 {"layer_name", QString::fromStdWString(port.m_layer)}});
      continue;
    }
    const QString multiplane = multiplaneName(port.m_channel);
    if (!multiplane.isEmpty()) multiplaneDepth(multiplane);
    if (!exposedChannel(port.m_channel))
      throw Error("unsupported_target",
                  "Controls publish the seven exposed channels or a layer "
                  "weight.",
                  {{"name", QString::fromStdWString(port.m_name)}});
  }
}

QJsonArray automationControlRecords(Document& document,
                                    const TStageObject& object) {
  QJsonArray records;
  for (int index = 0; index < object.getPublishedChannelCount(); ++index)
    records.append(controlRecord(document, object, index));
  return records;
}

void registerAutomationControls(Document& document,
                                const TStageObject& object) {
  for (int index = 0; index < object.getPublishedChannelCount(); ++index)
    controlId(document, object, object.getPublishedChannel(index).m_name);
}

QJsonArray automationControlMap(Document& document, const TStageObject& source,
                                const TStageObject& copy) {
  QJsonArray map;
  const int count = std::min(source.getPublishedChannelCount(),
                             copy.getPublishedChannelCount());
  for (int index = 0; index < count; ++index)
    map.append(QJsonObject{
        {"source_control_id",
         controlId(document, source, source.getPublishedChannel(index).m_name)},
        {"control_id",
         controlId(document, copy, copy.getPublishedChannel(index).m_name)}});
  return map;
}

QJsonArray automationWeightControls(Document& document,
                                    const TStageObject& object,
                                    const std::wstring& layer) {
  QJsonArray records;
  for (int index = 0; index < object.getPublishedChannelCount(); ++index) {
    const Port& port = object.getPublishedChannel(index);
    if (port.isLayerWeight() && port.m_layer == layer)
      records.append(controlRecord(document, object, index));
  }
  return records;
}

QJsonArray automationUnpublishWeightControls(Document& document,
                                             TStageObject& object,
                                             const std::wstring& layer) {
  const QJsonArray records = automationWeightControls(document, object, layer);
  for (int index = object.getPublishedChannelCount() - 1; index >= 0; --index) {
    const Port& port = object.getPublishedChannel(index);
    if (!port.isLayerWeight() || port.m_layer != layer) continue;
    forgetControl(document, object, port.m_name);
    object.removePublishedChannel(index);
  }
  return records;
}

TStageObject* automationControlObject(Document& document, const QString& id) {
  return resolveControl(document, id).object;
}

}  // namespace GroundzeroAutomation
