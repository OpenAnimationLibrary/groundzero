#include "automation_subxsheet.h"
#include "automation_scene_host.h"

#include "toonz/childstack.h"
#include "toonz/levelset.h"
#include "toonz/toonzscene.h"
#include "toonz/txshcell.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txsheet.h"

#include <QSet>

namespace GroundzeroAutomation {
namespace {

// SA-1: the tools a sheet_path scopes. Rig, hook, path, FX, group and
// object.delete/.duplicate take no sheet_path (their schemas refuse it).
const QSet<QString>& scopedTools() {
  static const QSet<QString> tools{"column.create",
                                   "column.update",
                                   "column.delete",
                                   "column.move",
                                   "column.duplicate",
                                   "column.expose",
                                   "column.cells",
                                   "camera.inspect",
                                   "camera.update",
                                   "camera.list",
                                   "camera.create",
                                   "camera.duplicate",
                                   "camera.select",
                                   "camera.remove",
                                   "cells.set",
                                   "cells.clear",
                                   "cells.remove",
                                   "cells.insert",
                                   "cells.copy",
                                   "cells.retime",
                                   "column.remap.set",
                                   "timeline.retime",
                                   "cells.replace",
                                   "object.create",
                                   "object.parent",
                                   "object.rename",
                                   "animation.channels",
                                   "animation.keys",
                                   "animation.set_keys",
                                   "animation.delete_keys",
                                   "animation.move_keys",
                                   "animation.duplicate_keys",
                                   "animation.insert_breakdown",
                                   "animation.set_cycle",
                                   "animation.sample",
                                   "animation.copy_curve",
                                   "animation.retime_curve",
                                   "note.list",
                                   "note.create",
                                   "note.update",
                                   "note.delete",
                                   "annotation_column.set_text",
                                   "cell_mark.list",
                                   "cell_mark.set",
                                   "storyboard.panels",
                                   "storyboard.panel.create",
                                   "storyboard.panel.update",
                                   "storyboard.panel.delete",
                                   "expression.validate",
                                   "expression.dependencies",
                                   "expression.bake",
                                   "expression.rebind"};
  return tools;
}

// The first row of a column whose cell shows the level, or -1.
int firstRowShowing(TXshColumn* column, TXshLevel* level) {
  TXshLevelColumn* cells = column ? column->getLevelColumn() : nullptr;
  int first = 0, last = -1;
  if (!cells || !cells->getRange(first, last)) return -1;
  for (int row = first; row <= last; ++row)
    if (cells->getCell(row).m_level.getPointer() == level) return row;
  return -1;
}

int scopeColumnIndex(TXsheet* sheet, TXshColumn* column) {
  for (int index = 0; index < sheet->getColumnCount(); ++index)
    if (sheet->getColumn(index) == column) return index;
  return -1;
}

[[noreturn]] void notAnInstance(const QJsonArray& path, int step) {
  throw Error("invalid_handle",
              "The sheet_path does not name an instance of this scene.",
              {{"sheet_path", path}, {"step", step}});
}

}  // namespace

bool isSheetScoped(const QString& method) {
  return scopedTools().contains(method);
}

int instanceColumns(ToonzScene& scene, TXshLevel* definition) {
  QVector<TXsheet*> sheets{scene.getTopXsheet()};
  const TLevelSet* cast = scene.getLevelSet();
  for (int index = 0; index < cast->getLevelCount(); ++index)
    if (TXshChildLevel* child = cast->getLevel(index)->getChildLevel())
      if (child->getXsheet() && !sheets.contains(child->getXsheet()))
        sheets.append(child->getXsheet());
  int count = 0;
  for (TXsheet* sheet : sheets)
    for (int index = 0; index < sheet->getColumnCount(); ++index)
      if (TXshColumn* column = sheet->getColumn(index))
        if (firstRowShowing(column, definition) >= 0) ++count;
  return count;
}

SheetScope::SheetScope(Context& context, const QString& method,
                       const QJsonObject& params) {
  if (!isSheetScoped(method)) return;
  const QString documentId = params.value("document_id").toString();
  if (documentId.isEmpty()) return;
  Document& document = context.document(documentId);
  if (!document.scene) return;
  m_scoped = true;
  m_scene  = document.scene.get();
  m_path   = params.value("sheet_path").toArray();
  if (m_scene->getXsheet() != m_scene->getTopXsheet())
    throw Error("internal_error",
                "A sheet scope outlived its request; the worker must restart.");
  try {
    openSteps(document);
  } catch (...) {
    closeSteps();
    throw;
  }
}

void SheetScope::openSteps(Document& document) {
  ChildStack* stack = m_scene->getChildStack();
  for (int step = 0; step < m_path.size(); ++step) {
    const QJsonObject entry = m_path.at(step).toObject();
    TXsheet* sheet          = m_scene->getXsheet();
    TXshColumn* column =
        document.columns.value(entry.value("column_id").toString());
    TXshLevel* level =
        document.levels.value(entry.value("level_id").toString());
    const int index = column ? scopeColumnIndex(sheet, column) : -1;
    const int row   = index >= 0 && level && level->getChildLevel()
                          ? firstRowShowing(column, level)
                          : -1;
    if (row < 0) notAnInstance(m_path, step);
    if (!stack->openChild(row, index)) notAnInstance(m_path, step);
    ++m_opened;
    if (m_scene->getXsheet() != level->getChildLevel()->getXsheet())
      throw Error("internal_error",
                  "The native scope did not open the requested sheet.",
                  {{"sheet_path", m_path}, {"step", step}});
    m_definition = level;
  }
  if (m_definition) {
    m_definitionId = document.idForLevel(m_definition);
    m_instances    = instanceColumns(*m_scene, m_definition);
  }
}

void SheetScope::closeSteps() {
  if (!m_scene) return;
  ChildStack* stack = m_scene->getChildStack();
  int row = 0, column = 0;
  for (; m_opened > 0; --m_opened) stack->closeChild(row, column);
}

SheetScope::~SheetScope() { closeSteps(); }

QJsonObject SheetScope::scopeRecord() const {
  return {{"sheet_path", m_path},
          {"definition_level_id",
           m_definition ? QJsonValue(m_definitionId) : QJsonValue()},
          {"instance_columns", m_instances},
          {"shared", m_instances > 1}};
}

QJsonValue SheetScope::annotate(const QJsonValue& result,
                                const QJsonObject& descriptor) const {
  const bool readOnly =
      descriptor.value("annotations").toObject().value("readOnlyHint").toBool();
  if (!m_scoped || readOnly || !result.isObject()) return result;
  QJsonObject annotated = result.toObject();
  annotated.insert("scope", scopeRecord());
  return annotated;
}

}  // namespace GroundzeroAutomation
