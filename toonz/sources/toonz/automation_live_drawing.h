#pragma once

// The live drawing domain (contract w5-live-drawing, W5 item 21 and slice
// NG-4 of w5-nested-groups): brush strokes, fills, raster patches, palette
// style edits and nested-group writes in the open editor, each one undo step.

#include "automation.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <memory>

namespace GroundzeroAutomation {
namespace Live {

class SceneState;
class DomainJob;

// The live drawing limits (contract section 7), stated in the tool
// descriptions and named by their refusals (details.limit).
constexpr int MaxLiveVectorStrokes = 4096;
constexpr int MaxLiveVectorPoints  = 32768;
constexpr int MaxLiveSamples       = 8192;
constexpr int MaxLiveFillTargets   = 128;
constexpr int MaxLiveRasterPixels  = 16777216;
constexpr int MaxLivePatchPixels   = 16384;

// Every live drawing tool descriptor: the detached tool's input without
// document_id and expected_revision, with the live write fields (R-T2) and
// the live limits. Needs no GUI.
QJsonArray liveDrawingOperations();
// The detached tool a live drawing tool is named after, or empty.
QString detachedDrawingTool(const QString& method);
// The drawing domain's busy reasons now (D-LD-6): pointer_held while a widget
// holds the mouse.
QStringList drawingBusyReasons();
// GUI thread: admit a live drawing write, check its freshness and take the
// private copy (step 1 of AM-LD-1-6); compute() and finish() follow.
std::shared_ptr<DomainJob> beginDrawingTool(SceneState& state,
                                            const QString& method,
                                            const QJsonObject& params);
// GUI thread, inside the service's commit interval: admit and run one live
// drawing write, its three steps on this thread. Throws Error like every
// live write.
QJsonObject runDrawingTool(SceneState& state, const QString& method,
                           const QJsonObject& params);

}  // namespace Live
}  // namespace GroundzeroAutomation
