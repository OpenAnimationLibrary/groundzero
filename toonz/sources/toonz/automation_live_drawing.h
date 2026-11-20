#pragma once

// The live drawing domain (contract w5-live-drawing, W5 item 21 and slice
// NG-4 of w5-nested-groups): brush strokes, fills, raster patches, palette
// style edits and nested-group writes in the open editor, each one undo step.

#include "automation.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace GroundzeroAutomation {
namespace Live {

class SceneState;

// The live drawing limits (contract section 7), stated in the tool
// descriptions and named by their refusals (details.limit).
constexpr int MaxLiveVectorStrokes = 16;
constexpr int MaxLiveVectorPoints  = 256;
constexpr int MaxLiveSamples       = 32;
constexpr int MaxLiveFillTargets   = 8;
constexpr int MaxLiveRasterPixels  = 2097152;
constexpr int MaxLivePatchPixels   = 4096;

// Every live drawing tool descriptor: the detached tool's input without
// document_id and expected_revision, with the live write fields (R-T2) and
// the live limits. Needs no GUI.
QJsonArray liveDrawingOperations();
// The detached tool a live drawing tool is named after, or empty.
QString detachedDrawingTool(const QString& method);
// The drawing domain's busy reasons now (D-LD-6): pointer_held while a widget
// holds the mouse.
QStringList drawingBusyReasons();
// GUI thread, inside the service's commit interval: admit and run one live
// drawing write. Throws Error like every live write.
QJsonObject runDrawingTool(SceneState& state, const QString& method,
                           const QJsonObject& params);

}  // namespace Live
}  // namespace GroundzeroAutomation
