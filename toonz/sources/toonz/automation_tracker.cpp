// tracker.regions.set, tracker.analyze and tracker.apply (contracts rigging
// R5, w6-inbetween TA-1 to TA-10). Detached only; no undo is advertised
// (D-W6R-1): the native tracker tool has none.
#include "automation_tracker.h"
#include "automation_drawing_digest.h"
#include "automation_hook.h"
#include "automation_rig.h"

#include "toonz/txshsimplelevel.h"

#include <set>

namespace GroundzeroAutomation {
namespace {

constexpr int MaxHooks   = 99;
constexpr int MaxRegions = 30;
constexpr int MaxRow     = 1000000;

QJsonObject text() {
  return {{"type", "string"}, {"minLength", 1}, {"maxLength", 128}};
}

QJsonObject number(double minimum, double maximum) {
  return {{"type", "number"}, {"minimum", minimum}, {"maximum", maximum}};
}

QJsonObject integer(int minimum, int maximum) {
  return {{"type", "integer"}, {"minimum", minimum}, {"maximum", maximum}};
}

QJsonObject strict(const QJsonObject& properties, const QJsonArray& required) {
  return {{"type", "object"},
          {"properties", properties},
          {"required", required},
          {"additionalProperties", false}};
}

QJsonObject array(const QJsonObject& items, int minimum, int maximum) {
  return {{"type", "array"},
          {"items", items},
          {"minItems", minimum},
          {"maxItems", maximum}};
}

Document& trackerDocument(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  if (document.revisionText() != requiredString(params, "expected_revision"))
    throw Error(
        "revision_conflict",
        "The document changed; inspect its current revision first.",
        {{"document_id", document.id}, {"revision", document.revisionText()}});
  validateAutomationRig(*document.scene);
  return document;
}

TXshSimpleLevel& trackerLevel(Document& document, const QString& id) {
  TXshSimpleLevel* level = document.level(id)->getSimpleLevel();
  if (!level)
    throw Error("unsupported_level", "Hooks require a simple drawing level.");
  return *level;
}

QJsonValue setRegions(Context& context, const QJsonObject& params) {
  Document& document = trackerDocument(context, params);
  TXshSimpleLevel& level =
      trackerLevel(document, params.value("level_id").toString());
  std::vector<AutomationTrackerRegion> regions;
  for (const QJsonValue& value : params.value("regions").toArray()) {
    const QJsonObject region = value.toObject();
    regions.push_back({region.value("hook_number").toInt(),
                       region.value("width_inch").toDouble(),
                       region.value("height_inch").toDouble()});
  }
  const QJsonArray set =
      setAutomationTrackerRegions(context, document, level, regions);
  return QJsonObject{
      {"document_id", document.id},
      {"revision", document.revisionText()},
      {"level_id", document.idForLevel(&level)},
      {"unit", "inch"},
      {"regions", set},
      {"columns_affected", automationColumnsExposing(document, level)},
      {"undo", "none"}};
}

QJsonValue analyze(Context& context, const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  validateAutomationRig(*document.scene);
  return submitTrackerAnalysis(context, document, params);
}

const TrackerProposal& proposalAt(const TrackerJobView& view, int hook,
                                  int row) {
  for (const TrackerProposal& proposal : view.proposals)
    if (proposal.hookNumber == hook && proposal.row == row) return proposal;
  throw Error("invalid_params",
              "The job has no proposal for this hook and row.",
              {{"reason", "no_proposal"}, {"hook_number", hook}, {"row", row}});
}

struct Selection final {
  std::map<int, std::vector<AutomationTrackedKey>> keys;
  std::map<int, TFrameId> rows;
};

// TA-9: the selected proposals, all checked before anything changes.
Selection selected(const TrackerJobView& view, const QJsonArray& selections) {
  Selection result;
  for (const QJsonValue& value : selections) {
    const QJsonObject selection = value.toObject();
    const int hook              = selection.value("hook_number").toInt();
    if (result.keys.count(hook))
      throw Error("invalid_params",
                  "Each hook_number appears at most once in selections.",
                  {{"hook_number", hook}});
    std::vector<AutomationTrackedKey>& keys = result.keys[hook];
    for (const QJsonValue& entry : selection.value("rows").toArray()) {
      const int row                   = entry.toInt();
      const TrackerProposal& proposal = proposalAt(view, hook, row);
      for (const AutomationTrackedKey& key : keys)
        if (key.frame == proposal.frame)
          throw Error("invalid_params", "Each row appears at most once.",
                      {{"hook_number", hook}, {"row", row}});
      if (proposal.state == "lost")
        throw Error(
            "unsupported_target", "A lost target has no position to apply.",
            {{"reason", "lost_target"}, {"hook_number", hook}, {"row", row}});
      keys.push_back({proposal.frame, proposal.position});
      result.rows[row] = proposal.frame;
    }
  }
  return result;
}

// The selected rows' drawings must still be the ones the job read.
void requireUnchangedSources(const TrackerJobView& view, TXshSimpleLevel& level,
                             const Selection& selection) {
  QJsonArray changed;
  for (const auto& [row, frame] : selection.rows) {
    const auto recorded = view.rowDigests.find(row);
    if (!level.isFid(frame) || recorded == view.rowDigests.end() ||
        drawingContentDigest(level.getFrame(frame, false)) != recorded->second)
      changed.append(row);
  }
  if (!changed.isEmpty())
    throw Error("stale_target",
                "A tracked drawing changed after the analysis; analyze again.",
                {{"reason", "source_changed"}, {"rows", changed}});
}

QJsonValue apply(Context& context, const QJsonObject& params) {
  Document& document        = trackerDocument(context, params);
  const QString jobId       = requiredString(params, "job_id");
  const TrackerJobView view = trackerJobView(context, jobId);
  if (!view.usable)
    throw Error("result_unavailable",
                "The job has not finished, or failed; poll job.status.",
                {{"status", view.status}});
  if (view.documentId != document.id)
    throw Error(
        "invalid_params", "The job analyzed another document.",
        {{"reason", "other_document"}, {"job_document_id", view.documentId}});
  if (requiredString(params, "source_digest") != view.sourceDigest)
    throw Error("stale_target",
                "source_digest is not the job's; read it from job.result.",
                {{"reason", "source_digest_mismatch"},
                 {"source_digest", view.sourceDigest}});
  TXshSimpleLevel& level = trackerLevel(document, view.levelId);
  const Selection selection =
      selected(view, params.value("selections").toArray());
  requireUnchangedSources(view, level, selection);
  const QJsonArray applied =
      applyAutomationTrackedKeys(context, document, level, selection.keys);
  return QJsonObject{
      {"document_id", document.id},
      {"revision", document.revisionText()},
      {"level_id", document.idForLevel(&level)},
      {"job_id", jobId},
      {"unit", "inch"},
      {"hooks", applied},
      {"columns_affected", automationColumnsExposing(document, level)},
      {"undo", "none"}};
}

QJsonObject regionsSetTool() {
  const QJsonObject region =
      strict({{"hook_number", integer(1, MaxHooks)},
              {"width_inch", number(0.01, 4)},
              {"height_inch", number(0.01, 4)}},
             {"hook_number", "width_inch", "height_inch"});
  return operation(
      "tracker.regions.set",
      "Replace a level's tracker regions. Each region is on a hook with "
      "keys, its tracker object id is its place in the list (0 to 29), and "
      "its size is canonicalized through the native hooks file. An empty "
      "list removes every region. No undo.",
      {{"document_id", text()},
       {"level_id", text()},
       {"regions", array(region, 0, MaxRegions)}},
      {"document_id", "level_id", "regions"}, true);
}

QJsonObject analyzeTool() {
  QJsonObject tool = operation(
      "tracker.analyze",
      "Start a job that tracks a level's tracker regions through the rows of "
      "one column with the native tracker, from start_row's hook positions. "
      "Rows must expose consecutive drawings. Read proposals with job.result; "
      "a lost target has no position.",
      {{"document_id", text()},
       {"level_id", text()},
       {"column_id", text()},
       {"start_row", integer(0, MaxRow)},
       {"end_row", integer(0, MaxRow)},
       {"threshold", number(0, 1)},
       {"sensitivity", number(0, 1000)},
       {"variable_region_size", QJsonObject{{"type", "boolean"}}}},
      {"document_id", "level_id", "column_id", "start_row", "end_row",
       "threshold", "sensitivity"},
      true);
  tool.insert("mutates_document", false);
  tool.insert("annotations", QJsonObject{{"readOnlyHint", false},
                                         {"destructiveHint", false},
                                         {"idempotentHint", true},
                                         {"openWorldHint", false}});
  return tool;
}

QJsonObject applyTool() {
  const QJsonObject selection =
      strict({{"hook_number", integer(1, MaxHooks)},
              {"rows", array(integer(0, MaxRow), 1, 1000)}},
             {"hook_number", "rows"});
  return operation(
      "tracker.apply",
      "Write selected proposals of a finished tracker job as hook A "
      "positions with the native rule (B follows A only where they were "
      "equal). Refuses lost proposals and drawings changed since the job. "
      "No undo.",
      {{"document_id", text()},
       {"job_id", text()},
       {"source_digest",
        QJsonObject{{"type", "string"}, {"pattern", "^[0-9a-f]{64}$"}}},
       {"selections", array(selection, 1, MaxRegions)}},
      {"document_id", "job_id", "source_digest", "selections"}, true);
}

}  // namespace

QJsonArray trackerOperations() {
  return {regionsSetTool(), analyzeTool(), applyTool()};
}

QJsonValue executeTracker(Context& context, const QString& method,
                          const QJsonObject& params) {
  if (method == "tracker.regions.set") return setRegions(context, params);
  if (method == "tracker.analyze") return analyze(context, params);
  if (method == "tracker.apply") return apply(context, params);
  throw Error("method_not_found", "Unknown tracker operation: " + method);
}

}  // namespace GroundzeroAutomation
