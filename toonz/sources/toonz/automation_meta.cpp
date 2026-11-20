#include "automation_meta.h"
#include "automation_drawing_common.h"
#include "automation_drawing_digest.h"
#include "automation_level_lifecycle.h"
#include "automation_meta_model.h"

#include "toonz/txshsimplelevel.h"

#include <map>
#include <set>
#include <vector>

namespace GroundzeroAutomation {
namespace {

using namespace DrawingCommon;

constexpr int MaxTypes      = 32;
constexpr int MaxTypePoints = 16;
constexpr int MaxProperties = 32;
constexpr int MaxOperations = 32;

// ---------------------------------------------------------------- schemas

QJsonObject numberIn(double minimum, double maximum) {
  return {{"type", "number"}, {"minimum", minimum}, {"maximum", maximum}};
}

QJsonObject objectSchema(const QJsonObject& properties,
                         const QJsonArray& required) {
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties", properties},
          {"required", required}};
}

QJsonObject pattern(const QString& expression, int maximum) {
  return {{"type", "string"},
          {"minLength", 1},
          {"maxLength", maximum},
          {"pattern", expression}};
}

QJsonObject coordinate() {
  return numberIn(-Meta::MaxCoordinate, Meta::MaxCoordinate);
}

QJsonObject pointsSchema() {
  return boundedArray(
      objectSchema({{"name", pattern("^[A-Za-z][A-Za-z0-9_]{0,31}$", 32)},
                    {"x", coordinate()},
                    {"y", coordinate()}},
                   {"name", "x", "y"}),
      0, MaxTypePoints);
}

QJsonObject propertiesSchema() {
  const QJsonObject value{
      {"oneOf",
       QJsonArray{typed("boolean"), numberIn(-1000000, 1000000),
                  QJsonObject{{"type", "string"}, {"maxLength", 128}}}}};
  return boundedArray(
      objectSchema({{"name", pattern("^[A-Za-z][A-Za-z0-9_]{0,63}$", 64)},
                    {"value", value}},
                   {"name", "value"}),
      0, MaxProperties);
}

QJsonObject referenceSchema() {
  return objectSchema({{"index", range(0, Meta::MaxObjects - 1)},
                       {"object_digest", pattern("^sha256:[0-9a-f]{64}$", 71)}},
                      {"index", "object_digest"});
}

QJsonObject constant(const QString& value) {
  return {{"type", "string"}, {"enum", QJsonArray{value}}};
}

QJsonObject operationSchema() {
  const QJsonObject add = objectSchema(
      {{"op", constant("add")},
       {"at_index", range(0, Meta::MaxObjects)},
       {"type", pattern("^[A-Za-z][A-Za-z0-9_]{0,63}$", 64)},
       {"enabled", typed("boolean")},
       {"points", pointsSchema()},
       {"properties", propertiesSchema()}},
      {"op", "at_index", "type", "enabled", "points", "properties"});
  const QJsonObject update = objectSchema(
      {{"op", constant("update")},
       {"object", referenceSchema()},
       {"enabled",
        QJsonObject{{"oneOf", QJsonArray{typed("boolean"), typed("null")}}}},
       {"points", pointsSchema()},
       {"properties", propertiesSchema()}},
      {"op", "object", "enabled", "points", "properties"});
  const QJsonObject remove =
      objectSchema({{"op", constant("remove")}, {"object", referenceSchema()}},
                   {"op", "object"});
  const QJsonObject move = objectSchema({{"op", constant("move")},
                                         {"object", referenceSchema()},
                                         {"to_index", range(0, 63)}},
                                        {"op", "object", "to_index"});
  return {{"oneOf", QJsonArray{add, update, remove, move}}};
}

QJsonObject polylinePoint() {
  return objectSchema({{"x", coordinate()}, {"y", coordinate()}}, {"x", "y"});
}

QJsonObject drawingTarget() {
  QJsonObject properties = target();
  properties.insert("expected_revision", typed("string"));
  return properties;
}

// ------------------------------------------------------------ the catalog

QJsonValue listTypes(Context&, const QJsonObject&) {
  const std::vector<Meta::TypeSpec>& specs = Meta::typeSpecs();
  if (int(specs.size()) > MaxTypes)
    throw Error("native_error",
                "The build registers more assistant types than the catalog "
                "lists.",
                {{"types", int(specs.size())}, {"limit", MaxTypes}});
  QJsonArray types;
  for (const Meta::TypeSpec& spec : specs) {
    if (int(spec.points.size()) > MaxTypePoints ||
        int(spec.properties.size()) > MaxProperties)
      throw Error("native_error",
                  "An assistant type has more controls than the catalog lists.",
                  {{"type", spec.type}});
    QJsonArray points;
    for (const Meta::PointSpec& point : spec.points)
      points.append(QJsonObject{{"name", point.name},
                                {"default_x", point.position.x},
                                {"default_y", point.position.y}});
    QJsonArray properties;
    for (const Meta::PropertySpec& property : spec.properties)
      properties.append(
          QJsonObject{{"name", property.name},
                      {"type", property.kind},
                      {"minimum", property.minimum},
                      {"maximum", property.maximum},
                      {"items", QJsonArray::fromStringList(property.items)},
                      {"default", property.defaultValue}});
    types.append(QJsonObject{
        {"type", spec.type},
        {"family", spec.family},
        {"points", points},
        {"properties", properties},
        {"creatable", spec.creatable},
        {"refusal",
         spec.refusal.isEmpty() ? QJsonValue() : QJsonValue(spec.refusal)}});
  }
  return QJsonObject{{"types", types},
                     {"multiplier_limit", MetaMultiplierLimit},
                     {"profile", "assistants-v1"}};
}

// ------------------------------------------------------- drawing access

struct MetaTarget final {
  Document* document     = nullptr;
  TXshSimpleLevel* level = nullptr;
  TFrameId frame;
  TImageP image;
};

MetaTarget metaTarget(Context& context, const QJsonObject& params) {
  MetaTarget result;
  result.document = &context.document(requiredString(params, "document_id"));
  result.level    = simpleLevel(*result.document, params);
  if (!Meta::isMetaLevel(result.level))
    throw Error("unsupported_type",
                "The assistants tools take a META level (format meta).",
                {{"level_id", params.value("level_id")}});
  result.frame = frameId(params);
  if (!result.level->isFid(result.frame))
    throw Error("missing_drawing", "The META drawing does not exist.",
                {{"drawing_id", frameJson(result.frame)}});
  result.image = imageFor(result.level, result.frame);
  return result;
}

void requireReadRevision(const Document& document, const QJsonObject& params) {
  if (requiredString(params, "expected_revision") != document.revisionText())
    throw Error(
        "stale_revision",
        "The document changed; inspect it again before reading.",
        {{"document_id", document.id}, {"revision", document.revisionText()}});
}

QJsonArray objectViews(const std::vector<TMetaObjectP>& objects) {
  QJsonArray views;
  for (size_t index = 0; index < objects.size(); ++index)
    views.append(Meta::objectView(*objects[index], int(index)));
  return views;
}

int exposures(Document& document, TXshSimpleLevel* level,
              const TFrameId& frame) {
  const std::set<TFrameId> one{frame};
  return int(scanLevelUsage(document, level, &one).cells);
}

QJsonValue inspectObjects(Context& context, const QJsonObject& params) {
  const MetaTarget meta = metaTarget(context, params);
  requireReadRevision(*meta.document, params);
  const auto objects = Meta::objectsOf(meta.image);
  return QJsonObject{
      {"objects", objectViews(objects)},
      {"object_count", int(objects.size())},
      {"chain_multiplier", Meta::chainMultiplier(objects, false)},
      {"content_digest", drawingContentDigest(meta.image)},
      {"coordinate_space", "drawing_native"},
      {"sharing", "all_exposures"},
      {"exposures", exposures(*meta.document, meta.level, meta.frame)}};
}

// ------------------------------------------------------------- preview

constexpr int MaxPreviewPoints = 65536;
constexpr int MaxGuides        = 4096;

std::vector<TPointD> pointList(const QJsonArray& values) {
  std::vector<TPointD> points;
  for (const QJsonValue& value : values)
    points.push_back(TPointD(value.toObject().value("x").toDouble(),
                             value.toObject().value("y").toDouble()));
  return points;
}

QJsonObject pointJson(const TPointD& point) {
  return {{"x", point.x}, {"y", point.y}};
}

QJsonValue previewObjects(Context& context, const QJsonObject& params) {
  const MetaTarget meta = metaTarget(context, params);
  requireReadRevision(*meta.document, params);
  const auto objects = Meta::objectsOf(meta.image);
  QJsonArray copies;
  int total = 0;
  for (const Meta::Copy& copy :
       Meta::replicate(objects, pointList(params.value("polyline").toArray()),
                       MaxPreviewPoints)) {
    QJsonArray path, points;
    for (int index : copy.path) path.append(index);
    for (const TPointD& point : copy.points) points.append(pointJson(point));
    total += int(copy.points.size());
    copies.append(QJsonObject{{"replicator_path", path}, {"points", points}});
  }
  QJsonArray guides;
  for (const Meta::Guide& guide :
       Meta::guides(objects, pointList(params.value("guide_samples").toArray()),
                    MaxGuides))
    guides.append(QJsonObject{{"sample", guide.sample},
                              {"object_index", guide.object},
                              {"nearest", pointJson(guide.nearest)},
                              {"magnetism", guide.magnetism}});
  return QJsonObject{{"copies", copies},
                     {"points_total", total},
                     {"guides", guides},
                     {"content_digest", drawingContentDigest(meta.image)}};
}

// --------------------------------------------------------------- edits

// One object of the batch: the pre-batch index it came from (-1 when added),
// and whether an operation removed it.
struct Slot final {
  TMetaObjectP object;
  int origin   = -1;
  bool removed = false;
};

[[noreturn]] void refuseOperation(int operation, const QString& reason,
                                  const QString& message) {
  throw Error("invalid_params", message,
              {{"operation", operation}, {"reason", reason}});
}

// The entries of the pre-batch objects each reference names, checked against
// the state before the batch (DRW-03 F5): a reference whose digest is not
// the object's at that index is stale.
std::vector<int> resolveReferences(const QJsonArray& operations,
                                   const std::vector<TMetaObjectP>& before) {
  std::vector<int> resolved;
  for (int index = 0; index < operations.size(); ++index) {
    const QJsonObject operation = operations[index].toObject();
    if (!operation.contains("object")) {
      resolved.push_back(-1);
      continue;
    }
    const QJsonObject reference = operation.value("object").toObject();
    const int at                = reference.value("index").toInt();
    const QString digest =
        at < int(before.size()) ? Meta::objectDigest(*before[at]) : QString();
    if (digest != reference.value("object_digest").toString())
      throw Error(
          "stale_target",
          "The object at that index changed or no longer exists; "
          "inspect the drawing again.",
          {{"operation", index},
           {"index", at},
           {"reason", digest.isEmpty() ? "no_object" : "object_changed"},
           {"object_digest",
            digest.isEmpty() ? QJsonValue() : QJsonValue(digest)}});
    resolved.push_back(at);
  }
  return resolved;
}

int livePosition(const std::vector<Slot>& entries, int origin) {
  for (size_t position = 0; position < entries.size(); ++position)
    if (entries[position].origin == origin && !entries[position].removed)
      return int(position);
  return -1;
}

// Positions of add and move count only the objects still in the batch.
int slotFor(const std::vector<Slot>& entries, int livePosition) {
  int live = 0;
  for (size_t position = 0; position < entries.size(); ++position) {
    if (entries[position].removed) continue;
    if (live == livePosition) return int(position);
    ++live;
  }
  return int(entries.size());
}

int liveCount(const std::vector<Slot>& entries) {
  int count = 0;
  for (const Slot& slot : entries) count += slot.removed ? 0 : 1;
  return count;
}

void applyOperation(std::vector<Slot>& entries, const QJsonObject& operation,
                    int index, int origin) {
  const QString op = operation.value("op").toString();
  if (op == "add") {
    const int at = operation.value("at_index").toInt();
    if (at > liveCount(entries))
      refuseOperation(index, "out_of_range",
                      "at_index is past the end of the object list.");
    entries.insert(entries.begin() + slotFor(entries, at),
                   Slot{Meta::buildObject(operation), -1, false});
    return;
  }
  const int position = livePosition(entries, origin);
  if (position < 0)
    refuseOperation(index, "already_removed",
                    "An earlier operation of the batch removed this object.");
  if (op == "update") {
    entries[position].object =
        Meta::updatedObject(*entries[position].object, operation);
  } else if (op == "remove") {
    entries[position].removed = true;
  } else {
    const int to = operation.value("to_index").toInt();
    if (to >= liveCount(entries))
      refuseOperation(index, "out_of_range",
                      "to_index is past the end of the object list.");
    Slot moved = entries[position];
    entries.erase(entries.begin() + position);
    entries.insert(entries.begin() + slotFor(entries, to), moved);
  }
}

std::vector<TMetaObjectP> editedObjects(
    const QJsonArray& operations, const std::vector<TMetaObjectP>& before) {
  const std::vector<int> origins = resolveReferences(operations, before);
  std::vector<Slot> entries;
  for (size_t index = 0; index < before.size(); ++index)
    entries.push_back(Slot{before[index], int(index), false});
  for (int index = 0; index < operations.size(); ++index)
    applyOperation(entries, operations[index].toObject(), index,
                   origins[size_t(index)]);
  std::vector<TMetaObjectP> after;
  for (const Slot& slot : entries)
    if (!slot.removed) after.push_back(slot.object);
  return after;
}

void requireBounds(const std::vector<TMetaObjectP>& objects) {
  if (int(objects.size()) > Meta::MaxObjects)
    throw Error(
        "resource_limit", "A META drawing holds at most 64 objects.",
        {{"limit", Meta::MaxObjects}, {"objects", int(objects.size())}});
  const int bytes = Meta::serializedBytes(objects);
  if (bytes > Meta::MaxDrawingBytes)
    throw Error("resource_limit",
                "The META drawing would exceed 64 KiB in its file.",
                {{"limit", Meta::MaxDrawingBytes}, {"bytes", bytes}});
  Meta::chainMultiplier(objects, true);
}

QJsonValue editObjects(Context& context, const QJsonObject& params) {
  const MetaTarget meta = metaTarget(context, params);
  sharing(params);
  const QJsonArray operations = params.value("operations").toArray();
  if (operations.isEmpty() || operations.size() > MaxOperations)
    invalid("operations holds 1 to 32 operations.");
  const auto before = Meta::objectsOf(meta.image);
  const auto after  = editedObjects(operations, before);
  requireBounds(after);
  const QString digest = drawingContentDigest(meta.image);
  const TImageP edited = Meta::drawingOf(after);
  const bool changed =
      drawingContentDigest(
          canonicalDrawing(context, edited, nullptr, meta.frame).image) !=
      digest;
  if (changed) Meta::publishDrawing(context, meta.level, meta.frame, edited);
  const TImageP current = imageFor(meta.level, meta.frame);
  const auto objects    = Meta::objectsOf(current);
  return QJsonObject{
      {"changed", changed},
      {"objects", objectViews(objects)},
      {"chain_multiplier", Meta::chainMultiplier(objects, false)},
      {"content_digest", drawingContentDigest(current)}};
}

}  // namespace

QJsonArray assistantsOperations() {
  QJsonObject edit = drawingTarget();
  edit.remove("expected_revision");
  edit.insert("sharing", constant("all_exposures"));
  edit.insert("coordinate_space", constant("drawing_native"));
  edit.insert("operations", boundedArray(operationSchema(), 1, MaxOperations));
  QJsonObject preview = drawingTarget();
  preview.insert("coordinate_space", constant("drawing_native"));
  preview.insert("polyline", boundedArray(polylinePoint(), 1, 4096));
  preview.insert("guide_samples", boundedArray(polylinePoint(), 0, 64));
  return {
      operation("assistants.types",
                "List the assistant and replicator types. Each comes with its "
                "named points and typed properties, default positions, "
                "ranges and defaults, and whether the worker can create it "
                "(profile assistants-v1); reads no document.",
                {}, {}),
      operation("assistants.inspect",
                "Read the objects of one META drawing. Each has its "
                "index and object_digest (a reference valid while the object "
                "is unchanged), type, family, enabled, points in drawing "
                "space, properties, multiplier, whether the worker can edit "
                "it, and fields kept but not understood; with the copies the "
                "replication chain emits and the drawing's content_digest.",
                drawingTarget(),
                {"document_id", "expected_revision", "level_id", "drawing_id"}),
      operation(
          "assistants.edit",
          "Edit the objects of one META drawing, all or nothing. It applies "
          "up to 32 add, update, remove and move operations. Objects are named "
          "{index, object_digest} as assistants.inspect returned them before "
          "the batch; a changed object is stale_target. add inserts a "
          "creatable type at at_index of the list as it stands; move puts an "
          "object at to_index. Values outside a property's range, coincident "
          "defining points and replication past 256 copies are refused. "
          "Objects the worker does not understand are kept and can only be "
          "moved or removed.",
          edit,
          {"document_id", "level_id", "drawing_id", "sharing",
           "coordinate_space", "operations"},
          true),
      operation(
          "assistants.preview",
          "Preview a META drawing's copies and guidelines. It applies the "
          "replicators to a polyline and the guidelines to sample points "
          "and uses each object's own geometry in drawing space. Copies come "
          "in the editor's order, "
          "each with the replicators that made it; a replicator past 256 "
          "copies is skipped as the editor skips it, and disabled or "
          "uneditable objects take no part. Returns points, not strokes.",
          preview,
          {"document_id", "expected_revision", "level_id", "drawing_id",
           "coordinate_space", "polyline", "guide_samples"})};
}

QJsonValue executeAssistants(Context& context, const QString& method,
                             const QJsonObject& params) {
  using Handler = QJsonValue (*)(Context&, const QJsonObject&);
  static const std::map<QString, Handler> handlers{
      {"assistants.types", listTypes},
      {"assistants.inspect", inspectObjects},
      {"assistants.edit", editObjects},
      {"assistants.preview", previewObjects}};
  const auto found = handlers.find(method);
  if (found == handlers.end())
    throw Error("method_not_found", "Unknown assistants operation: " + method);
  return found->second(context, params);
}

}  // namespace GroundzeroAutomation
