#include "automation_subxsheet.h"
#include "automation_animation.h"
#include "automation_annotations.h"
#include "automation_audio.h"
#include "automation_fx.h"
#include "automation_path.h"
#include "automation_rig.h"
#include "automation_sheet_record.h"
#include "automation_storyboard.h"

#include "tdoubleparam.h"
#include "toonz/fxdag.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshnoteset.h"
#include "toonz/navigationtags.h"

#include "toonz/childstack.h"
#include "toonz/toonzscene.h"
#include "toonz/txshcell.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txsheet.h"

#include <QCryptographicHash>
#include <QHash>
#include <QJsonDocument>

#include <algorithm>

namespace GroundzeroAutomation {
namespace {

// How the first walk from the top sheet reached a sheet: its parent sheet and
// the parent's instance column.
struct Reached final {
  TXsheet* parent;
  int column;
  TXshChildLevel* level;
};

QHash<TXsheet*, Reached> firstPaths(const NestGraph& graph) {
  QHash<TXsheet*, Reached> reached;
  std::vector<TXsheet*> queue{graph.top};
  for (size_t index = 0; index < queue.size(); ++index)
    for (const NestEdge& edge : graph.edges.at(queue[index]))
      if (edge.sheet != graph.top && !reached.contains(edge.sheet)) {
        reached.insert(edge.sheet, {queue[index], edge.column, edge.level});
        queue.push_back(edge.sheet);
      }
  return reached;
}

int firstRow(TXsheet* sheet, int column, TXshLevel* level) {
  TXshLevelColumn* cells = sheet->getColumn(column)->getLevelColumn();
  int first = 0, last = -1;
  cells->getRange(first, last);
  for (int row = first; row <= last; ++row)
    if (cells->getCell(row).m_level.getPointer() == level) return row;
  return -1;
}

// Opens the native scope of one sheet along its first path and closes it on
// every exit, so the per-sheet rules see that sheet as the current one.
class AdmissionScope final {
public:
  AdmissionScope(ToonzScene& scene, const QHash<TXsheet*, Reached>& reached,
                 TXsheet* target)
      : m_stack(scene.getChildStack()) {
    std::vector<Reached> steps;
    for (TXsheet* sheet = target; reached.contains(sheet);
         sheet          = reached.value(sheet).parent)
      steps.insert(steps.begin(), reached.value(sheet));
    for (const Reached& step : steps) {
      const int row = firstRow(step.parent, step.column, step.level);
      if (row < 0 || !m_stack->openChild(row, step.column))
        throw Error("internal_error",
                    "A sub-xsheet instance cannot be opened.");
      ++m_opened;
    }
    if (scene.getXsheet() != target)
      throw Error("internal_error", "A sub-xsheet scope opened another sheet.");
  }
  ~AdmissionScope() {
    int row = 0, column = 0;
    for (; m_opened > 0; --m_opened) m_stack->closeChild(row, column);
  }
  AdmissionScope(const AdmissionScope&)            = delete;
  AdmissionScope& operator=(const AdmissionScope&) = delete;

private:
  ChildStack* m_stack;
  int m_opened = 0;
};

NestStats admittedStats(const NestGraph& graph) {
  try {
    NestStats stats = nestStats(graph);
    requireNestBounds(graph, stats, "scene_limit");
    return stats;
  } catch (const Error& error) {
    if (error.code != "cycle") throw;
    throw Error("scene_limit", "A sub-xsheet contains itself.",
                {{"reason", "containment_cycle"}});
  }
}

QString definitionDigest(const QJsonValue& value) {
  const QByteArray bytes =
      value.isObject()
          ? QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact)
          : QJsonDocument(value.toArray()).toJson(QJsonDocument::Compact);
  return QString::fromLatin1(
      QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

// A key as the saver writes it: the unit only where the file keeps one (an
// expression or file key); the native evaluator writes the current unit into
// other keys on their first evaluation, which no save carries. An expression
// or file key is saved without its value, and a file key's copy is named by
// its field and the package's own path, so only the field is compared. Units
// are compared by their API name: the stream writes the degree sign as the
// six characters \u00b0 and reads them back verbatim.
QJsonObject definitionKey(const TDoubleKeyframe& key) {
  const bool unitSaved = key.m_type == TDoubleKeyframe::Expression ||
                         key.m_type == TDoubleKeyframe::File;
  const bool file = key.m_type == TDoubleKeyframe::File;
  return {{"frame", key.m_frame},
          {"value", unitSaved ? 0.0 : key.m_value},
          {"type", int(key.m_type)},
          {"step", key.m_step},
          {"speed_in", QJsonArray{key.m_speedIn.x, key.m_speedIn.y}},
          {"speed_out", QJsonArray{key.m_speedOut.x, key.m_speedOut.y}},
          {"expression", QString::fromStdString(key.m_expressionText)},
          {"unit", unitSaved ? expressionApiUnit(key.m_unitName) : ""},
          {"file_field", file ? key.m_fileParams.m_fieldIndex : -1}};
}

// Every stage object of the current sheet: its name, parent and the keys and
// default of each channel, ordered by object id.
QJsonArray stageCurves(TXsheet* sheet) {
  TStageObjectTree* tree = sheet->getStageObjectTree();
  std::vector<std::pair<std::string, QJsonObject>> objects;
  for (int index = 0; index < tree->getStageObjectCount(); ++index) {
    TStageObject* object = tree->getStageObject(index);
    QJsonArray channels;
    for (int channel = 0; channel < TStageObject::T_ChannelCount; ++channel) {
      const TDoubleParamP curve =
          object->getParam(TStageObject::Channel(channel));
      QJsonArray keys;
      for (int at = 0; at < curve->getKeyframeCount(); ++at)
        keys.append(definitionKey(curve->getKeyframe(at)));
      channels.append(QJsonObject{{"default", curve->getDefaultValue()},
                                  {"cycle", curve->isCycleEnabled()},
                                  {"keys", keys}});
    }
    objects.push_back(
        {object->getId().toString(),
         {{"id", QString::fromStdString(object->getId().toString())},
          {"name", QString::fromStdString(object->getName())},
          {"parent", QString::fromStdString(object->getParent().toString())},
          {"handle", QString::fromStdString(object->getParentHandle())},
          {"channels", channels}}});
  }
  std::sort(objects.begin(), objects.end(),
            [](const auto& a, const auto& b) { return a.first < b.first; });
  QJsonArray result;
  for (const auto& entry : objects) result.append(entry.second);
  return result;
}

// The canonical record of the current sheet: the saver's column and camera
// sections, every stage curve, and the effect, note and tag counts.
QJsonObject currentSheetRecord(ToonzScene& scene) {
  const QJsonObject record = automationSheetRecord(scene);
  TXsheet* sheet           = scene.getXsheet();
  return {{"sheet", record.value("sheet")},
          {"cameras", record.value("cameras")},
          {"stage", stageCurves(sheet)},
          {"fx_nodes", sheet->getFxDag()->getInternalFxs()->getFxCount()},
          {"notes", sheet->getNotes()->getCount()},
          {"tags", sheet->getNavigationTags()->getCount()}};
}

}  // namespace

QString automationSheetDigest(ToonzScene& scene) {
  return definitionDigest(currentSheetRecord(scene));
}

QJsonArray automationDefinitionsRecord(ToonzScene& scene) {
  const NestGraph graph                  = nestGraph(scene);
  const QHash<TXsheet*, Reached> reached = firstPaths(graph);
  std::vector<std::pair<QString, QJsonObject>> entries;
  for (TXsheet* sheet : graph.sheets) {
    if (sheet == graph.top || !reached.contains(sheet)) continue;
    const QString name =
        QString::fromStdWString(reached.value(sheet).level->getName());
    AdmissionScope scope(scene, reached, sheet);
    entries.push_back(
        {name,
         {{"name", name},
          {"sheet_sha256", definitionDigest(currentSheetRecord(scene))}}});
  }
  std::sort(entries.begin(), entries.end(),
            [](const auto& a, const auto& b) { return a.first < b.first; });
  QJsonArray result;
  for (const auto& entry : entries) result.append(entry.second);
  return result;
}

void requireAutomationDefinitions(const QJsonObject& manifest,
                                  ToonzScene& reopened) {
  const QJsonArray actual = automationDefinitionsRecord(reopened);
  if (manifest.value("definitions").toArray() != actual)
    throw Error("invalid_package",
                "A reopened sub-xsheet differs from the published one.",
                {{"section", "definitions"}});
}

void validateAutomationSubxsheets(ToonzScene& scene) {
  if (scene.getXsheet() != scene.getTopXsheet())
    throw Error("internal_error",
                "A sheet scope is open while the scene is checked.");
  const NestGraph graph = nestGraph(scene);
  admittedStats(graph);
  const QHash<TXsheet*, Reached> reached = firstPaths(graph);
  for (TXsheet* sheet : graph.sheets) {
    if (sheet == graph.top) continue;
    if (!reached.contains(sheet))
      throw Error("unsupported_level",
                  "A sub-xsheet no instance shows cannot be saved; delete it "
                  "with subxsheet.delete or show it with "
                  "subxsheet.instance.set.",
                  {{"reason", "orphan_definition"}});
    // Every per-sheet rule of the editable profile, on this sheet.
    AdmissionScope scope(scene, reached, sheet);
    validateAutomationFxGraph(scene);
    validateAutomationPaths(scene);
    validateAutomationRig(scene);
    validateAutomationStoryboard(scene);
    validateAutomationAnnotations(scene);
    validateAutomationAudio(scene);
  }
}

}  // namespace GroundzeroAutomation
