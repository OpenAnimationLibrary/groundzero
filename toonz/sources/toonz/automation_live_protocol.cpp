#include "automation_live_protocol.h"

#include "automation_build_identity.h"
#include "automation_live_limits.h"
#include "automation_schema_check.h"

#include <QJsonDocument>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSet>

#include <cmath>
#include <limits>

namespace GroundzeroAutomation {
namespace Live {
namespace {

const QString liveAdvice = " Inspect the live capabilities and retry.";

DomainCatalog domainCatalog     = nullptr;
DomainCatalog domainFileCatalog = nullptr;

const QJsonArray& domainOperations() {
  static const QJsonArray none;
  return domainCatalog ? domainCatalog() : none;
}

// The domain tools listed only when a folder is granted (R-F1).
const QJsonArray& domainFileOperations() {
  static const QJsonArray none;
  return domainFileCatalog ? domainFileCatalog() : none;
}

bool named(const QJsonArray& tools, const QString& method) {
  for (const QJsonValue& item : tools)
    if (item.toObject().value("name") == method) return true;
  return false;
}

bool isDomainWrite(const QString& method) {
  for (const QJsonArray& tools : {domainOperations(), domainFileOperations()})
    for (const QJsonValue& item : tools) {
      const QJsonObject entry = item.toObject();
      if (entry.value("name") == method)
        return !entry.value("annotations")
                    .toObject()
                    .value("readOnlyHint")
                    .toBool(true);
    }
  return false;
}

void invalid(const QString& message) {
  throw Error("invalid_params", message + liveAdvice);
}

bool endsLiteral(char value) {
  return value == ',' || value == '}' || value == ']' || value <= ' ';
}

struct ShapeRules final {
  int maximumDepth;
  bool finiteNumbers;
  QString advice;
};

class JsonShape final {
public:
  JsonShape(const QByteArray& bytes, const ShapeRules& rules)
      : m_bytes(bytes), m_rules(rules) {}
  void validate() { value(1); }

private:
  [[noreturn]] void fail(const QString& message) const {
    throw Error("invalid_params", message + m_rules.advice);
  }

  void space() {
    while (m_offset < m_bytes.size() && m_bytes.at(m_offset) <= ' ') ++m_offset;
  }

  QByteArray stringToken() {
    const int begin = m_offset++;
    while (m_offset < m_bytes.size()) {
      const char next = m_bytes.at(m_offset++);
      if (next == '\\') {
        ++m_offset;
      } else if (next == '"') {
        return m_bytes.mid(begin, m_offset - begin);
      }
    }
    fail("An unterminated JSON string was received.");
  }

  QString key() {
    return QJsonDocument::fromJson("[" + stringToken() + "]")
        .array()
        .at(0)
        .toString();
  }

  void object(int depth) {
    ++m_offset;
    space();
    QSet<QString> keys;
    while (m_bytes.at(m_offset) != '}') {
      const QString name = key();
      if (keys.contains(name))
        fail("Duplicate JSON object keys are not allowed.");
      keys.insert(name);
      space();
      ++m_offset;
      value(depth + 1);
      space();
      if (m_bytes.at(m_offset) != ',') break;
      ++m_offset;
      space();
    }
    ++m_offset;
  }

  void array(int depth) {
    ++m_offset;
    space();
    while (m_bytes.at(m_offset) != ']') {
      value(depth + 1);
      space();
      if (m_bytes.at(m_offset) != ',') break;
      ++m_offset;
    }
    ++m_offset;
  }

  void literal() {
    const int begin = m_offset;
    while (m_offset < m_bytes.size()) {
      const char next = m_bytes.at(m_offset);
      if (endsLiteral(next)) break;
      ++m_offset;
    }
    const QByteArray token = m_bytes.mid(begin, m_offset - begin);
    if (!m_rules.finiteNumbers) return;
    if (token == "true" || token == "false" || token == "null") return;
    bool valid          = false;
    const double number = token.toDouble(&valid);
    if (!valid || !std::isfinite(number)) fail("JSON numbers must be finite.");
  }

  void value(int depth) {
    if (depth > m_rules.maximumDepth)
      fail("JSON nesting exceeds the live protocol limit.");
    space();
    switch (m_bytes.at(m_offset)) {
    case '{':
      object(depth);
      break;
    case '[':
      array(depth);
      break;
    case '"':
      stringToken();
      break;
    default:
      literal();
      break;
    }
  }

  const QByteArray& m_bytes;
  const ShapeRules m_rules;
  int m_offset = 0;
};

QJsonObject stringSchema(int maximum = 128) {
  return {{"type", "string"}, {"minLength", 1}, {"maxLength", maximum}};
}

QJsonObject patterned(const QString& pattern) {
  QJsonObject schema = stringSchema();
  schema.insert("pattern", pattern);
  return schema;
}

QJsonObject choices(const QJsonArray& values) {
  QJsonObject schema = stringSchema();
  schema.insert("enum", values);
  return schema;
}

QJsonObject numberSchema(double minimum, double maximum, bool integer = false) {
  return {{"type", integer ? "integer" : "number"},
          {"minimum", minimum},
          {"maximum", maximum}};
}

QJsonObject descriptor(const QString& name, const QString& description,
                       const QJsonObject& properties,
                       const QJsonArray& required, bool write = false) {
  return {{"name", name},
          {"description", description},
          {"inputSchema", QJsonObject{{"type", "object"},
                                      {"properties", properties},
                                      {"required", required},
                                      {"additionalProperties", false}}},
          {"annotations", QJsonObject{{"readOnlyHint", !write},
                                      {"destructiveHint", false},
                                      {"idempotentHint", true},
                                      {"openWorldHint", false}}}};
}

QJsonObject commonWrite() {
  const QString uuid =
      "^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$";
  return {{"instance_id", patterned(uuid)},
          {"scene_epoch", patterned("^[0-9]+$")},
          {"operation_id", patterned(uuid)},
          {"expected_fingerprint", patterned("^[0-9a-f]{64}$")}};
}

void checkString(const QString& value, const QJsonObject& schema) {
  if (value.isEmpty() || value.size() > schema.value("maxLength").toInt())
    invalid("A string exceeds its live schema bounds.");
  if (schema.contains("pattern") &&
      !QRegularExpression(QRegularExpression::anchoredPattern(
                              schema.value("pattern").toString()))
           .match(value)
           .hasMatch())
    invalid("A live identity or fingerprint has an invalid encoding.");
}

// A live FX write (W4 live FX contract): the detached fx.* tool's input
// without document_id and expected_revision, plus the live write fields
// (R-T2).
QJsonObject fxWrite(const QString& name, const QString& description,
                    QJsonObject properties, QJsonArray required,
                    bool destructive = false) {
  const QJsonObject common = commonWrite();
  for (auto it = common.constBegin(); it != common.constEnd(); ++it) {
    properties.insert(it.key(), it.value());
    required.append(it.key());
  }
  QJsonObject result =
      descriptor(name, description, properties, required, true);
  QJsonObject hints        = result.value("annotations").toObject();
  hints["destructiveHint"] = destructive;
  result["annotations"]    = hints;
  return result;
}

QJsonObject fxValue() {
  return {{"description",
           "A JSON value matching the parameter's descriptor (number, "
           "integer, boolean, or an array of numbers for a composite), "
           "checked as fx.parameter.set checks it."}};
}

QJsonArray fxDescriptors() {
  const QString uuid =
      "^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$";
  const QJsonObject fx{{"fx_id", patterned(uuid)}};
  QJsonObject parameter      = fx;
  parameter["parameter"]     = stringSchema();
  parameter["value"]         = fxValue();
  QJsonObject key            = parameter;
  key["frame"]               = numberSchema(0, 999999, true);
  QJsonObject port           = fx;
  port["port"]               = stringSchema();
  QJsonObject connection     = port;
  connection["source_fx_id"] = patterned(uuid);
  QJsonObject terminal       = fx;
  terminal["enabled"]        = QJsonObject{{"type", "boolean"}};
  QJsonObject creation{{"type", QJsonObject{{"type", "string"},
                                            {"minLength", 1},
                                            {"maxLength", 64},
                                            {"pattern", "^[A-Za-z0-9_]+$"}}},
                       {"name", stringSchema(256)},
                       {"frame_count", numberSchema(1, 10000, true)}};
  return {
      fxWrite("live.fx.parameter.set",
              "Set an unanimated parameter of an admitted effect in the open "
              "editor as one undo step; same checks and result as "
              "fx.parameter.set.",
              parameter, {"fx_id", "parameter", "value"}),
      fxWrite("live.fx.parameter.set_key",
              "Set one linear key with step 1 on every channel of an "
              "animatable parameter at frame, as one undo step; same rules as "
              "fx.parameter.set_key, whatever the editor's key preferences.",
              key, {"fx_id", "parameter", "value", "frame"}),
      fxWrite("live.fx.connect",
              "Connect a named input port to a source effect in the open "
              "editor as one undo step; never changes a terminal link.",
              connection, {"fx_id", "port", "source_fx_id"}),
      fxWrite("live.fx.disconnect",
              "Disconnect an effect's named input port in the open editor as "
              "one undo step.",
              port, {"fx_id", "port"}),
      fxWrite("live.fx.terminal.set",
              "Connect or disconnect an effect from the Xsheet composite in "
              "the open editor as one undo step.",
              terminal, {"fx_id", "enabled"}),
      fxWrite("live.fx.create",
              "Create a disconnected admitted effect or generator column in "
              "the open editor as one undo step; output nodes are not created "
              "live.",
              creation, {"type"}),
      fxWrite("live.fx.delete",
              "Delete an effect and its edges in the open editor as one undo "
              "step; consumers are left disconnected, never bridged.",
              fx, {"fx_id"}, true),
      fxWrite("live.fx.output.select",
              "Make an output node the scene's current output in the open "
              "editor as one undo step.",
              fx, {"fx_id"}),
      fxWrite("live.fx.link.remove",
              "Give an effect its own copy of its linked parameters in the "
              "open editor as one undo step; values and keys stay equal.",
              fx, {"fx_id"})};
}

QJsonObject historyOperation(const QString& name, const QString& rule) {
  const QJsonObject common = commonWrite();
  return descriptor(name, rule,
                    {{"instance_id", common.value("instance_id")},
                     {"scene_epoch", common.value("scene_epoch")},
                     {"operation_id", common.value("operation_id")},
                     {"entry_id", common.value("operation_id")},
                     {"history_token", common.value("expected_fingerprint")}},
                    {"instance_id", "scene_epoch", "operation_id", "entry_id",
                     "history_token"},
                    true);
}

QJsonObject arrayOf(const QJsonObject& items, int maximum) {
  return {{"type", "array"}, {"items", items}, {"maxItems", maximum}};
}

QJsonObject objectOf(const QJsonObject& properties,
                     const QJsonArray& required) {
  return {{"type", "object"},
          {"properties", properties},
          {"required", required},
          {"additionalProperties", false}};
}

QJsonObject selectionSchema() {
  const QJsonObject row = numberSchema(0, 999999, true);
  return objectOf(
      {{"kind", choices({"none", "cells", "columns", "stage_objects", "fx",
                         "keyframes"})},
       {"column_ids", arrayOf(stringSchema(), 64)},
       {"object_ids", arrayOf(stringSchema(), 128)},
       {"fx_ids", arrayOf(stringSchema(), 64)},
       {"rows", objectOf({{"first", row}, {"last", row}}, {"first", "last"})}},
      {"kind"});
}

// The Reference panel's view: zoom (0.01 to 64), pan in panel pixels from the
// centre, quarter-turn rotation, flips, or fit to refit the image.
QJsonObject referencePanelSchema() {
  const QJsonObject flag{{"type", "boolean"}};
  const QJsonObject offset = numberSchema(-1000000, 1000000);
  return objectOf(
      {{"zoom", numberSchema(0.01, 64)},
       {"pan", objectOf({{"x", offset}, {"y", offset}}, {"x", "y"})},
       {"rotation_degrees",
        QJsonObject{{"type", "integer"},
                    {"enum", QJsonArray{0, 90, 180, 270}}}},
       {"flip_horizontal", flag},
       {"flip_vertical", flag},
       {"fit", QJsonObject{{"type", "boolean"}, {"enum", QJsonArray{true}}}}},
      {});
}

QJsonObject sessionSetOperation() {
  const QJsonObject common = commonWrite();
  return descriptor(
      "live.session.set",
      "Set the person's frame, selection (none, cells or columns), onion "
      "skin, open panels, viewer fit or the open Reference panel's view "
      "(zoom, pan, rotation, flips, fit) if nothing changed since "
      "expected_session_token; give at least one. Never changes the "
      "document. Edit mode only.",
      {{"instance_id", common.value("instance_id")},
       {"scene_epoch", common.value("scene_epoch")},
       {"operation_id", common.value("operation_id")},
       {"expected_session_token", common.value("expected_fingerprint")},
       {"frame", numberSchema(0, 999999, true)},
       {"selection", selectionSchema()},
       {"onion_skin",
        objectOf({{"enabled", QJsonObject{{"type", "boolean"}}}}, {"enabled"})},
       {"panels", objectOf({{"open", arrayOf(stringSchema(64), 8)},
                            {"raise", stringSchema(64)}},
                           {})},
       {"viewer_fit", QJsonObject{{"type", "boolean"}}},
       {"reference_panel", referencePanelSchema()}},
      {"instance_id", "scene_epoch", "operation_id", "expected_session_token"},
      true);
}

}  // namespace

QJsonObject parseMessage(const QByteArray& bytes, int maximumBytes) {
  if (bytes.isEmpty() || bytes.size() > maximumBytes)
    invalid("The live frame length is outside its fixed bound.");
  if (QString::fromUtf8(bytes).toUtf8() != bytes)
    invalid("Live frames require valid UTF-8.");
  QJsonParseError error;
  const QJsonDocument document = QJsonDocument::fromJson(bytes, &error);
  if (error.error != QJsonParseError::NoError || !document.isObject())
    invalid("A live frame must contain exactly one valid JSON object.");
  // The hello carries every tool's input schema; the deepest (the cell
  // tools' drawing runs) nests 17 levels inside it.
  JsonShape(bytes, {24, true, liveAdvice}).validate();
  return document.object();
}

void rejectDuplicateKeys(const QByteArray& bytes) {
  const QString advice = " Remove the repeated key and resend the request.";
  JsonShape(bytes, {std::numeric_limits<int>::max(), false, advice}).validate();
}

QByteArray frameMessage(const QJsonObject& value, int maximumBytes) {
  const QByteArray json = QJsonDocument(value).toJson(QJsonDocument::Compact);
  if (json.size() > maximumBytes)
    throw Error("resource_limit",
                "The live response exceeds its fixed bound. Narrow the scene.");
  const quint32 size = static_cast<quint32>(json.size());
  QByteArray frame(4, '\0');
  for (int index = 0; index < 4; ++index)
    frame[index] = static_cast<char>((size >> (24 - index * 8)) & 0xffU);
  frame.append(json);
  return frame;
}

QJsonObject limits() {
  return {{"authenticated_clients", 2},
          {"unauthenticated_sockets", 2},
          {"request_bytes", maximumRequestBytes},
          {"response_bytes", maximumResponseBytes},
          {"pending_gui_requests", 8},
          {"pending_per_client", 4},
          {"admission_deadline_ms", 2000},
          {"inspection_soft_deadline_ms", InspectionDeadlineMs},
          {"fingerprint_deadline_ms", FingerprintDeadlineMs},
          {"stage_objects", MaxStageObjects},
          {"fx_nodes", MaxFxNodes},
          {"output_fx_nodes", MaxOutputFx},
          {"level_metadata_records", MaxLevels},
          {"root_columns", MaxRootColumns},
          {"exposure_entries", MaxExposureRuns},
          {"fx_parameter_records", MaxFxParameters},
          {"curve_keys", MaxCurveKeys},
          {"handles_per_membership", MaxHandles},
          {"receipts", 2048},
          {"receipt_bytes", maximumReceiptBytes},
          {"receipt_storage_bytes", 8 * 1024 * 1024}};
}

QJsonArray baseOperations();

QJsonObject documentSaveOperation() {
  const QJsonObject common = commonWrite();
  return descriptor(
      "live.document.save",
      "Save the live scene inside a granted folder: scene_only writes the "
      "scene file in place, save_all also its changed levels and palettes, "
      "save_as (with root and path, only then) writes a new scene file that "
      "never replaces one and becomes the editor's document, its assets "
      "referenced where they are. Asks the person nothing and adds no undo "
      "step. Edit mode only.",
      {{"instance_id", common.value("instance_id")},
       {"scene_epoch", common.value("scene_epoch")},
       {"operation_id", common.value("operation_id")},
       {"expected_fingerprint", common.value("expected_fingerprint")},
       {"mode", choices({"scene_only", "save_all", "save_as"})},
       {"root", stringSchema(64)},
       {"path", stringSchema(1024)}},
      {"instance_id", "scene_epoch", "operation_id", "expected_fingerprint",
       "mode"},
      true);
}

QJsonObject documentOpenOperation() {
  const QJsonObject common = commonWrite();
  return descriptor(
      "live.document.open",
      "Open a scene inside a granted folder (source path: root, path and "
      "expected_sha256 required) or revert the current scene (source revert: "
      "no root, path or digest; unsaved_policy cancel_if_dirty). Never "
      "discards the person's unsaved work: cancel_if_dirty cancels, "
      "save_scene and save_all save it first, ask_person asks them in the "
      "Live Automation panel and replies pending (outcome awaiting_person; "
      "live.receipt gives the result later; live writes are gui_busy "
      "meanwhile; the question expires after 10 minutes). Every file the scene "
      "uses must "
      "exist inside a granted folder, else handoff_unqualified and nothing "
      "changes. project_policy refuse (default) cancels a scene of another "
      "project (reason other_project, with the project's name as project); "
      "switch makes its project current. Resets history and starts "
      "a new scene epoch: inspect again. Edit mode only.",
      {{"instance_id", common.value("instance_id")},
       {"scene_epoch", common.value("scene_epoch")},
       {"operation_id", common.value("operation_id")},
       {"expected_fingerprint", common.value("expected_fingerprint")},
       {"source", choices({"path", "revert"})},
       {"root", stringSchema(64)},
       {"path", stringSchema(1024)},
       {"expected_sha256", patterned("^[0-9a-f]{64}$")},
       {"unsaved_policy",
        choices({"save_scene", "save_all", "cancel_if_dirty", "ask_person"})},
       {"project_policy", choices({"refuse", "switch"})}},
      {"instance_id", "scene_epoch", "operation_id", "expected_fingerprint",
       "source", "unsaved_policy"},
      true);
}

void setDomainCatalog(DomainCatalog catalog, DomainCatalog fileCatalog) {
  domainCatalog     = catalog;
  domainFileCatalog = fileCatalog;
}

QJsonObject liveWriteProperties() { return commonWrite(); }

QJsonArray fxOperations() { return fxDescriptors(); }

QStringList coreToolNames(bool fileTools) {
  QStringList names{"live.capabilities", "live.history.redo",
                    "live.history.undo", "live.inspect",
                    "live.receipt",      "live.session.get",
                    "live.session.set",  "live.status"};
  if (fileTools)
    names << "live.document.hash" << "live.document.open"
          << "live.document.save";
  return names;
}

QStringList domainToolNames(bool fileTools) {
  QStringList names;
  for (const QJsonValue& item : domainOperations())
    names.append(item.toObject().value("name").toString());
  if (fileTools)
    for (const QJsonValue& item : domainFileOperations())
      names.append(item.toObject().value("name").toString());
  return names;
}

QJsonObject documentHashOperation() {
  return descriptor(
      "live.document.hash",
      "Compute the SHA-256 of up to 16 files inside granted folders (each a "
      "root label and a relative path), off the editor's thread within one "
      "second. Each file reports size, modified time, content_sha256 and "
      "hash_state (computed, cached, too_large over 64 MiB, deadline, "
      "unreadable, denied, invalid). live.inspect then reports these digests "
      "while the files keep that size and time. Changes nothing.",
      {{"files", arrayOf(objectOf({{"root", stringSchema(64)},
                                   {"path", stringSchema(1024)}},
                                  {"root", "path"}),
                         16)}},
      {"files"});
}

// live.level.settings.set (contract w4-live-fx, LI1): level.settings.set's
// input without document_id, plus the common live write fields.
QJsonObject levelSettingsOperation() {
  const QJsonObject common = commonWrite();
  const QJsonObject flag{{"type", "boolean"}};
  return descriptor(
      "live.level.settings.set",
      "Change a level's interpretation settings in the open editor as one "
      "undo step, with level.settings.set's fields and rules: premultiply "
      "and white_transparent cannot both be on, and turning one on while the "
      "other is on needs coupling clear_other; subsampling and gamma are "
      "refused on a level with unsaved drawings. Edit mode only.",
      {{"level_id", common.value("instance_id")},
       {"settings",
        objectOf({{"dpi", numberSchema(1, 2400)},
                  {"premultiply", flag},
                  {"white_transparent", flag},
                  {"antialias_softness", numberSchema(0, 100, true)},
                  {"subsampling", numberSchema(1, 100, true)},
                  {"color_space_gamma", numberSchema(0.1, 10)}},
                 {})},
       {"coupling", choices({"none", "clear_other"})},
       {"instance_id", common.value("instance_id")},
       {"scene_epoch", common.value("scene_epoch")},
       {"operation_id", common.value("operation_id")},
       {"expected_fingerprint", common.value("expected_fingerprint")}},
      {"level_id", "settings", "instance_id", "scene_epoch", "operation_id",
       "expected_fingerprint"},
      true);
}

// live.intake.import (contract w4-live-fx, LI2, amendment-w4-live-intake-1):
// intake.import's input narrowed to what the editor's own Load does with
// the same pixels, with the granted folder named by its label (R-F1).
QJsonObject intakeImportOperation() {
  const QJsonObject common = commonWrite();
  QJsonObject names{{"type", "array"},
                    {"items", stringSchema(255)},
                    {"minItems", 1},
                    {"maxItems", 1}};
  return descriptor(
      "live.intake.import",
      "Import a contiguous 8-bit PNG sequence (1 to 32 frames) or one PNG "
      "file from a granted folder into the open scene as one undo step, "
      "through the editor's own Load with every question answered. Give "
      "file_names or sequence_prefix with sequence_extension; storage copy "
      "publishes hashed copies into the scene's import folder (which must be "
      "granted too), link keeps the sequence where it is; start_frame is "
      "required with exposure new_column. A level of that name or file is "
      "name_conflict. Exposure reference_column and source_kind "
      "pureref_snapshot are invalid_params (reference_column_not_live, "
      "pureref_snapshot_not_live); intake.import makes them. Edit mode only.",
      {{"root", stringSchema(64)},
       {"source_directory", stringSchema(4096)},
       {"file_names", names},
       {"sequence_prefix", stringSchema(128)},
       {"sequence_extension", patterned("^[Pp][Nn][Gg]$")},
       {"name", stringSchema(128)},
       {"storage", choices({"copy", "link"})},
       {"on_existing", choices({"refuse"})},
       {"dpi_policy", choices({"source", "value"})},
       {"dpi", numberSchema(1, 2400)},
       {"on_gap", choices({"refuse"})},
       {"exposure", choices({"none", "new_column", "reference_column"})},
       {"source_kind", choices({"files", "pureref_snapshot"})},
       {"start_frame", numberSchema(0, 999999, true)},
       {"instance_id", common.value("instance_id")},
       {"scene_epoch", common.value("scene_epoch")},
       {"operation_id", common.value("operation_id")},
       {"expected_fingerprint", common.value("expected_fingerprint")}},
      {"root", "source_directory", "name", "storage", "on_existing",
       "dpi_policy", "exposure", "instance_id", "scene_epoch", "operation_id",
       "expected_fingerprint"},
      true);
}

// live.recovery.status and live.recovery.retry (contract w7-recovery-export,
// RX-L): the editor's recovery-copy status, and a retry while the mode is on.
QJsonObject recoveryStatusOperation() {
  return descriptor(
      "live.recovery.status",
      "Read the editor's recovery-copy status for its current scene: state "
      "(disabled, pending, saving, complete, partial, failed), the attempt and "
      "save times, the recovery folder when a granted folder holds it, the "
      "levels it could not copy, and whether recovery mode is on. Writes "
      "nothing.",
      {{"scene_epoch", patterned("^[0-9]+$")}}, {"scene_epoch"});
}

QJsonObject recoveryRetryOperation() {
  const QJsonObject common = commonWrite();
  return descriptor(
      "live.recovery.retry",
      "Make the editor write its recovery copy again now, only while the "
      "person's recovery mode is on (else unsupported_target with reason "
      "recovery_mode_disabled; the preference is never turned on). Returns "
      "whether the copy is complete and the status after the attempt. Never "
      "changes the document and adds no undo step. Edit mode only.",
      {{"instance_id", common.value("instance_id")},
       {"scene_epoch", common.value("scene_epoch")},
       {"operation_id", common.value("operation_id")}},
      {"instance_id", "scene_epoch", "operation_id"}, true);
}

QJsonArray operations(bool fileTools) {
  QJsonArray result = baseOperations();
  if (fileTools) {
    result.append(documentSaveOperation());
    result.append(documentOpenOperation());
    result.append(documentHashOperation());
  }
  for (const QJsonValue& item : domainOperations()) result.append(item);
  if (fileTools)
    for (const QJsonValue& item : domainFileOperations()) result.append(item);
  return result;
}

QJsonArray intakeOperations() { return {levelSettingsOperation()}; }

QJsonArray intakeFileOperations() { return {intakeImportOperation()}; }

QJsonArray liveRecoveryOperations() {
  return {recoveryStatusOperation(), recoveryRetryOperation()};
}

QJsonArray baseOperations() {
  return {
      descriptor("live.status",
                 "Read cached editor admission and scene identity.", {}, {}),
      descriptor("live.inspect",
                 "Inspect bounded native metadata and the document fingerprint "
                 "live writes carry.",
                 {{"scene_epoch", patterned("^[0-9]+$")}}, {"scene_epoch"}),
      descriptor("live.receipt",
                 "Read an app-owned operation receipt without native access.",
                 {{"operation_id", commonWrite().value("operation_id")}},
                 {"operation_id"}),
      descriptor("live.capabilities",
                 "Read this live session's exact scoped native catalog.", {},
                 {}),
      historyOperation("live.history.undo",
                       "Undo one step this live service added, only if it is "
                       "still the newest step the caller saw. Edit mode only."),
      historyOperation("live.history.redo",
                       "Redo one step this live service added, only if it is "
                       "the next redo step the caller saw. Edit mode only."),
      descriptor("live.session.get",
                 "Read the editor's frame, selection, current objects, onion "
                 "skin, open panels and the Reference panel's shown image and "
                 "view (zoom, pan, rotation, flips) as information only; no "
                 "tool acts on them.",
                 {{"scene_epoch", patterned("^[0-9]+$")}}, {"scene_epoch"}),
      sessionSetOperation()};
}

bool isWrite(const QString& method) {
  return method == "live.history.undo" || method == "live.history.redo" ||
         method == "live.session.set" ||
         (isFileTool(method) && method != "live.document.hash") ||
         isDomainWrite(method);
}

bool isFileTool(const QString& method) {
  return method == "live.document.save" || method == "live.document.open" ||
         method == "live.document.hash" ||
         named(domainFileOperations(), method);
}

void validateRequest(const QJsonObject& request) {
  const QSet<QString> fields{"id", "method", "params"};
  if (request.size() != 3)
    invalid("Requests require exactly id, method, and params.");
  for (const QString& key : request.keys())
    if (!fields.contains(key)) invalid("Unknown live request field.");
  if (!request.value("id").isString())
    invalid("The transport ID must be a string.");
  checkString(request.value("id").toString(), stringSchema(64));
  if (!request.value("method").isString() ||
      !request.value("params").isObject())
    invalid("The method and params fields have invalid types.");
}

void validateParams(const QString& method, const QJsonObject& params) {
  for (const QJsonValue& item : operations(true)) {
    const QJsonObject entry = item.toObject();
    if (entry.value("name") != method) continue;
    try {
      validate(params, entry.value("inputSchema").toObject(), "params", 0);
    } catch (const Error& error) {
      if (error.code != "invalid_params") throw;
      invalid(error.message);
    }
    return;
  }
  invalid("The requested method is not in the live catalog.");
}

QJsonObject capabilities(const QString& mode, bool fileTools) {
  return {{"mode", mode},
          {"protocol", liveProtocol},
          {"build", buildIdentity()},
          {"tools", operations(fileTools)},
          {"limits", limits()},
          {"profiles", QJsonArray{"qualified_target_dependencies_v1",
                                  "live_root_metadata_v1"}},
          {"fingerprint_exclusions",
           QJsonArray{
               "pixels", "vector_geometry", "palette_colors_and_animation",
               "asset_bytes", "asset_mtimes", "external_reload_contents",
               "render_caches", "arbitrary_plugin_state", "view_selections"}}};
}

QJsonObject liveError(const Error& error) {
  return {{"code", error.code},
          {"message", error.message.left(512)},
          {"details", error.details}};
}

QJsonObject liveIdentity() {
  return {{"protocol", liveProtocol}, {"build", buildIdentity()}};
}

QJsonObject handshakeMismatch(const QJsonObject& authentication) {
  QString code;
  if (authentication.value("protocol") != QJsonValue(liveProtocol))
    code = "protocol_mismatch";
  else if (authentication.value("build") != QJsonValue(buildIdentity()))
    code = "build_mismatch";
  if (code.isEmpty()) return {};
  return {{"error",
           QJsonObject{{"code", code},
                       {"details", QJsonObject{{"editor", liveIdentity()}}}}}};
}

}  // namespace Live
}  // namespace GroundzeroAutomation
