#include "automation.h"
#include "automation_deformer.h"
#include "automation_plastic.h"
#include "automation_scene_shared.h"

#include "ext/plasticdeformerstorage.h"
#include "ext/plasticskeleton.h"
#include "ext/plasticskeletondeformation.h"
#include "tdoubleparam.h"
#include "tdoublekeyframe.h"
#include "tmeshimage.h"
#include "toonz/stage.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"
#include "toonz/txshcell.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <vector>

namespace GroundzeroAutomation {
namespace {

constexpr int kMaxSkeletons = 64;
constexpr int kMaxVertices  = 256;
constexpr double kInch      = 1000;
constexpr double kAngle     = 360;

QJsonObject handleSchema() {
  return {{"type", "string"}, {"minLength", 1}, {"maxLength", 128}};
}

QJsonObject integerSchema(int minimum, int maximum) {
  return {{"type", "integer"}, {"minimum", minimum}, {"maximum", maximum}};
}

QJsonObject numberSchema(double minimum, double maximum) {
  return {{"type", "number"}, {"minimum", minimum}, {"maximum", maximum}};
}

QJsonObject strictSchema(const QJsonObject& properties,
                         const QJsonArray& required) {
  return {{"type", "object"},
          {"properties", properties},
          {"required", required},
          {"additionalProperties", false}};
}

QJsonObject constSchema(const QString& value) {
  return {{"type", "string"}, {"enum", QJsonArray{value}}};
}

QJsonObject enumSchema(const QStringList& values) {
  return {{"type", "string"}, {"enum", QJsonArray::fromStringList(values)}};
}

QJsonObject nullableAngle() {
  return {{"oneOf", QJsonArray{numberSchema(-kAngle, kAngle),
                               QJsonObject{{"type", "null"}}}}};
}

QJsonObject tool(const QString& name, const QString& description,
                 QJsonObject fields, QJsonArray required, bool writes) {
  fields.insert("document_id", handleSchema());
  fields.insert("expected_revision", handleSchema());
  required.prepend("expected_revision");
  required.prepend("document_id");
  if (writes) {
    fields.insert("operation_id", handleSchema());
    required.insert(2, "operation_id");
  }
  QJsonObject descriptor = operation(name, description, {}, {}, writes);
  descriptor.insert("inputSchema", strictSchema(fields, required));
  return descriptor;
}

QJsonObject positionSchema() {
  return strictSchema(
      {{"x", numberSchema(-kInch, kInch)}, {"y", numberSchema(-kInch, kInch)}},
      {"x", "y"});
}

QJsonObject vertexInputSchema() {
  return strictSchema({{"name", boundedNameSchema(256, true)},
                       {"parent", integerSchema(-1, kMaxVertices - 1)},
                       {"position", positionSchema()},
                       {"min_angle", numberSchema(-kAngle, kAngle)},
                       {"max_angle", numberSchema(-kAngle, kAngle)},
                       {"interpolate", QJsonObject{{"type", "boolean"}}}},
                      {"name", "parent", "position"});
}

QJsonObject editSchema() {
  const QJsonObject name = boundedNameSchema(256, true);
  return {
      {"oneOf",
       QJsonArray{
           strictSchema({{"kind", constSchema("add_vertex")},
                         {"vertex", vertexInputSchema()}},
                        {"kind", "vertex"}),
           strictSchema({{"kind", constSchema("move_rest")},
                         {"name", name},
                         {"position", positionSchema()}},
                        {"kind", "name", "position"}),
           strictSchema({{"kind", constSchema("rename_vertex")},
                         {"name", name},
                         {"new_name", name},
                         {"shared_animation_policy",
                          enumSchema({"refuse_if_shared", "move_channels"})},
                         {"handle_policy",
                          enumSchema({"refuse", "retarget_child_handles"})}},
                        {"kind", "name", "new_name", "shared_animation_policy",
                         "handle_policy"}),
           strictSchema({{"kind", constSchema("remove_vertex")},
                         {"name", name},
                         {"dependents_policy", constSchema("refuse")}},
                        {"kind", "name", "dependents_policy"}),
           strictSchema(
               {{"kind", constSchema("set_limits")},
                {"name", name},
                {"min_angle", nullableAngle()},
                {"max_angle", nullableAngle()},
                {"interpolate", QJsonObject{{"type", "boolean"}}}},
               {"kind", "name", "min_angle", "max_angle", "interpolate"})}}};
}

}  // namespace

void addPlasticSkeletonTools(QJsonArray& catalog) {
  const QJsonObject column   = handleSchema();
  const QJsonObject skeleton = integerSchema(1, kMaxSkeletons);
  catalog.append(tool(
      "plastic.skeleton.create",
      "Create a skeleton on a mesh column: a vertex tree with its rest pose "
      "in inches; vertex 0 is the root.",
      {{"column_id", column},
       {"skeleton_id", skeleton},
       {"vertices", QJsonObject{{"type", "array"},
                                {"items", vertexInputSchema()},
                                {"minItems", 1},
                                {"maxItems", kMaxVertices}}}},
      {"column_id", "skeleton_id", "vertices"}, true));
  catalog.append(
      tool("plastic.skeleton.inspect",
           "Read a mesh column's skeletons, rest and deformed at a frame, the "
           "active skeleton there and the objects that depend on the rig.",
           {{"column_id", column}, {"frame", integerSchema(0, 1000000)}},
           {"column_id", "frame"}, false));
  catalog.append(
      tool("plastic.skeleton.edit",
           "Apply one structural edit to a skeleton. Renames never join or "
           "silently split vertex animation; removals refuse while handles or "
           "keys depend on the vertex.",
           {{"column_id", column},
            {"skeleton_id", skeleton},
            {"edit", editSchema()}},
           {"column_id", "skeleton_id", "edit"}, true));
  catalog.append(tool(
      "plastic.skeleton.delete",
      "Remove one skeleton from a mesh column; skeleton-id keys that select "
      "it are refused or removed.",
      {{"column_id", column},
       {"skeleton_id", skeleton},
       {"keys_policy",
        enumSchema({"refuse_if_selected", "remove_selecting_keys"})}},
      {"column_id", "skeleton_id", "keys_policy"}, true));
  catalog.append(tool(
      "plastic.deformation.detach",
      "Remove a mesh column's whole Plastic deformation: every skeleton and "
      "its animation.",
      {{"column_id", column}, {"dependents_policy", constSchema("refuse")}},
      {"column_id", "dependents_policy"}, true));
}

namespace {

// ---------------------------------------------------------------------------
// The mesh column a skeleton tool names.

struct Rig final {
  TXsheet* sheet       = nullptr;
  TXshColumn* column   = nullptr;
  TStageObject* object = nullptr;
};

[[noreturn]] void refuse(const QString& code, const QString& reason,
                         const QString& message, QJsonObject details = {}) {
  details.insert("reason", reason);
  throw Error(code, message, details);
}

TPointD meshDpi(TXshColumn* column) {
  int first = 0, last = -1;
  column->getRange(first, last);
  for (int row = first; row <= last; ++row) {
    TXshSimpleLevel* level =
        column->getCellColumn()->getCell(row).getSimpleLevel();
    if (!level) continue;
    const TMeshImageP mesh = level->getFrame(
        column->getCellColumn()->getCell(row).getFrameId(), false);
    double x = 0, y = 0;
    if (mesh) mesh->getDpi(x, y);
    if (x > 0 && y > 0) return TPointD(x, y);
  }
  refuse("unsupported_target", "no_mesh",
         "The mesh column shows no mesh drawing to place a skeleton on.");
}

Rig meshRig(Document& document, const QJsonObject& params, bool write) {
  Rig rig;
  rig.sheet  = document.scene->getXsheet();
  rig.column = document.column(requiredString(params, "column_id"));
  if (!rig.column || !rig.column->getMeshColumn())
    refuse("unsupported_target", "not_a_mesh_column",
           "Skeletons sit on mesh columns; make one with plastic.mesh.create.");
  if (rig.column->getXsheet() != rig.sheet || rig.column->getIndex() < 0)
    refuse("unsupported_target", "not_in_sheet",
           "The column is not in the document's current sheet.");
  rig.object = rig.sheet->getStageObject(
      TStageObjectId::ColumnId(rig.column->getIndex()));
  if (write) SceneShared::requireEditable(document, rig.object);
  meshDpi(rig.column);
  return rig;
}

SkDP deformationOf(const Rig& rig) {
  return rig.object->getPlasticSkeletonDeformation();
}

PlasticSkeletonP requireSkeleton(const Rig& rig, int id) {
  const SkDP deformation = deformationOf(rig);
  const PlasticSkeletonP skeleton =
      deformation ? deformation->skeleton(id) : PlasticSkeletonP();
  if (!skeleton)
    refuse("not_found", "skeleton_id",
           "The column has no skeleton with that id.", {{"skeleton_id", id}});
  return skeleton;
}

int vertexNamed(const PlasticSkeleton& skeleton, const QString& name) {
  for (auto it = skeleton.vertices().begin(); it != skeleton.vertices().end();
       ++it)
    if (it->name() == name) return int(it.index());
  return -1;
}

int requireVertex(const PlasticSkeleton& skeleton, const QString& name) {
  const int vertex = vertexNamed(skeleton, name);
  if (vertex < 0)
    refuse("not_found", "vertex_name",
           "The skeleton has no vertex of that name.", {{"name", name}});
  return vertex;
}

// Skeletons are in the column's stage units (Stage::inch per inch):
// PlasticDeformerFx maps them to mesh pixels by the mesh DPI over
// Stage::inch, and vertex handles place children in them. A vertex's rest
// position is saved with every digit (W6D-4), so it is not rounded here.
TPointD toNative(const QJsonObject& position) {
  return TPointD(position.value("x").toDouble() * Stage::inch,
                 position.value("y").toDouble() * Stage::inch);
}

QJsonObject inches(const TPointD& point) {
  return {{"x", automationPlasticInches(point.x)},
          {"y", automationPlasticInches(point.y)}};
}

QJsonValue angleLimit(double value) {
  return std::fabs(value) > kAngle ? QJsonValue() : QJsonValue(value);
}

QJsonArray verticesJson(const Rig& rig, int id, double frame) {
  const SkDP deformation      = deformationOf(rig);
  const PlasticSkeletonP rest = deformation->skeleton(id);
  PlasticSkeleton deformed;
  deformation->storeDeformedSkeleton(id, frame, deformed);
  QJsonArray result;
  for (auto it = rest->vertices().begin(); it != rest->vertices().end(); ++it) {
    const int v = int(it.index());
    result.append(QJsonObject{{"name", it->name()},
                              {"parent", it->parent()},
                              {"rest", inches(it->P())},
                              {"deformed", inches(deformed.vertex(v).P())},
                              {"hook_number", deformation->hookNumber(id, v)},
                              {"min_angle", angleLimit(it->m_minAngle)},
                              {"max_angle", angleLimit(it->m_maxAngle)},
                              {"interpolate", it->m_interpolate}});
  }
  return result;
}

// PA-7: the native tools invalidate every cache of a rig they edit.
void invalidate(const SkDP& deformation) {
  PlasticDeformerStorage::instance()->invalidateSkeleton(
      deformation.getPointer(), -1, PlasticDeformerStorage::ALL);
}

// ---------------------------------------------------------------------------
// plastic.skeleton.create

void applyLimits(PlasticSkeletonVertex& vertex, const QJsonObject& input) {
  const auto limit = [&input](const char* field, double fallback) {
    const QJsonValue value = input.value(field);
    return value.isDouble() ? value.toDouble() : fallback;
  };
  vertex.m_minAngle = limit("min_angle", -(std::numeric_limits<double>::max)());
  vertex.m_maxAngle = limit("max_angle", (std::numeric_limits<double>::max)());
  vertex.m_interpolate = input.value("interpolate").toBool(true);
  if (vertex.m_minAngle > vertex.m_maxAngle)
    refuse("invalid_params", "angle_limits",
           "min_angle must not exceed max_angle.");
}

PlasticSkeletonP buildSkeleton(const Rig& rig, const QJsonArray& vertices) {
  PlasticSkeletonP skeleton(new PlasticSkeleton);
  std::set<QString> names;
  for (int index = 0; index < vertices.size(); ++index) {
    const QJsonObject input = vertices[index].toObject();
    const int parent        = input.value("parent").toInt();
    if ((index == 0) != (parent == -1) || parent >= index)
      refuse("invalid_params", "vertex_order",
             "Vertex 0 is the root (parent -1) and every other vertex names "
             "an earlier vertex as its parent.",
             {{"index", index}});
    const QString name = input.value("name").toString();
    if (!names.insert(name).second)
      refuse("name_conflict", "vertex_name",
             "Vertex names are unique in a skeleton.", {{"name", name}});
    PlasticSkeletonVertex vertex(
        toNative(input.value("position").toObject()));
    applyLimits(vertex, input);
    const int added = skeleton->addVertex(vertex, parent);
    skeleton->setVertexName(added, name);
  }
  return skeleton;
}

QJsonObject skeletonResult(Document& document, const Rig& rig,
                           const QJsonObject& params, int id) {
  return {{"document_id", document.id},
          {"revision", document.revisionText()},
          {"operation_id", params.value("operation_id")},
          {"column_id", params.value("column_id")},
          {"skeleton_id", id},
          {"vertices", verticesJson(rig, id, 0)}};
}

QJsonValue createSkeleton(Context& context, const QJsonObject& params) {
  Document& document = automationDeformerDocument(context, params);
  const Rig rig      = meshRig(document, params, true);
  const int id       = params.value("skeleton_id").toInt();
  SkDP deformation   = deformationOf(rig);
  if (deformation && deformation->skeleton(id))
    refuse("already_exists", "skeleton_id",
           "The column already has a skeleton with that id.",
           {{"skeleton_id", id}});
  if (deformation && deformation->skeletonsCount() >= kMaxSkeletons)
    throw Error("resource_limit", "A mesh column holds at most 64 skeletons.");
  const PlasticSkeletonP skeleton =
      buildSkeleton(rig, params.value("vertices").toArray());
  context.markMutationStarted();
  if (!deformation) {
    deformation = new PlasticSkeletonDeformation;
    // The active skeleton without keys is the default value: this one.
    deformation->skeletonIdsParam()->setDefaultValue(id);
    rig.object->setPlasticSkeletonDeformation(deformation);
  }
  deformation->attach(id, skeleton.getPointer());
  invalidate(deformation);
  return skeletonResult(document, rig, params, id);
}

// ---------------------------------------------------------------------------
// plastic.skeleton.inspect

QJsonArray dependents(Document& document, const Rig& rig) {
  QJsonArray result;
  const SkDP deformation = deformationOf(rig);
  TStageObjectTree* tree = rig.sheet->getStageObjectTree();
  for (int index = 0; index < tree->getStageObjectCount(); ++index) {
    TStageObject* child = tree->getStageObject(index);
    if (child->getParent() != rig.object->getId()) continue;
    const std::string handle = child->getParentHandle();
    const bool hooked        = handle.rfind("H", 0) == 0;
    QString detail           = QString::fromStdString(handle);
    if (TStageObject::isSkeletonVertexHandle(handle))
      detail = "parent handle " + detail + " on vertex " +
               QString::fromStdString(
                   TStageObject::getSkeletonVertexName(handle));
    else if (hooked && deformation) {
      const int number = std::atoi(handle.c_str() + 1);
      detail           = "parent handle " + detail + " on vertex " +
                         deformation->vertexName(number);
    }
    result.append(
        QJsonObject{{"kind", hooked ? "plastic_vertex_handle" : "child_object"},
                    {"object_id", document.idForObject(child)},
                    {"detail", detail}});
  }
  return result;
}

QJsonValue inspectSkeleton(Context& context, const QJsonObject& params) {
  Document& document     = automationDeformerDocument(context, params);
  const Rig rig          = meshRig(document, params, false);
  const SkDP deformation = deformationOf(rig);
  if (!deformation)
    refuse("not_found", "no_deformation",
           "The mesh column has no Plastic deformation.");
  const double frame = params.value("frame").toInt();
  QJsonArray skeletons;
  PlasticSkeletonDeformation::skelId_iterator id, end;
  deformation->skeletonIds(id, end);
  for (; id != end; ++id)
    skeletons.append(QJsonObject{{"skeleton_id", *id},
                                 {"vertices", verticesJson(rig, *id, frame)}});
  return QJsonObject{{"document_id", document.id},
                     {"revision", document.revisionText()},
                     {"active_skeleton_id", deformation->skeletonId(frame)},
                     {"skeletons", skeletons},
                     {"dependents", dependents(document, rig)}};
}

// ---------------------------------------------------------------------------
// plastic.skeleton.edit

// Children hanging from a vertex: by name ("H0:<name>", which follows the
// name in whichever skeleton is active) or by its hook number ("H<n>").
std::vector<TStageObject*> hookedChildren(const Rig& rig, const QString& name,
                                          int hookNumber) {
  std::vector<TStageObject*> result;
  const std::string byName =
      TStageObject::getSkeletonVertexHandle(name.toStdString());
  const std::string byNumber =
      hookNumber > 0 ? "H" + std::to_string(hookNumber) : std::string();
  TStageObjectTree* tree = rig.sheet->getStageObjectTree();
  for (int index = 0; index < tree->getStageObjectCount(); ++index) {
    TStageObject* child      = tree->getStageObject(index);
    const std::string handle = child->getParentHandle();
    if (child->getParent() == rig.object->getId() &&
        (handle == byName || (!byNumber.empty() && handle == byNumber)))
      result.push_back(child);
  }
  return result;
}

int nameUsers(const SkDP& deformation, const QString& name) {
  PlasticSkeletonDeformation::vx_iterator begin, end;
  deformation->vdSkeletonVertices(name, begin, end);
  return int(std::distance(begin, end));
}

QJsonArray objectIds(Document& document,
                     const std::vector<TStageObject*>& objects) {
  QJsonArray ids;
  for (TStageObject* object : objects) ids.append(document.idForObject(object));
  return ids;
}

struct EditOutcome final {
  QJsonArray retargeted;
  QJsonArray moved;
};

void addVertex(Context& context, const Rig& rig, PlasticSkeleton& skeleton,
               const QJsonObject& edit) {
  const QJsonObject input = edit.value("vertex").toObject();
  const int parent        = input.value("parent").toInt();
  if (parent < 0 || !skeleton.vertices().isValid(parent))
    refuse("invalid_params", "vertex_order",
           "A new vertex names an existing vertex as its parent.");
  if (skeleton.verticesCount() >= kMaxVertices)
    throw Error("resource_limit", "A skeleton holds at most 256 vertices.");
  const QString name = input.value("name").toString();
  if (vertexNamed(skeleton, name) >= 0)
    refuse("name_conflict", "vertex_name",
           "Vertex names are unique in a skeleton.", {{"name", name}});
  PlasticSkeletonVertex vertex(
      toNative(input.value("position").toObject()));
  applyLimits(vertex, input);
  context.markMutationStarted();
  const int added = skeleton.addVertex(vertex, parent);
  skeleton.setVertexName(added, name);
}

void renameVertex(Context& context, Document& document, const Rig& rig,
                  PlasticSkeleton& skeleton, const QJsonObject& edit,
                  EditOutcome& outcome) {
  const QString name    = edit.value("name").toString();
  const QString renamed = edit.value("new_name").toString();
  const int vertex      = requireVertex(skeleton, name);
  if (name == renamed) return;
  const SkDP deformation = deformationOf(rig);
  if (vertexNamed(skeleton, renamed) >= 0 ||
      deformation->vertexDeformation(renamed))
    refuse("name_conflict", "vertex_name",
           "Another vertex or its animation already has the new name; "
           "renaming onto it would join their animation.",
           {{"name", renamed}});
  const bool shared = nameUsers(deformation, name) > 1;
  if (shared && edit.value("shared_animation_policy") == "refuse_if_shared")
    refuse("has_dependents", "shared_animation",
           "Vertices of other skeletons share this name's animation; "
           "renaming one would split it. Use move_channels to give the "
           "renamed vertex its own copy.");
  const std::vector<TStageObject*> hooked =
      hookedChildren(rig, name, deformation->hookNumber(name));
  const bool retarget = edit.value("handle_policy") == "retarget_child_handles";
  if (!hooked.empty() && (!retarget || shared))
    refuse("has_dependents", "child_handles",
           "Objects hang from this vertex's hook; retarget them, which is "
           "possible only when no other vertex keeps the old name.",
           {{"object_ids", objectIds(document, hooked)}});
  context.markMutationStarted();
  skeleton.setVertexName(vertex, renamed);
  if (shared)
    for (const char* channel : {"angle", "distance", "so"})
      outcome.moved.append(channel);
  for (TStageObject* child : hooked) {
    const std::string handle =
        TStageObject::isSkeletonVertexHandle(child->getParentHandle())
            ? TStageObject::getSkeletonVertexHandle(renamed.toStdString())
            : "H" + std::to_string(deformation->hookNumber(renamed));
    child->setParentHandle(handle);
    outcome.retargeted.append(
        QJsonObject{{"object_id", document.idForObject(child)},
                    {"parent_handle", QString::fromStdString(handle)}});
  }
}

void removeVertex(Context& context, Document& document, const Rig& rig,
                  PlasticSkeleton& skeleton, const QJsonObject& edit) {
  const QString name = edit.value("name").toString();
  const int vertex   = requireVertex(skeleton, name);
  if (skeleton.vertex(vertex).parent() < 0)
    refuse("invalid_params", "root_vertex",
           "The root vertex cannot be removed; delete the skeleton instead.");
  const SkDP deformation = deformationOf(rig);
  const std::vector<TStageObject*> hooked =
      nameUsers(deformation, name) > 1
          ? std::vector<TStageObject*>()
          : hookedChildren(rig, name, deformation->hookNumber(name));
  if (!hooked.empty())
    refuse("has_dependents", "child_handles",
           "Objects hang from this vertex's hook.",
           {{"object_ids", objectIds(document, hooked)}});
  context.markMutationStarted();
  skeleton.removeVertex(vertex);
  skeleton.squeeze();
}

void setLimits(Context& context, PlasticSkeleton& skeleton,
               const QJsonObject& edit) {
  PlasticSkeletonVertex& vertex =
      skeleton.vertex(requireVertex(skeleton, edit.value("name").toString()));
  PlasticSkeletonVertex next = vertex;
  next.m_minAngle            = edit.value("min_angle").isDouble()
                                   ? edit.value("min_angle").toDouble()
                                   : -(std::numeric_limits<double>::max)();
  next.m_maxAngle            = edit.value("max_angle").isDouble()
                                   ? edit.value("max_angle").toDouble()
                                   : (std::numeric_limits<double>::max)();
  next.m_interpolate         = edit.value("interpolate").toBool();
  if (next.m_minAngle > next.m_maxAngle)
    refuse("invalid_params", "angle_limits",
           "min_angle must not exceed max_angle.");
  if (next.m_minAngle == vertex.m_minAngle &&
      next.m_maxAngle == vertex.m_maxAngle &&
      next.m_interpolate == vertex.m_interpolate)
    return;
  context.markMutationStarted();
  vertex.m_minAngle    = next.m_minAngle;
  vertex.m_maxAngle    = next.m_maxAngle;
  vertex.m_interpolate = next.m_interpolate;
}

QJsonValue editSkeleton(Context& context, const QJsonObject& params) {
  Document& document        = automationDeformerDocument(context, params);
  const Rig rig             = meshRig(document, params, true);
  const int id              = params.value("skeleton_id").toInt();
  PlasticSkeletonP skeleton = requireSkeleton(rig, id);
  const QJsonObject edit    = params.value("edit").toObject();
  const QString kind        = edit.value("kind").toString();
  EditOutcome outcome;
  if (kind == "add_vertex") {
    addVertex(context, rig, *skeleton, edit);
  } else if (kind == "move_rest") {
    const int vertex = requireVertex(*skeleton, edit.value("name").toString());
    const TPointD position = toNative(edit.value("position").toObject());
    if (skeleton->vertex(vertex).P() != position) {
      context.markMutationStarted();
      skeleton->moveVertex(vertex, position);
    }
  } else if (kind == "rename_vertex") {
    renameVertex(context, document, rig, *skeleton, edit, outcome);
  } else if (kind == "remove_vertex") {
    removeVertex(context, document, rig, *skeleton, edit);
  } else {
    setLimits(context, *skeleton, edit);
  }
  if (context.mutationStarted()) invalidate(deformationOf(rig));
  return QJsonObject{{"document_id", document.id},
                     {"revision", document.revisionText()},
                     {"operation_id", params.value("operation_id")},
                     {"vertices", verticesJson(rig, id, 0)},
                     {"retargeted_handles", outcome.retargeted},
                     {"moved_channels", outcome.moved}};
}

// ---------------------------------------------------------------------------
// plastic.skeleton.delete and plastic.deformation.detach

std::vector<double> selectingKeys(const SkDP& deformation, int id) {
  std::vector<double> frames;
  const TDoubleParamP ids = deformation->skeletonIdsParam();
  for (int index = 0; index < ids->getKeyframeCount(); ++index)
    if (int(ids->getKeyframe(index).m_value) == id)
      frames.push_back(ids->keyframeIndexToFrame(index));
  return frames;
}

void requireNoHookedChildren(Document& document, const Rig& rig) {
  std::vector<TStageObject*> hooked;
  TStageObjectTree* tree = rig.sheet->getStageObjectTree();
  for (int index = 0; index < tree->getStageObjectCount(); ++index) {
    TStageObject* child = tree->getStageObject(index);
    if (child->getParent() == rig.object->getId() &&
        child->getParentHandle().rfind("H", 0) == 0)
      hooked.push_back(child);
  }
  if (!hooked.empty())
    refuse("has_dependents", "child_handles",
           "Objects hang from the rig's vertex hooks.",
           {{"object_ids", objectIds(document, hooked)}});
}

// Children hanging by name (H0:<name>) from a vertex no other skeleton has
// would hang from nothing once the skeleton is deleted.
void requireNoChildrenOnlyOn(Document& document, const Rig& rig,
                             const PlasticSkeleton& skeleton) {
  const SkDP deformation = deformationOf(rig);
  std::vector<TStageObject*> hanging;
  for (const auto& vertex : skeleton.vertices()) {
    if (nameUsers(deformation, vertex.name()) > 1) continue;
    for (TStageObject* child : hookedChildren(rig, vertex.name(), 0))
      hanging.push_back(child);
  }
  if (!hanging.empty())
    refuse("has_dependents", "child_handles",
           "Objects hang from vertices only this skeleton has.",
           {{"object_ids", objectIds(document, hanging)}});
}

// Releases the skeleton's deformer data before detaching it, then clears an
// empty deformation (plastictool_build.cpp removeSkeleton, crash #1967).
void detachSkeleton(const Rig& rig, int id) {
  const SkDP deformation = deformationOf(rig);
  PlasticDeformerStorage::instance()->releaseSkeletonData(
      deformation.getPointer(), id);
  deformation->detach(id);
  if (deformation->empty())
    rig.object->setPlasticSkeletonDeformation(PlasticSkeletonDeformationP());
}

QJsonValue deleteSkeleton(Context& context, const QJsonObject& params) {
  Document& document = automationDeformerDocument(context, params);
  const Rig rig      = meshRig(document, params, true);
  const int id       = params.value("skeleton_id").toInt();
  requireSkeleton(rig, id);
  const SkDP deformation         = deformationOf(rig);
  const std::vector<double> keys = selectingKeys(deformation, id);
  const bool last                = deformation->skeletonsCount() == 1;
  if (last) requireNoHookedChildren(document, rig);
  requireNoChildrenOnlyOn(document, rig, *deformation->skeleton(id));
  if (!keys.empty() && params.value("keys_policy") == "refuse_if_selected")
    refuse("has_dependents", "selecting_keys",
           "Skeleton-id keys select this skeleton.",
           {{"frames", QJsonArray::fromVariantList([&keys] {
               QVariantList list;
               for (double frame : keys) list.append(int(frame));
               return list;
             }())}});
  context.markMutationStarted();
  for (double frame : keys)
    deformation->skeletonIdsParam()->deleteKeyframe(frame);
  detachSkeleton(rig, id);
  return QJsonObject{{"document_id", document.id},
                     {"revision", document.revisionText()},
                     {"operation_id", params.value("operation_id")},
                     {"removed_keys", int(keys.size())},
                     {"deformation_removed", last}};
}

int animationKeys(const SkDP& deformation) {
  int keys = deformation->skeletonIdsParam()->getKeyframeCount();
  PlasticSkeletonDeformation::vd_iterator it, end;
  deformation->vertexDeformations(it, end);
  for (; it != end; ++it)
    for (const auto& param : (*it).second->m_params)
      keys += param->getKeyframeCount();
  return keys;
}

QJsonValue detachDeformation(Context& context, const QJsonObject& params) {
  Document& document     = automationDeformerDocument(context, params);
  const Rig rig          = meshRig(document, params, true);
  const SkDP deformation = deformationOf(rig);
  if (!deformation)
    refuse("not_found", "no_deformation",
           "The mesh column has no Plastic deformation.");
  requireNoHookedChildren(document, rig);
  const int skeletons = deformation->skeletonsCount();
  const int keys      = animationKeys(deformation);
  std::vector<int> ids;
  PlasticSkeletonDeformation::skelId_iterator id, end;
  deformation->skeletonIds(id, end);
  for (; id != end; ++id) ids.push_back(*id);
  context.markMutationStarted();
  for (int each : ids) detachSkeleton(rig, each);
  PlasticDeformerStorage::instance()->releaseDeformationData(
      deformation.getPointer());
  rig.object->setPlasticSkeletonDeformation(PlasticSkeletonDeformationP());
  return QJsonObject{{"document_id", document.id},
                     {"revision", document.revisionText()},
                     {"operation_id", params.value("operation_id")},
                     {"column_id", params.value("column_id")},
                     {"skeletons_removed", skeletons},
                     {"keys_removed", keys}};
}

// ---------------------------------------------------------------------------
// PA-6 admission of a stage object's deformation.

[[noreturn]] void refuseAdmission(const QString& reason,
                                  const QString& message) {
  throw Error("unsupported_target", message, {{"reason", reason}});
}

void validateSkeleton(const PlasticSkeleton& skeleton) {
  if (skeleton.verticesCount() < 1 || skeleton.verticesCount() > kMaxVertices)
    refuseAdmission("skeleton_size", "A skeleton holds 1 to 256 vertices.");
  std::set<QString> names;
  std::set<int> numbers;
  int index = 0;
  for (auto it = skeleton.vertices().begin(); it != skeleton.vertices().end();
       ++it, ++index) {
    if (int(it.index()) != index)
      refuseAdmission("skeleton_order", "A skeleton's vertices are packed.");
    const bool root = index == 0;
    if (root != (it->parent() < 0) || it->parent() >= index)
      refuseAdmission("skeleton_order",
                      "Vertex 0 is the root and parents precede children.");
    if (it->name().isEmpty() || !names.insert(it->name()).second)
      refuseAdmission("vertex_names",
                      "Skeleton vertex names are unique and not empty.");
    if (!numbers.insert(it->number()).second)
      refuseAdmission("vertex_numbers",
                      "Skeleton vertex numbers are distinct.");
  }
}

void validateSkeletonIds(const SkDP& deformation, const std::set<int>& ids) {
  const TDoubleParamP param = deformation->skeletonIdsParam();
  std::vector<double> values;
  if (param->getKeyframeCount() == 0)
    values.push_back(param->getDefaultValue());
  for (int index = 0; index < param->getKeyframeCount(); ++index)
    values.push_back(param->getKeyframe(index).m_value);
  for (double value : values)
    if (value != std::floor(value) || !ids.count(int(value)))
      refuseAdmission("skeleton_id_value",
                      "Skeleton Id values name attached skeletons.");
}

void validateVertexDeformations(const SkDP& deformation) {
  std::set<int> hooks;
  PlasticSkeletonDeformation::vd_iterator it, end;
  deformation->vertexDeformations(it, end);
  for (; it != end; ++it) {
    const QString& name = *(*it).first;
    if (nameUsers(deformation, name) == 0)
      refuseAdmission("orphan_vertex_deformation",
                      "Vertex animation is kept for a name no skeleton has.");
    if (!hooks.insert(deformation->hookNumber(name)).second)
      refuseAdmission("hook_numbers",
                      "Each vertex name has its own hook number.");
  }
}

}  // namespace

void validateAutomationPlasticObject(TStageObject& object) {
  const SkDP deformation = object.getPlasticSkeletonDeformation();
  if (!deformation) return;
  if (!object.getId().isColumn())
    refuseAdmission("plastic_on_non_mesh_column",
                    "Plastic deformations sit on mesh columns.");
  const int count = deformation->skeletonsCount();
  if (count < 1 || count > kMaxSkeletons)
    refuseAdmission("skeleton_count",
                    "A Plastic deformation holds 1 to 64 skeletons.");
  std::set<int> ids;
  PlasticSkeletonDeformation::skelId_iterator id, end;
  deformation->skeletonIds(id, end);
  for (; id != end; ++id) {
    if (*id < 1)
      refuseAdmission("skeleton_id_value", "Skeleton ids start at 1.");
    ids.insert(*id);
    validateSkeleton(*deformation->skeleton(*id));
  }
  validateSkeletonIds(deformation, ids);
  validateVertexDeformations(deformation);
}

QJsonValue executePlasticSkeleton(Context& context, const QString& method,
                                  const QJsonObject& params) {
  if (method == "plastic.skeleton.create")
    return createSkeleton(context, params);
  if (method == "plastic.skeleton.inspect")
    return inspectSkeleton(context, params);
  if (method == "plastic.skeleton.edit") return editSkeleton(context, params);
  if (method == "plastic.skeleton.delete")
    return deleteSkeleton(context, params);
  if (method == "plastic.deformation.detach")
    return detachDeformation(context, params);
  return executePlasticMesh(context, method, params);
}

}  // namespace GroundzeroAutomation
