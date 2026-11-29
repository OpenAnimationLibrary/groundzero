#pragma once

#include "automation.h"

#include "tfilepath.h"

#include <QJsonArray>
#include <QJsonObject>

#include <map>
#include <vector>

class TFx;
class TPalette;
class TXshColumn;
class TXshLevel;

namespace GroundzeroAutomation {

// Editable import of a user scene (contract w2-drafts-receipts section 6,
// amended by w2-persistence section 9). The plan classifies a read-only
// document against the editable profile in its scene host: every item the
// profile cannot hold falls into one loss kind or blocks the import, and
// nothing is decoded or written. The import job applies the same
// classification to a fresh snapshot and writes a verified package.

constexpr int ImportClassifierVersion = 1;

// One classified item: the native object the loss acts on, its handles in the
// classified document, and what the plan says about it.
struct ImportItem final {
  TXshLevel* level   = nullptr;
  TXshColumn* column = nullptr;
  TFx* fx            = nullptr;
  // A palette style (style_not_admitted) or -1.
  int style = -1;
  // The drawing an exposure names (exposure_not_admitted).
  TFrameId frame;
  QString levelId;
  QString columnId;
  QString fxId;
  QJsonArray sheetPath;
  QString name;
  QString detail;
};

// A loss kind: its effect and every item it acts on, in classification order.
struct ImportLoss final {
  QString effect;
  std::vector<ImportItem> items;
};

struct ImportPlan final {
  std::map<QString, ImportLoss> losses;
  std::vector<ImportItem> unclassified;
  // Effects reading a file that cannot become a resource (slice R2):
  // outside the read roots, missing, linked or aliased.
  std::vector<ImportItem> forbidden;
  // The first editable bound the kept content breaks, or empty.
  QString blockedLimit;
  qint64 blockedValue   = 0;
  qint64 blockedMaximum = 0;
  std::map<QString, int> conversions;
  QJsonObject estimate;
  // Per kept level with a palette: what the import does to its styles
  // (w5-vector VD palette_mapping).
  QJsonArray paletteMappings;
  // Content the editable scene holds without interpreting it, or leaves to
  // the attached source scene: unknown top-level scene tags and the tags a
  // nested loader skipped (automation_kept_opaque.h). Not a loss: nothing in
  // it is dropped, so accept_losses never names it.
  QJsonArray keptOpaque;

  bool importable() const {
    return blockedLimit.isEmpty() && unclassified.empty() && forbidden.empty();
  }
};

// Replace every palette style the editable profile refuses (outside the
// styles-v1 profile of the palette's level kind, linked to a studio palette,
// or animated through such a style) with an unlinked solid style of its main
// colour and name; returns their ids.
std::vector<int> admitImportStyles(TPalette* palette, bool vectorPalette);
// Classify a read-only document whose levels its host has loaded.
ImportPlan classifyImport(Document& document);
// "plan:" + SHA-256 of the canonical plan with every item's handles.
QString importPlanDigest(const ImportPlan& plan, const QString& fingerprint);
// The plan with names and details only, for comparing two classifications of
// the same source made through different handles.
QByteArray importPlanShape(const ImportPlan& plan);
// The plan's blocker rows with at most `limit` samples each.
QJsonArray importBlockers(const ImportPlan& plan, int limit);

// scene.import_editable in the scene host: re-checks the sources and the plan
// digest, refuses blockers and unaccepted loss kinds, then starts a
// scene_import job (automation_import_job.cpp).
QJsonValue startImportJob(Context& context, const QJsonObject& params);

QJsonArray importOperations();
QJsonValue executeImport(Context& context, const QString& method,
                         const QJsonObject& params);

#ifdef BUILD_UI_PORT_TESTS
void runAutomationImportTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
