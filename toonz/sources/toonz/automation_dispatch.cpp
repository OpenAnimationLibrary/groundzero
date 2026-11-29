#include "automation_dispatch.h"
#include "automation_library_write.h"
#include "automation_deformer.h"
#include "automation_plastic.h"
#include "automation_conversion.h"
#include "automation_effects.h"
#include "automation_grants.h"
#include "automation_production.h"
#include "automation_projects.h"
#include "automation_scene_check.h"
#include "automation_schema_check.h"
#include "automation_assistance.h"
#include "automation_text.h"
#include "automation_style_keys.h"
#include "automation_gradient.h"
#include "automation_path.h"
#include "automation_audio.h"
#include "automation_brush.h"
#include "automation_brush_preset.h"
#include "automation_curve_data.h"
#include "automation_resources.h"
#include "automation_fx_cache.h"
#include "automation_fx_color.h"
#include "automation_fx_seexpr.h"
#include "automation_expression.h"
#include "automation_hook.h"
#include "automation_tracker.h"
#include "automation_delivery.h"
#include "automation_export.h"
#include "automation_import.h"
#include "automation_files.h"
#include "automation_fx_journal.h"
#include "automation_intake.h"
#include "automation_jobs.h"
#include "automation_journal.h"
#include "automation_level_lifecycle.h"
#include "automation_inbetween.h"
#include "automation_morph_hints.h"
#include "automation_pose.h"
#include "automation_cast.h"
#include "automation_remap.h"
#include "automation_timeline_retime.h"
#include "automation_retarget.h"
#include "automation_rig.h"
#include "automation_scene_host.h"
#include "automation_shared.h"
#include "automation_color_model.h"
#include "automation_palette_links.h"
#include "automation_storyboard.h"
#include "automation_subxsheet.h"
#include "automation_annotations.h"
#include "automation_notes.h"
#include "automation_lipsync.h"
#include "automation_media_cache.h"
#include "automation_recovery.h"
#include "automation_meta.h"
#include "automation_palette_types.h"
#include "automation_runtime.h"

#include "texception.h"

#include <QCryptographicHash>
#include <QHash>
#include <QJsonDocument>
#include <QCoreApplication>
#include <QRegularExpression>
#include <QScopedValueRollback>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <limits>

namespace GroundzeroAutomation {
namespace {

// The tools of a catalog that are (or are not) among `names`, which a toolset
// other than their domain's lists.
QJsonArray selectTools(const QJsonArray& tools, const QSet<QString>& names,
                       bool wanted) {
  QJsonArray result;
  for (const QJsonValue& tool : tools)
    if (names.contains(tool.toObject().value("name").toString()) == wanted)
      result.append(tool);
  return result;
}

// The vector drawing writes go to the vector toolset (vectorWriteTools).
QJsonArray vectorWritesOf(const QJsonArray& tools) {
  return selectTools(tools, vectorWriteTools(), true);
}

QJsonArray withoutVectorWrites(const QJsonArray& tools) {
  return selectTools(tools, vectorWriteTools(), false);
}

// The animation curve writes of the scene catalog, which the animation
// toolset lists: core takes no new writes, and the curve reads
// (animation.channels, .keys, .sample) stay in core.
const QSet<QString>& animationWriteTools() {
  static const QSet<QString> names{
      "animation.set_keys",         "animation.delete_keys",
      "animation.move_keys",        "animation.duplicate_keys",
      "animation.insert_breakdown", "animation.set_cycle",
      "animation.copy_curve",       "animation.retime_curve"};
  return names;
}

constexpr int MaximumCapabilityPage   = 64;
constexpr int MaximumCapabilityOffset = 4096;
constexpr int DefaultCapabilityPage   = 16;
constexpr qint64 maximumReceiptBytes = 64 * 1024 * 1024;
// Ordinary receipts kept in memory without a journal; with one, its
// memoryReceipts limit, past which the oldest it holds are dropped.
constexpr int MaximumMemoryReceipts  = 2048;
constexpr qint64 maximumResultBytes  = 8 * 1024 * 1024 - 1024;
// One reserved first cancellation per retained job: three lanes of 32.
constexpr int maximumControlReceipts = 3 * JobsPerLane;
constexpr qint64 maximumControlBytes = 16 * 1024;
// The error envelope of every outputSchema bounds messages to 2048 characters.
constexpr int maximumErrorMessage   = 2048;
constexpr int maximumDescribedTools = 16;

qint64 receiptSize(const QJsonObject& response) {
  return QJsonDocument(response).toJson(QJsonDocument::Compact).size();
}

void checkResultSize(const QJsonObject& result, bool control) {
  const qint64 limit = control ? maximumControlBytes : maximumResultBytes;
  if (receiptSize({{"result", result}}) <= limit) return;
  throw Error(
      "response_too_large",
      "The operation completed but its result exceeds the receipt limit.",
      {{"operation_id", result.value("operation_id")},
       {"outcome", "completed"},
       {"document_id", result.value("document_id")},
       {"revision", result.value("revision")},
       {"job_id", result.value("job_id")}});
}

Error boundedControlError(const Error& error, const QString& operationId,
                          const QString& controlJob) {
  if (controlJob.isEmpty() ||
      receiptSize({{"error", errorObject(error)}}) <= maximumControlBytes)
    return error;
  return Error(
      "partially_applied",
      "Cancellation began but its diagnostic exceeded the receipt limit.",
      {{"operation_id", operationId},
       {"job_id", controlJob},
       {"outcome", "unknown"},
       {"diagnostic_truncated", true}});
}

// The effect class of a writing tool: job when it starts a job, publication
// when it writes outside the worker's private folders, memory otherwise.
QString effectClass(const QJsonObject& descriptor) {
  const QJsonObject effects = descriptor.value("effects").toObject();
  const QJsonArray files    = effects.value("files").toArray();
  // A job that publishes when it ends (conversion.svg_export) is journalled
  // as the job it starts; its record names what it published.
  if (effects.value("job") == "starts") return "job";
  if (files.contains("writes_caller_path") ||
      files.contains("writes_shared_roots") ||
      files.contains("writes_output_roots"))
    return "publication";
  return "memory";
}

QJsonObject asObject(const QJsonValue& value) {
  return value.isObject() ? value.toObject() : QJsonObject{{"data", value}};
}

Error nativeError(const std::exception& error) {
  return Error("native_error", QString::fromUtf8(error.what()));
}

void validateRequestFields(const QJsonObject& request) {
  for (const QString& key : request.keys())
    if (key != "id" && key != "method" && key != "params")
      throw Error("invalid_request", "Unknown request field: " + key);
}

void validateRequest(const QJsonObject& request) {
  const QJsonValue id = request.value("id");
  if (!id.isString() || id.toString().isEmpty() || id.toString().size() > 128 ||
      !request.value("method").isString() ||
      !request.value("params").isObject())
    throw Error("invalid_request",
                "Requests require a string id, method, and object params.");
  validateRequestFields(request);
}

QJsonValue callHandler(QJsonValue (*handler)(Context&, const QString&,
                                             const QJsonObject&),
                       Context& context, const QString& method,
                       const QJsonObject& params) {
  try {
    return handler(context, method, params);
  } catch (const Error&) {
    throw;
  } catch (const TException& error) {
    throw Error("native_error", QString::fromStdWString(error.getMessage()));
  } catch (const std::exception& error) {
    throw nativeError(error);
  } catch (...) {
    throw Error("native_error",
                "The native operation raised an unrecognized exception.");
  }
}

const QMap<QString, QString>& toolsetDescriptions() {
  static const QMap<QString, QString> descriptions = {
      {"core",
       "Scenes, levels, drawings, palettes, animation, motion paths, FX, "
       "macros, text, inspection, assistance, rendering and packages."},
      {"animation",
       "Animation curve writes: keys, breakdowns, key moves and copies, "
       "cycles, whole-curve copy and retime. The curve reads are in core."},
      {"audio",
       "Sound sources, sound columns, clips, column volume and exact offline "
       "WAV mixdown."},
      {"expressions",
       "Expressions and file curves: validate, bake and rebind expression "
       "keys, report the reference graph, and import curve data for file "
       "keys."},
      {"rigging",
       "Level hooks, object handles and pivots, additive offset layers, "
       "published controls, pins and inverse kinematics, hook tracking, and "
       "rig inspection and placement evaluation."},
      {"inbetween",
       "Vector inbetweens: the reviewed stroke correspondence of two key "
       "drawings, editable inbetween drawings generated from it, and the "
       "morph hints a level saves for the editor's Inbetween."},
      {"cast",
       "Cast organization: folders, level tags and covers, collections and "
       "each level's role, and the reference columns that never render."},
      {"poses",
       "The scene's pose library: a base pose, named poses captured as "
       "offsets from it, and their application as keys or offset layers."},
      {"deformers",
       "Deformer chains of level columns: per-frame live vector or raster "
       "mode, Deformer Stack weight paintings, and baking a live vector "
       "deformation into drawings. Deformer effects are fx.* nodes."},
      {"shared-library",
       "Read-only discovery of granted shared roots: studio palettes, "
       "Library templates and pose sets, with identities, revisions, "
       "dependencies and thumbnails."},
      {"fx-finishing",
       "Static FX finishing recipes whose steps compose light, blur, "
       "stylize, grade and transition effects with the core FX tools, and "
       "the effect resources (LUTs, EXR files, particle caches, reference "
       "images) effects read, and baking particles into caches."},
      {"storyboard",
       "Storyboard panels: spans, captions, notes, colors and the drawing "
       "each panel shows."},
      {"lipsync",
       "Lip-sync timing import from Papagayo and Rhubarb files and exact "
       "application to drawing columns."},
      {"maintenance",
       "Read-only previews of what the editor keeps and cleans up: its "
       "recovery copies and the media cache it would trim."},
      {"subxsheets",
       "Sub-xsheet definitions: create, inspect, instance timing, rename, "
       "independent clones and deletion."},
      {"annotations",
       "Sticky notes, annotation-column text and cell marks: the notes "
       "of a sheet, per-frame text of annotation columns and the marks "
       "set on cells."},
      {"sheet",
       "Cell ranges of level columns: set, clear, remove, insert, copy, "
       "retime and replace exposures."},
      {"intake",
       "Image intake: preflight of PNG files, sequences and PureRef snapshot "
       "folders, import with an explicit copy or link choice (also as a "
       "reference column), refresh from the source, and import provenance."},
      {"vector",
       "Vector artwork: regions and fills, gap tolerance, shapes, stroke "
       "split and join, art roles and stroke copy between drawings."},
      {"raster",
       "Raster artwork: fill from a point or of a mask, and clearing of "
       "masked pixels, on rgba8 and Toonz raster drawings."},
      {"styles",
       "Palette styles beyond solid colors: the style class catalog, "
       "procedural and texture styles, class replacement and remap, and "
       "style animation keys."},
      {"fx-graph",
       "FX schematic structure: groups, group names and node placement."},
      {"brushes",
       "Sampled brush strokes, their preview, erasing and range strokes run "
       "through the editor's own brush engines with explicit settings."},
      {"assistants",
       "Assistant and replicator objects of META drawings: their types, "
       "inspection, ordered edits and replication preview."},
      {"brush-presets",
       "Brush presets of a granted brush_presets root and brush resources of "
       "the library root, read through the editor's own serializer."},
      {"delivery",
       "Publication of completed render jobs and structured exports into a "
       "granted output root: a preflight of every file and check, and a "
       "verified no-replace publication with its delivery.json manifest. "
       "Lottie export: a preflight of what is kept and lost, and a contained "
       "export job."},
      {"conversion",
       "Vectorize and rasterize levels as cancellable jobs in helper "
       "processes, with staged, verified output published as a new level."}};
  return descriptions;
}

QString toolsetDescription(const QString& toolset) {
  const auto found = toolsetDescriptions().constFind(toolset);
  if (found == toolsetDescriptions().constEnd())
    throw Error("internal_error",
                "A native operation names an undescribed toolset.");
  return found.value();
}

QJsonObject catalogEntry(const QJsonArray& catalog, const QString& name) {
  for (const QJsonValue& value : catalog)
    if (value.toObject().value("name") == name) return value.toObject();
  return {};
}

QJsonObject describeTools(const QJsonArray& catalog,
                          const QJsonObject& params) {
  validate(
      params,
      catalogEntry(catalog, "tool.describe").value("inputSchema").toObject(),
      "params", 0);
  QJsonArray tools;
  QJsonArray unknown;
  for (const QJsonValue& name : params.value("names").toArray()) {
    const QJsonObject tool = catalogEntry(catalog, name.toString());
    if (tool.isEmpty()) {
      unknown.append(name);
      continue;
    }
    tools.append(QJsonObject{{"name", name},
                             {"toolset", tool.value("toolset")},
                             {"inputSchema", tool.value("inputSchema")},
                             {"effects", tool.value("effects")},
                             {"errors", tool.value("errors")},
                             {"outputSchema", tool.value("outputSchema")}});
  }
  if (!unknown.isEmpty())
    throw Error("unknown_tool", "No tool of this worker has these names.",
                {{"names", unknown}});
  return {{"tools", tools}};
}

}  // namespace

QStringList toolsetNames() { return toolsetDescriptions().keys(); }

void checkResult(const QJsonObject& descriptor, const QJsonValue& result) {
  const QJsonObject schema = descriptor.value("outputSchema").toObject();
  if (schema.isEmpty()) return;
  QJsonObject content = asObject(result);
  content.remove("image");
  try {
    validate(content, schema.value("oneOf").toArray().first().toObject(),
             "result", 0);
  } catch (const Error& error) {
    if (error.code != "invalid_params") throw;
    throw Error("invalid_result", descriptor.value("name").toString() +
                                      " returned a result outside its "
                                      "outputSchema: " +
                                      error.message);
  }
}

void requirePlainInputSchema(const QJsonObject& descriptor) {
  const QString name       = descriptor.value("name").toString();
  const QJsonObject schema = descriptor.value("inputSchema").toObject();
  if (schema.value("type").toString() != "object")
    throw Error("internal_error",
                "The input schema of " + name + " must be a plain object.");
  for (const char* keyword : {"oneOf", "anyOf", "allOf", "not", "$ref"})
    if (schema.contains(keyword))
      throw Error("internal_error",
                  "The input schema of " + name + " has " +
                      QString::fromLatin1(keyword) +
                      " at its root; describe the alternatives with a "
                      "discriminating property and check them in the handler.");
}

QJsonObject errorObject(const Error& error) {
  QString message = error.message;
  if (message.size() > maximumErrorMessage) {
    message.truncate(maximumErrorMessage - 3);
    if (message.at(message.size() - 1).isHighSurrogate()) message.chop(1);
    message += "...";
  }
  return {
      {"code", error.code}, {"message", message}, {"details", error.details}};
}

Dispatcher::Dispatcher(Context& context) : m_context(context) {
  addWorkerOperation(withOutputSchema(
      operation(
          "automation.capabilities",
          "Inspect this worker's protocol, toolsets and available native "
          "operations. The tool descriptors come a page at a time: repeat with "
          "next_offset until it is null. A descriptor carries its effects, "
          "error codes and output schema only with declarations: true.",
          {{"limit", QJsonObject{{"type", "integer"},
                                 {"minimum", 1},
                                 {"maximum", MaximumCapabilityPage}}},
           {"offset", QJsonObject{{"type", "integer"},
                                  {"minimum", 0},
                                  {"maximum", MaximumCapabilityOffset}}},
           {"declarations", QJsonObject{{"type", "boolean"}}}},
          {}),
      capabilitiesResultSchema()));
  addWorkerOperation(withOutputSchema(
      operation("automation.list_documents",
                "List detached documents and their current revisions.", {}, {}),
      documentListResultSchema()));
  addWorkerOperation(withOutputSchema(
      operation(
          "tool.describe",
          "Return the full declaration of up to 16 tools: the input schema "
          "with every limit, effects, every error code, and the output "
          "schema of the structured result.",
          {{"names", QJsonObject{{"type", "array"},
                                 {"minItems", 1},
                                 {"maxItems", maximumDescribedTools},
                                 {"items", QJsonObject{{"type", "string"},
                                                       {"minLength", 1},
                                                       {"maxLength", 128}}}}}},
          {"names"}),
      toolDescriptionResultSchema(maximumDescribedTools)));
  add(selectTools(sceneOperations(), animationWriteTools(), false),
      executeScene, "core");
  add(selectTools(sceneOperations(), animationWriteTools(), true), executeScene,
      "animation");
  add(sheetOperations(), executeSheet, "sheet");
  add(levelLifecycleOperations(), executeLevelLifecycle, "sheet");
  add(sceneAccessOperations(), executeSceneAccess, "core");
  add(projectWriteOperations(), executeProjectWrite, "core");
  add(sceneInventoryOperations(), executeSceneInventory, "core");
  add(fxOperations(), executeFx, "core");
  add(fxRecipeOperations(), executeFx, "fx-finishing");
  add(resourceOperations(), executeResources, "fx-finishing");
  add(particleOperations(), executeParticles, "fx-finishing");
  add(colorOperations(), executeColor, "fx-finishing");
  add(seExprOperations(), executeSeExpr, "fx-finishing");
  add(fxGraphOperations(), executeFx, "fx-graph");
  add(withoutVectorWrites(drawingOperations()), executeDrawing, "core");
  add(vectorWritesOf(drawingOperations()), executeDrawing, "vector");
  add(paletteTypeOperations(), executePaletteTypes, "styles");
  add(vectorToolsetOperations(), executeDrawing, "vector");
  add(styleKeyOperations(), executeStyleKeys, "styles");
  add(withoutVectorWrites(gradientOperations()), executeGradient, "styles");
  add(vectorWritesOf(gradientOperations()), executeGradient, "vector");
  add(brushOperations(), executeBrush, "brushes");
  add(rasterToolsetOperations(), executeDrawing, "raster");
  add(brushPresetOperations(), executeBrushPreset, "brush-presets");
  add(expressionOperations(), executeExpression, "expressions");
  add(curveDataOperations(), executeCurveData, "expressions");
  add(brushResourceOperations(), executeBrushResource, "brush-presets");
  add(brushApplyOperations(), executeBrushApply, "brush-presets");
  add(brushImportOperations(), executeBrushImport, "brush-presets");
  add(svgExportOperations(), executeSvgExport, "core");
  add(intakeOperations(), executeIntake, "intake");
  add(renderOperations(), executeRender, "core");
  add(runtimeOperations(), executeRuntime, "core");
  add(jobOperations(), executeJobs, "core");
  add(persistenceOperations(), executePersistence, "core");
  add(deliveryOperations(), executeDelivery, "delivery");
  add(exportOperations(), executeExport, "delivery");
  add(conversionOperations(), executeConversion, "conversion");
  add(assistantsOperations(), executeAssistants, "assistants");
  add(importOperations(), executeImport, "core");
  add(journalOperations(), executeJournal, "core");
  add(productionOperations(), executeProduction, "core");
  add(sceneCheckOperations(), executeSceneCheck, "core");
  add(withoutVectorWrites(textOperations()), executeText, "core");
  add(vectorWritesOf(textOperations()), executeText, "vector");
  add(pathOperations(), executePath, "core");
  add(audioOperations(), executeAudio, "audio");
  add(rigOperations(), executeRig, "rigging");
  add(hookOperations(), executeHook, "rigging");
  add(trackerOperations(), executeTracker, "rigging");
  add(poseOperations(), executePose, "poses");
  add(castOperations(), executeCast, "cast");
  add(inbetweenOperations(), executeInbetween, "inbetween");
  add(morphHintOperations(), executeMorphHints, "inbetween");
  add(retargetOperations(), executeRetarget, "poses");
  add(deformerOperations(), executeDeformer, "deformers");
  add(plasticOperations(), executePlastic, "deformers");
  add(sharedOperations(), executeShared, "shared-library");
  add(libraryWriteOperations(), executeLibraryWrite, "shared-library");
  add(libraryInsertOperations(), executeLibraryInsert, "shared-library");
  add(paletteLinkOperations(), executePaletteLinks, "shared-library");
  add(colorModelOperations(), executeColorModel, "shared-library");
  add(storyboardOperations(), executeStoryboard, "storyboard");
  add(subxsheetOperations(), executeSubxsheet, "subxsheets");
  add(annotationOperations(), executeAnnotations, "annotations");
  add(remapOperations(), executeRemap, "sheet");
  add(timelineRetimeOperations(), executeTimelineRetime, "sheet");
  add(lipsyncOperations(), executeLipsync, "lipsync");
  add(recoveryOperations(), executeRecovery, "maintenance");
  add(mediaCacheOperations(), executeMediaCache, "maintenance");
  add(
      assistanceOperations(),
      [](Context&, const QString& method, const QJsonObject& params) {
        return executeAssistance(method, params);
      },
      "core");
  m_context.toolsets = m_toolsets.keys();
  m_authorityDigest  = authorityReport(m_context).value("digest").toString();
  m_instance         = jobRegistry(m_context).instance();
}

void Dispatcher::addWorkerOperation(QJsonObject descriptor) {
  requirePlainInputSchema(descriptor);
  descriptor = declaredTool(descriptor);
  descriptor.insert("toolset", "core");
  m_toolsets["core"].append(descriptor.value("name").toString());
  m_catalog.append(descriptor);
}

QJsonArray Dispatcher::toolsetCatalog() const {
  QJsonArray toolsets;
  for (auto it = m_toolsets.constBegin(); it != m_toolsets.constEnd(); ++it)
    toolsets.append(
        QJsonObject{{"name", it.key()},
                    {"description", toolsetDescription(it.key())},
                    {"tools", QJsonArray::fromStringList(it.value())}});
  return toolsets;
}

void Dispatcher::add(const QJsonArray& operations, Handler handler,
                     const QString& toolset) {
  toolsetDescription(toolset);
  for (const QJsonValue& value : operations) {
    QJsonObject descriptor = value.toObject();
    const QString name     = descriptor.value("name").toString();
    // A tool the effect table declares takes its row, and with it its grants.
    if (descriptor.contains("effects") && declaredToolNames().contains(name))
      throw Error(
          "internal_error",
          "Tool " + name +
              " brings its own effects; its row in "
              "toolDeclarations (automation_effects.cpp) declares them.");
    if (!descriptor.contains("effects")) descriptor = declaredTool(descriptor);
    if (name.isEmpty() || m_entries.contains(name))
      throw Error(
          "internal_error",
          "The native operation catalog contains a duplicate or empty name.");
    if (name == "automation.capabilities" ||
        name == "automation.list_documents" || name == "tool.describe")
      throw Error("internal_error",
                  "A native domain cannot replace a worker operation.");
    requirePlainInputSchema(descriptor);
    descriptor.insert("toolset", toolset);
    m_entries.insert(name, {descriptor, handler});
    m_toolsets[toolset].append(name);
    m_catalog.append(descriptor);
  }
}

QJsonObject Dispatcher::dispatch(const QJsonObject& request) {
  const QJsonValue requestId = request.value("id");
  const QJsonValue id =
      requestId.isString() ? requestId : QJsonValue(QJsonValue::Null);
  try {
    validateRequest(request);
    if (m_busy)
      throw Error("worker_busy",
                  "The worker is already executing an operation.");
    QScopedValueRollback<bool> busy(m_busy, true);
    m_requestId = id;
    const QJsonValue result = execute(request.value("method").toString(),
                                      request.value("params").toObject());
    if (result.isUndefined()) return {};
    return {{"id", id}, {"result", result}};
  } catch (const Error& error) {
    return {{"id", id}, {"error", errorObject(error)}};
  } catch (const std::exception& error) {
    return {{"id", id}, {"error", errorObject(nativeError(error))}};
  }
}

QJsonValue Dispatcher::execute(const QString& method,
                               const QJsonObject& params) {
  if (method == "tool.describe") return describeTools(m_catalog, params);
  if (method == "automation.capabilities") return capabilities(params);
  if (method == "automation.list_documents") {
    if (!params.isEmpty())
      throw Error("invalid_params", "This operation accepts no parameters.");
    return QJsonObject{{"documents", documentRows(m_context)}};
  }
  if (!m_context.sceneHostDocument.isEmpty() &&
      method.startsWith("scene_host."))
    return callHandler(executeSceneHost, m_context, method, params);
  auto found = m_entries.constFind(method);
  if (found == m_entries.constEnd())
    throw Error("method_not_found",
                "The requested operation is not available.");
  const Entry& entry = found.value();
  requireGrants(m_context, entry.descriptor, params);
  refuseReadOnlyEarly(m_context, method, params, entry.descriptor);
  const bool readOnly = entry.descriptor.value("annotations")
                            .toObject()
                            .value("readOnlyHint")
                            .toBool();
  if (!readOnly) {
    recordJobOutcomes();
    return executeWrite(entry, method, params);
  }
  validate(params, entry.descriptor.value("inputSchema").toObject(), "params",
           0);
  const QJsonValue result = invoke(entry, method, params);
#ifdef BUILD_UI_PORT_TESTS
  checkResult(entry.descriptor, result);
#endif
  return result;
}

QJsonValue Dispatcher::invoke(const Entry& entry, const QString& method,
                              const QJsonObject& params) {
  QJsonValue routed;
  if (routeToSceneHost(m_context, method, params, entry.descriptor, routed))
    return routed;
  const SheetScope scope(m_context, method, params);
  NoteFollow notes(m_context, entry.descriptor, params);
  QJsonValue result = callHandler(entry.handler, m_context, method, params);
  notes.followNotes(result);
  return scope.annotate(result, entry.descriptor);
}

// The receipt key: the arguments digest covers {method, params}; the
// fingerprint also covers the launch authority. The worker instance is
// recorded beside them, never hashed, so a later worker can match a retry.
Dispatcher::Receipt Dispatcher::receiptKey(const QString& method,
                                           const QJsonObject& params) const {
  const auto digest = [&](const QJsonObject& key) {
    return QCryptographicHash::hash(
               QJsonDocument(key).toJson(QJsonDocument::Compact),
               QCryptographicHash::Sha256)
        .toHex();
  };
  const QJsonObject request{{"method", method}, {"params", params}};
  QJsonObject bound = request;
  bound.insert("authority_digest", m_authorityDigest);
  return {digest(bound), digest(request), {}};
}

QJsonObject Dispatcher::capabilities(const QJsonObject& params) const {
  for (auto it = params.begin(); it != params.end(); ++it)
    if (it.key() != "limit" && it.key() != "offset" &&
        it.key() != "declarations")
      throw Error("invalid_params",
                  "automation.capabilities accepts only limit, offset and "
                  "declarations.");
  const QJsonValue declared = params.value("declarations");
  if (!declared.isUndefined() && !declared.isBool())
    throw Error("invalid_params", "declarations must be a boolean.");
  const int offset =
      integerParam(params, "offset", 0, MaximumCapabilityOffset, 0);
  const int limit = integerParam(params, "limit", 1, MaximumCapabilityPage,
                                 DefaultCapabilityPage);
  if (offset > m_catalog.size())
    throw Error("invalid_params", "offset exceeds the tool count.");
  const int end = std::min(offset + limit, int(m_catalog.size()));
  QJsonArray page;
  for (int index = offset; index < end; ++index) {
    QJsonObject descriptor = m_catalog.at(index).toObject();
    // The default page stays small enough to read; the declarations are
    // several times the size of the descriptors.
    if (!declared.toBool(false))
      for (const char* field : {"effects", "errors", "outputSchema"})
        descriptor.remove(QLatin1String(field));
    page.append(descriptor);
  }
  return QJsonObject{
      {"protocol_version", 6},
      {"worker", workerIdentity(m_context)},
      {"workspace", m_context.workspace()},
      {"tools", page},
      {"tool_count", int(m_catalog.size())},
      {"next_offset", end < m_catalog.size() ? QJsonValue(end) : QJsonValue()},
      {"toolsets", toolsetCatalog()},
      {"media_tools_configured", !m_context.mediaToolsDirectory.isEmpty()},
      {"lipsync_tools_configured", !m_context.lipsyncToolsDirectory.isEmpty()},
      {"platform", runtimePlatform()},
      {"unavailable_areas", QJsonArray::fromStringList(unavailableAreas())},
      {"isolation", "private_process"},
      {"read_only_scenes", readOnlyCapabilities(m_context)},
      {"journal", journalCapability(m_context)},
      {"authority", authorityReport(m_context)}};
}

QJsonObject Dispatcher::replayReceipt(const Receipt& receipt,
                                      const Receipt& key) const {
  if (receipt.fingerprint != key.fingerprint && receipt.request == key.request)
    throw Error("operation_conflict",
                "operation_id was used under a different launch authority; "
                "use a new operation_id.",
                {{"reason", "grant_changed"}});
  if (receipt.fingerprint != key.fingerprint)
    throw Error("operation_conflict",
                "operation_id was already used for a different request.");
  const QJsonObject response = receipt.response;
  if (response.contains("error")) {
    const QJsonObject error = response.value("error").toObject();
    throw Error(error.value("code").toString(),
                error.value("message").toString(),
                error.value("details").toObject());
  }
  return response.value("result").toObject();
}

QJsonValue Dispatcher::executeWrite(const Entry& entry, const QString& method,
                                    const QJsonObject& params) {
  const QString operationId = requiredString(params, "operation_id");
  if (unicodeLength(operationId, "params.operation_id") > 128)
    throw Error("invalid_params",
                "operation_id must contain at most 128 characters.");
  Receipt key = receiptKey(method, params);
  auto cached = m_receipts.constFind(operationId);
  if (cached != m_receipts.constEnd())
    return replayReceipt(cached.value(), key);
  const auto parked = m_pending.find(operationId);
  if (parked != m_pending.end()) refuseParked(*parked->second, key);
  QScopedValueRollback<QString> current(m_context.writeOperation, operationId);
  Journal* journal = workspaceJournal(m_context);
  if (journal) {
    journal->refresh();
    if (const auto recorded = journal->find(operationId))
      return replayJournal(*journal, *recorded, key);
  }
  if (params.value("dry_run").toBool(false) &&
      entry.descriptor.value("effects").toObject().value("dry_run") ==
          "plan_only")
    return executeDryRun(entry, method, params);
  if (journal) {
    if (!journal->available())
      throw Error("journal_unavailable",
                  "The workspace journal cannot be written, so no write is "
                  "admitted; inspect journal.status.",
                  {{"reason", journal->unavailableReason()}});
  }
  const QString jobId = params.value("job_id").toString();
  const bool control = method == "job.cancel" && !m_controlJobs.contains(jobId);
  const QString controlJob = control ? jobId : QString();
  // A first cancellation of an id no job holds (unknown or discarded) is
  // refused by its handler without a receipt, so it needs no reserve.
  if (!control || jobRegistry(m_context).retains(jobId))
    checkReceiptCapacity(control);
  validate(params, entry.descriptor.value("inputSchema").toObject(), "params",
           0);
  Write write;
  write.operationId     = operationId;
  write.method          = method;
  write.params          = params;
  write.descriptor      = entry.descriptor;
  write.key             = key;
  write.writeClass      = effectClass(entry.descriptor);
  write.controlJob      = controlJob;
  write.revision        = checkRevision(params);
  write.mutatesDocument = advancesRevision(entry.descriptor);
  if (journal && !admit(*journal, method, params, key, write.writeClass))
    return replayJournal(*journal, *journal->find(operationId), key);
  m_context.resetMutationStarted();
  QScopedValueRollback<QString> writing(m_context.writeClass, write.writeClass);
  m_context.deferred.reset();
  return conclude(write, [&]() { return applyWrite(entry, write); });
}

// An exact retry of a write this worker has not finished answering is not run
// again; a request that differs is refused as for any used operation_id.
void Dispatcher::refuseParked(const Pending& pending,
                              const Receipt& key) const {
  if (pending.write.key.fingerprint != key.fingerprint)
    throw Error("operation_conflict",
                "operation_id was already used for a different request.");
  throw Error("operation_in_progress",
              "This worker is still carrying out this operation; its answer "
              "comes when it ends.",
              {{"recorded_by", QJsonObject{{"worker_instance_id", m_instance},
                                           {"current", true},
                                           {"alive", true}}}});
}

QJsonValue Dispatcher::conclude(Write& write,
                                const std::function<QJsonValue()>& produce) {
  Journal* journal   = workspaceJournal(m_context);
  const bool control = !write.controlJob.isEmpty();
  try {
    const QJsonValue produced = produce();
    if (m_context.deferred) {
      park(write);
      return QJsonValue(QJsonValue::Undefined);
    }
    const QJsonObject result = produced.toObject();
    checkResultSize(result, control);
#ifdef BUILD_UI_PORT_TESTS
    checkResult(write.descriptor, result);
#endif
    write.key.response = {{"result", result}};
    write.key.durable =
        recordOutcome(journal, write.operationId, write.key.response);
    rememberReceipt(write.operationId, write.key, write.controlJob);
    if (write.writeClass == "job")
      recordJobStart(journal, write.operationId, result);
    if (write.method == "job.discard")
      forgetJob(write.params.value("job_id").toString());
    writeFaultFires(m_context, "journal:outcome");
    return result;
  } catch (const Error& error) {
    m_context.deferred.reset();
    if (m_context.mutationStarted() || m_context.failureRecorded()) {
      const Error recorded =
          boundedControlError(error, write.operationId, write.controlJob);
      write.key.response = {{"error", errorObject(recorded)}};
      write.key.durable =
          recordOutcome(journal, write.operationId, write.key.response);
      rememberReceipt(write.operationId, write.key, write.controlJob);
      throw recorded;
    }
    if (journal) journal->release(write.operationId);
    throw;
  }
}

QJsonObject Dispatcher::executeDryRun(const Entry& entry, const QString& method,
                                      const QJsonObject& params) {
  validate(params, entry.descriptor.value("inputSchema").toObject(), "params",
           0);
  const quint64 revision = checkRevision(params);
  m_context.resetMutationStarted();
  QScopedValueRollback<QString> writing(m_context.writeClass,
                                        effectClass(entry.descriptor));
  QJsonObject result = asObject(invoke(entry, method, params));
  if (m_context.mutationStarted())
    throw Error("internal_error",
                "A dry run of " + method +
                    " changed the document; its handler must return the plan "
                    "before publishing.");
  if (params.contains("document_id")) {
    result.insert("document_id", params.value("document_id"));
    result.insert("revision", QString::number(revision));
  }
  result.insert("operation_id", params.value("operation_id"));
#ifdef BUILD_UI_PORT_TESTS
  checkResult(entry.descriptor, result);
#endif
  return result;
}

void Dispatcher::recordJobStart(Journal* journal, const QString& operationId,
                                const QJsonObject& result) {
  if (!journal || !result.value("job_id").isString()) return;
  QJsonObject record = result;
  record.remove("receipt");
  journal->recordJob({{"job_id", result.value("job_id")},
                      {"operation_id", operationId},
                      {"record", record}});
}

void Dispatcher::recordJobOutcomes() {
  Journal* journal = workspaceJournal(m_context);
  if (!journal || !journal->available() || !m_context.jobs) return;
  for (const auto& job : m_context.jobs->jobs())
    if (job->terminal()) recordJobEnd(*journal, job->id(), job->record());
  // A scene host's job ends where the worker last observed it: a forwarded
  // job.status or job.list, a capacity check, or the loss of the host.
  const QHash<QString, QJsonObject> hosted = observedHostJobs(m_context);
  for (auto it = hosted.constBegin(); it != hosted.constEnd(); ++it)
    if (it.value().value("terminal").toBool())
      recordJobEnd(*journal, it.key(), it.value());
}

void Dispatcher::idle() {
  recordJobOutcomes();
  if (Journal* journal = workspaceJournal(m_context)) journal->maintain();
}

void Dispatcher::recordJobEnd(Journal& journal, const QString& id,
                              const QJsonObject& record) {
  if (m_journaledJobs.contains(id)) return;
  m_journaledJobs.insert(id);
  const QJsonObject* admitted = journal.job(id);
  if (!admitted) return;
  writeFaultFires(m_context, "journal:job-terminal");
  journal.recordJob({{"job_id", id},
                     {"operation_id", admitted->value("operation_id")},
                     {"record", record}});
}

bool Dispatcher::admit(Journal& journal, const QString& method,
                       const QJsonObject& params, const Receipt& key,
                       const QString& writeClass) {
  writeFaultFires(m_context, "journal:before-admit");
  const QJsonValue document = params.value("document_id");
  const QJsonValue expected = params.value("expected_revision");
  const bool admitted       = journal.admit(
      {{"operation_id", params.value("operation_id")},
       {"arguments_sha256", QString::fromLatin1(key.request)},
       {"authority_digest", m_authorityDigest},
       {"method", method},
       {"document_id", document.isString() ? document : QJsonValue()},
       {"expected_revision", expected.isString() ? expected : QJsonValue()},
       {"effect_class", writeClass}});
  if (admitted) writeFaultFires(m_context, "journal:admit");
  return admitted;
}

// The reply waits for the outcome on disk. When it cannot be recorded the
// change still stands and is returned; the journal is then unavailable to
// this worker, and a later worker reconciles the operation as interrupted.
// True when the journal holds the outcome.
bool Dispatcher::recordOutcome(Journal* journal, const QString& operationId,
                               const QJsonObject& response) {
  writeFaultFires(m_context, "journal:handler");
  if (!journal) return false;
  const QJsonObject result = response.value("result").toObject();
  const QJsonObject error  = response.value("error").toObject();
  const QJsonValue revision =
      result.contains("revision")
          ? result.value("revision")
          : error.value("details").toObject().value("revision");
  const QJsonValue job = result.value("job_id");
  return journal->outcome(
      operationId, response,
      {{"code", error.isEmpty() ? QJsonValue() : error.value("code")},
       {"revision", revision.isString() ? revision : QJsonValue()},
       {"job_id", job.isString() ? job : QJsonValue()}});
}

// An exact retry of an operation the journal holds but this worker's memory
// does not: the recorded result or error, never a second execution.
QJsonObject Dispatcher::replayJournal(Journal& journal,
                                      const JournalOperation& operation,
                                      const Receipt& key) {
  if (operation.argumentsSha256 != QByteArray::fromHex(key.request))
    throw Error("operation_conflict",
                "operation_id was already used for a different request.");
  if (operation.authorityDigest != m_authorityDigest)
    throw Error("operation_conflict",
                "operation_id was used under a different launch authority; "
                "use a new operation_id.",
                {{"reason", "grant_changed"}});
  const QJsonObject recordedBy{
      {"worker_instance_id", operation.writer},
      {"current", operation.writer == m_instance},
      {"alive", journal.writerAlive(operation.writer)}};
  if (!operation.stubState.isEmpty())
    throw Error("receipt_expired",
                "Only a summary of this operation is kept; inspect the "
                "document or files it named and use a new operation_id.",
                {{"state", operation.stubState},
                 {"method", operation.method},
                 {"document_id", operation.documentId.isEmpty()
                                     ? QJsonValue()
                                     : QJsonValue(operation.documentId)}});
  if (!operation.outcome.isEmpty()) return recordedResponse(journal, operation);
  if (recordedBy.value("alive").toBool())
    throw Error("operation_in_progress",
                "Another worker admitted this operation and has not recorded "
                "its outcome; ask operation.status later.",
                {{"recorded_by", recordedBy}});
  const JournalOperation copy  = operation;
  const JournalVerdict verdict = journal.reconcile(copy);
  throw Error("operation_interrupted",
              "The worker that ran this operation ended before recording its "
              "outcome; it is never run again. Inspect what the verdict names "
              "and use a new operation_id.",
              {{"verdict", verdict}, {"recorded_by", recordedBy}});
}

QJsonObject Dispatcher::recordedResponse(Journal& journal,
                                         const JournalOperation& operation) {
  const QJsonObject response = journal.response(operation);
  // This worker's own outcome, its in-memory receipt dropped: the reply is
  // the one it gave, byte for byte, as an in-memory replay would be.
  if (operation.writer == m_instance) {
    if (!response.contains("error")) return response.value("result").toObject();
    const QJsonObject error = response.value("error").toObject();
    throw Error(error.value("code").toString(),
                error.value("message").toString(),
                error.value("details").toObject());
  }
  const QJsonObject receipt{
      {"source", "journal"},
      {"recorded_by_worker", operation.writer},
      {"recorded_at_ms", operation.outcome.value("t")},
      {"handles_expired", operation.writer != m_instance}};
  if (response.contains("error")) {
    const QJsonObject error = response.value("error").toObject();
    QJsonObject details     = error.value("details").toObject();
    details.insert("receipt", receipt);
    throw Error(error.value("code").toString(),
                error.value("message").toString(), details);
  }
  QJsonObject result = response.value("result").toObject();
  result.insert("receipt", receipt);
  return result;
}

bool Dispatcher::receiptsFit() const {
  Journal* journal = workspaceJournal(m_context);
  const int maximum =
      journal ? journal->limits().memoryReceipts : MaximumMemoryReceipts;
  return m_receipts.size() - m_controlJobs.size() < maximum &&
         m_receiptBytes <= maximumReceiptBytes - maximumResultBytes;
}

// Drops the oldest receipts the journal holds until a new one fits; an exact
// retry of a dropped operation is answered from the journal. A receipt the
// journal does not hold is never dropped.
void Dispatcher::dropDurableReceipts() {
  while (!receiptsFit() && !m_droppable.empty()) {
    const auto found = m_receipts.find(m_droppable.front());
    m_droppable.pop_front();
    if (found == m_receipts.end()) continue;
    m_receiptBytes -= receiptSize(found->response);
    m_receipts.erase(found);
  }
}

void Dispatcher::checkReceiptCapacity(bool control) {
  // The reserve holds one first cancellation per retained job; an unknown id's
  // cancellation is refused without a receipt and takes no slot.
  if (control) {
    const int retained = jobRegistry(m_context).retainedCount();
    if (m_controlJobs.size() < std::min(retained, maximumControlReceipts))
      return;
    throw Error("resource_limit",
                "The worker receipt limit was reached; start a new worker.");
  }
  dropDurableReceipts();
  if (receiptsFit()) return;
  Journal* journal = workspaceJournal(m_context);
  throw Error(
      "resource_limit",
      "The worker's in-memory receipts are full and none can be dropped: "
      "the workspace journal does not hold them. Start a new worker.",
      {{"limit", "receipts"},
       {"reason", journal ? "journal_unavailable" : "no_journal"},
       {"journal_reason",
        journal ? QJsonValue(journal->unavailableReason()) : QJsonValue()}});
}

// A discarded job no longer holds a first-cancellation reserve or a pending
// terminal record; its cancel receipt stays, as an ordinary one.
void Dispatcher::forgetJob(const QString& id) {
  m_controlJobs.remove(id);
  m_journaledJobs.remove(id);
}

void Dispatcher::rememberReceipt(const QString& operationId,
                                 const Receipt& receipt,
                                 const QString& controlJob) {
  m_receipts.insert(operationId, receipt);
  if (!controlJob.isEmpty()) {
    m_controlJobs.insert(controlJob);
    return;
  }
  m_receiptBytes += receiptSize(receipt.response);
  if (receipt.durable) m_droppable.push_back(operationId);
}

void Dispatcher::finishRevision(QJsonObject& result, const QString& documentId,
                                quint64 revision) {
  if (documentId.isEmpty()) return;
  try {
    Document& document = m_context.document(documentId);
    document.revision  = revision + 1;
  } catch (const Error& error) {
    if (error.code != "document_not_found") throw;
  }
  result.insert("document_id", documentId);
  result.insert("revision", QString::number(revision + 1));
}

quint64 Dispatcher::checkRevision(const QJsonObject& params) const {
  const QString documentId = params.value("document_id").toString();
  if (documentId.isEmpty()) return 0;
  const Document& document = m_context.document(documentId);
  if (requiredString(params, "expected_revision") != document.revisionText())
    throw Error(
        "revision_conflict", "The document changed; inspect it before writing.",
        {{"document_id", documentId}, {"revision", document.revisionText()}});
  if (document.revision == std::numeric_limits<quint64>::max())
    throw Error("resource_limit", "The document revision limit was reached.");
  return document.revision;
}

QJsonValue Dispatcher::applyWrite(const Entry& entry, const Write& write) {
  const QString documentId = write.params.value("document_id").toString();
  if (write.mutatesDocument && !documentId.isEmpty())
    prepareFxGraphJournal(m_context, documentId);
  try {
    QJsonObject result =
        asObject(invoke(entry, write.method, write.params));
    if (m_context.deferred) return {};
    return completeResult(std::move(result), write);
  } catch (const Error& error) {
    failAfterMutation(error, write);
  }
}

QJsonObject Dispatcher::completeResult(QJsonObject result, const Write& write) {
  const QString documentId = write.params.value("document_id").toString();
  const QString resultId   = documentId.isEmpty()
                                 ? result.value("document_id").toString()
                                 : documentId;
  const bool advanced = write.mutatesDocument && m_context.mutationStarted();
  if (advanced) {
    finishRevision(result, resultId, write.revision);
  } else if (!documentId.isEmpty()) {
    result.insert("document_id", documentId);
    result.insert("revision", QString::number(write.revision));
  }
  if (write.mutatesDocument)
    recordFxGraphStep(m_context, resultId, write.method, write.params, advanced,
                      &result);
  if (advanced && !write.params.value("dry_run").toBool()) {
    const QString family = visualReviewFamily(write.method);
    if (!family.isEmpty())
      result.insert("visual_review", visualReviewMarker(family));
  }
  result.insert("operation_id", write.params.value("operation_id"));
  return result;
}

// An error after the write began changing things is partially_applied, with
// the error's own code as its cause.
void Dispatcher::failAfterMutation(const Error& error, const Write& write) {
  if (!m_context.mutationStarted()) throw error;
  const QString documentId = write.params.value("document_id").toString();
  QJsonObject details      = error.details;
  // A tool's own partially_applied already names its cause; keep it.
  if (error.code != "partially_applied" || !details.contains("cause_code"))
    details.insert("cause_code", error.code);
  details.insert("operation_id", write.params.value("operation_id"));
  if (write.mutatesDocument) finishRevision(details, documentId, write.revision);
  if (write.mutatesDocument)
    recordFxGraphStep(m_context, documentId, write.method, write.params, true,
                      nullptr);
  throw Error("partially_applied",
              "The operation failed after mutation began: " + error.message,
              details);
}

// The write's handler returned having begun work on a thread of its own: keep
// the write, count it, and start the work. The request is answered by
// completeDeferred; meanwhile the worker serves other requests.
void Dispatcher::park(Write& write) {
  if (write.mutatesDocument)
    throw Error("internal_error",
                "A write that changes its document cannot be deferred: " +
                    write.method);
  auto pending             = std::make_unique<Pending>();
  pending->work            = std::move(m_context.deferred);
  pending->write           = write;
  pending->requestId       = m_requestId;
  pending->mutationStarted = m_context.mutationStarted();
  pending->failureRecorded = m_context.failureRecorded();
  DeferredWrite& work      = *pending->work;
  ++m_context.deferredWrites;
  m_pending[write.operationId] = std::move(pending);
  const std::weak_ptr<bool> alive = m_alive;
  const QString operationId       = write.operationId;
  work.start([this, alive, operationId]() {
    QMetaObject::invokeMethod(
        QCoreApplication::instance(),
        [this, alive, operationId]() {
          if (alive.lock()) completeDeferred(operationId);
        },
        Qt::QueuedConnection);
  });
}

// The work of a deferred write has ended. Another request that is still
// running (inside a nested event loop) finishes first.
void Dispatcher::completeDeferred(const QString& operationId) {
  const auto found = m_pending.find(operationId);
  if (found == m_pending.end()) return;
  if (m_busy) {
    awaitDeferred(operationId);
    return;
  }
  const std::unique_ptr<Pending> pending = std::move(found->second);
  m_pending.erase(found);
  --m_context.deferredWrites;
  const QJsonObject response = answerDeferred(*pending);
  // What the work held (private staging) goes before the answer is sent, as
  // for a write that ended in its handler.
  pending->work.reset();
  if (m_responder) m_responder(response);
}

void Dispatcher::awaitDeferred(const QString& operationId) {
  const std::weak_ptr<bool> alive = m_alive;
  QTimer::singleShot(10, QCoreApplication::instance(),
                     [this, alive, operationId]() {
                       if (alive.lock()) completeDeferred(operationId);
                     });
}

namespace {

// Puts the context's mutation marks back as they were, whatever happens.
class MarksRestored final {
public:
  explicit MarksRestored(Context& context)
      : m_context(context)
      , m_started(context.mutationStarted())
      , m_failed(context.failureRecorded()) {}
  ~MarksRestored() {
    m_context.resetMutationStarted();
    if (m_started) m_context.markMutationStarted();
    if (m_failed) m_context.markFailureRecorded();
  }
  MarksRestored(const MarksRestored&)            = delete;
  MarksRestored& operator=(const MarksRestored&) = delete;

private:
  Context& m_context;
  const bool m_started;
  const bool m_failed;
};

}  // namespace

// The rest of a deferred write, with the context as its handler left it: the
// work's last steps, then the outcome and receipt of any write.
QJsonObject Dispatcher::answerDeferred(Pending& pending) {
  Write& write = pending.write;
  QScopedValueRollback<QString> current(m_context.writeOperation,
                                        write.operationId);
  QScopedValueRollback<QString> writing(m_context.writeClass, write.writeClass);
  const MarksRestored restore(m_context);
  m_context.resetMutationStarted();
  if (pending.mutationStarted) m_context.markMutationStarted();
  if (pending.failureRecorded) m_context.markFailureRecorded();
  m_context.deferred.reset();
  try {
    const QJsonValue result = conclude(write, [&]() -> QJsonValue {
      try {
        return completeResult(asObject(pending.work->finish()), write);
      } catch (const Error& error) {
        failAfterMutation(error, write);
      }
    });
    return {{"id", pending.requestId}, {"result", result}};
  } catch (const Error& error) {
    return {{"id", pending.requestId}, {"error", errorObject(error)}};
  } catch (const std::exception& error) {
    return {{"id", pending.requestId}, {"error", errorObject(nativeError(error))}};
  }
}

void Dispatcher::setResponder(
    std::function<void(const QJsonObject&)> responder) {
  m_responder = std::move(responder);
}

void Dispatcher::cancelDeferred() {
  for (const auto& entry : m_pending) entry.second->work->cancel();
}

void Dispatcher::abandonDeferred() {
  for (auto& entry : m_pending) entry.second->work->abandon();
  m_context.deferredWrites -= int(m_pending.size());
  m_pending.clear();
}

}  // namespace GroundzeroAutomation
