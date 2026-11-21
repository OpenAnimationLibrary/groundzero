#pragma once

#include "automation.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <string>

class ToonzScene;
class TXshColumn;
class TXsheet;

namespace GroundzeroAutomation {

// The annotations toolset (contract scene-structure N1, w6-structure SA-14
// to SA-16): note.list, .create, .update, .delete, annotation_column.set_text,
// cell_mark.list, .set, .define.
QJsonArray annotationOperations();
QJsonValue executeAnnotations(Context& context, const QString& method,
                              const QJsonObject& params);

// The admission of annotation content (SA-15), called once for every sheet by
// the scene check: the sheet's notes and the scene's note colors, annotation
// frame numbers inside their level's texts, and cell marks on ids 0 to 11
// with the 12 scene definitions. invalid_params with details.reason.
void validateAutomationAnnotations(ToonzScene& scene);

// Whether a column is an annotation column (a native sound-text column).
bool isAnnotationColumn(TXshColumn* column);

// Insert an empty annotation column named `name` before `index`; it gets its
// text level with its first text (annotation_column.set_text).
void insertAutomationAnnotationColumn(TXsheet& sheet, int index,
                                      const std::string& name);

// The text runs of an annotation column over [start, start + length): rows
// sharing one cell are one run, clipped to the interval.
QJsonArray annotationTextRuns(TXshColumn* column, int start, int length);

// The input schema pieces and tool descriptors of the annotations tools.
QJsonObject annotationId();
QJsonObject annotationText(int minLength, int maxLength);
QJsonObject annotationColor();
QJsonObject annotationObject(const QJsonObject& properties,
                             const QJsonArray& required);
// A tool taking document_id and expected_revision, and sheet_path when
// `scoped`; a write also takes operation_id.
QJsonObject annotationTool(const QString& name, const QString& description,
                           QJsonObject properties, QJsonArray required,
                           bool writes, bool scoped = true);

#ifdef BUILD_UI_PORT_TESTS
void runAutomationAnnotationProbes(Context& context);
void runAutomationAnnotationTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
