#pragma once

#include "automation.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>

#include <unordered_map>
#include <vector>

class ToonzScene;
class TXsheet;
class TXshChildLevel;
class TXshLevel;

namespace GroundzeroAutomation {

constexpr int MaxDefinitions       = 64;
constexpr int MaxExpandedInstances = 4096;

// One instance column: a column of a sheet whose cells show a definition.
struct NestEdge final {
  int column;
  TXshChildLevel* level;
  TXsheet* sheet;
};

// Every sheet of a scene (the top sheet first, then each definition's sheet
// once) with its instance columns.
struct NestGraph final {
  TXsheet* top = nullptr;
  std::vector<TXsheet*> sheets;
  std::unordered_map<TXsheet*, std::vector<NestEdge>> edges;
  int definitions = 0;
};

// Section 4.4 measures, computed iteratively with memo: per sheet its
// expanded instances E(s) = sum over instance columns of 1 + E(child), its
// height (longest chain below it) and its occurrences in the expansion of the
// top sheet.
struct NestStats final {
  QHash<TXsheet*, qint64> expanded;
  QHash<TXsheet*, int> height;
  QHash<TXsheet*, qint64> occurrences;
  int depth            = 0;
  int maxHeight        = 0;
  qint64 totalExpanded = 0;
};

NestGraph nestGraph(ToonzScene& scene);
// Throws cycle when a definition contains itself.
NestStats nestStats(const NestGraph& graph);
// Definitions 64, depth 16, expanded instances 4,096; refused with `code`.
void requireNestBounds(const NestGraph& graph, const NestStats& stats,
                       const QString& code);
// The definitions an instance path from the top sheet reaches, by an
// iterative walk; a definition outside it is orphaned.
std::vector<TXshChildLevel*> reachableDefinitions(ToonzScene& scene);
// The definitions in `before` that `after` no longer holds, as level ids.
QJsonArray lostDefinitions(Document& document,
                           const std::vector<TXshChildLevel*>& before,
                           const std::vector<TXshChildLevel*>& after);
// scene.summary's nesting fields: definitions, nesting_depth (null when a
// sheet contains itself, which only a read-only scene can hold) and
// expanded_instances.
QJsonObject nestingSummary(ToonzScene& scene);
// Whether `target` is `from` or a sheet below it.
bool reaches(const NestGraph& graph, TXsheet* from, TXsheet* target);

// The editable admission of nested sheets (section 4.5), called once by
// validateAutomationScene: bounds and cycles by an iterative walk, then every
// per-sheet rule on every sub-xsheet's sheet through a native scope. A
// definition no instance shows is refused (orphan_definition).
void validateAutomationSubxsheets(ToonzScene& scene);

// The manifest's `definitions`: per sub-xsheet, by name, the SHA-256 of its
// sheet's canonical record (columns and cell runs, cameras, every stage
// curve, effect, note and tag counts). Empty for a scene without sub-xsheets.
QJsonArray automationDefinitionsRecord(ToonzScene& scene);
// Reopen check: the reopened scene's record equals the manifest's
// (invalid_package otherwise).
void requireAutomationDefinitions(const QJsonObject& manifest,
                                  ToonzScene& reopened);

// Whether a cell of the column shows the level.
bool firstShowing(TXsheet* sheet, int column, TXshLevel* level);

// The subxsheets toolset (contracts scene-structure X1, w6-structure SA-1 to
// SA-5).
QJsonArray subxsheetOperations();
QJsonValue executeSubxsheet(Context& context, const QString& method,
                            const QJsonObject& params);
// subxsheet.clone: its input properties and handler
// (automation_subxsheet_clone.cpp).
QJsonObject cloneSchemaProperties();
QJsonValue cloneDefinition(Context& context, const QJsonObject& params);
// The sub-xsheet a level handle names (unsupported_level otherwise).
TXshChildLevel* definitionOf(Document& document, const QString& id);
// Inserts an empty column at `position` and returns how many columns moved.
int insertColumnAt(TXsheet* sheet, int position);
// The parent's current camera size and resolution, as Collapse copies them.
void matchParentCamera(TXsheet* parent, TXsheet* child);
// The SHA-256 of the current sheet's canonical record, as `definitions`
// lists it for a sub-xsheet.
QString automationSheetDigest(ToonzScene& scene);
// subxsheet.export_package and subxsheet.create with a package source
// (automation_subxsheet_export.cpp).
QJsonObject exportPackageOperation(const QJsonObject& idSchema);
QJsonValue exportSubxsheetPackage(Context& context, const QJsonObject& params);
QJsonObject createFromPackage(Context& context, Document& document,
                              const QJsonObject& params, TXsheet* parent);
// The same insertion with an editable worker document as the source
// (AM-W7L-12, library.insert): a private verified copy of its scene is
// inserted, so the source document is not changed. params take name,
// parent_sheet_path, column_position, start_row and source {camera,
// level_collision}.
QJsonObject createFromDocument(Context& context, Document& document,
                               const QJsonObject& params, TXsheet* parent,
                               Document& source);
// Removes a definition from the cast and forgets every handle of its sheet
// and of the level; returns how many handles expired. The caller checks that
// no instance shows it.
int removeDefinition(Document& document, TXshChildLevel* definition);
// The definition record shared by the subxsheet tools.
QJsonObject definitionRecord(Document& document, TXshChildLevel* definition);

// True for the tools whose sheet_path the dispatcher scopes (SA-1).
bool isSheetScoped(const QString& method);

// Columns, in every sheet of the scene, whose cells show the definition.
int instanceColumns(ToonzScene& scene, TXshLevel* definition);

// The request scope of a sheet_path (D-SS-1): opens the native navigation
// scope one step at a time, checks that the current sheet is the target, and
// closes every step on every exit path, so no current sheet outlives the
// request. Tools outside isSheetScoped and documents without a loaded scene
// get no scope.
class SheetScope final {
public:
  SheetScope(Context& context, const QString& method,
             const QJsonObject& params);
  ~SheetScope();
  SheetScope(const SheetScope&)            = delete;
  SheetScope& operator=(const SheetScope&) = delete;

  // A write's result with `scope` (sheet_path, definition_level_id,
  // instance_columns, shared); a read's result unchanged.
  QJsonValue annotate(const QJsonValue& result,
                      const QJsonObject& descriptor) const;

private:
  void openSteps(Document& document);
  void closeSteps();
  QJsonObject scopeRecord() const;

  bool m_scoped       = false;
  ToonzScene* m_scene = nullptr;
  QJsonArray m_path;
  int m_opened            = 0;
  TXshLevel* m_definition = nullptr;
  QString m_definitionId;
  int m_instances = 0;
};

#ifdef BUILD_UI_PORT_TESTS
void runAutomationSubxsheetProbes(Context& context);
void runAutomationSubxsheetTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
