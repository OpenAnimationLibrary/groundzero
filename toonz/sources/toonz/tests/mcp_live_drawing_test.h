#pragma once

#include <QString>

// The live drawing domain in the real editor (contract w5-live-drawing,
// slices LD0 to LD4): probes of the editor's own drawing commands, then
// each live drawing tool against its detached tool and the editor's command.
// Writes oracle cases under `folder`/drawing-oracle for
// ci-scripts/mcp_live_drawing_oracle.py and probe evidence to
// `folder`/drawing-probes.json. Resets nothing; the caller resets the scene.
void runNativeLiveDrawingTests(const QString& folder);

#include <QJsonObject>

// The live drawing limit fixture for the scene at every declared limit
// (mcp_live_scene_test.cpp, P-LD-6): "Limit vector art" (PLI, drawing 1 at
// the live stroke and point limits, a square region, style 2) and "Limit
// raster art" (RGBA8, drawing 1 of 2048 x 2048 pixels).
void addLiveDrawingLimitLevels();
class ToonzScene;
// The SDK journey's drawing levels (tools/mcp/fixtures/live-drawing.mjs):
// "Live drawing art" (PLI, drawing 1 with a square and nested groups, style
// 2) and "Live drawing paint" (RGBA8, drawing 1 of 4 x 4 pixels).
void addLiveDrawingJourneyLevels(ToonzScene* scene);
// live.brush.stroke's input on drawing 1 of `levelName` (by {"$level"}).
QJsonObject liveDrawingBrushInput(const QString& levelName, int samples);
