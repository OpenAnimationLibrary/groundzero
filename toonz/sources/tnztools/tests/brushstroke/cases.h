#pragma once

#ifndef BRUSHSTROKE_CASES_H
#define BRUSHSTROKE_CASES_H

#include "harness.h"

#include "tmetaimage.h"
#include "tools/inputmanager.h"

#include <functional>

namespace brushstroke {

struct Case {
  const char* name;
  std::function<void(Fixture&, Record&)> run;
};

// Replays a gesture and appends what it did to the drawings of the level and
// to the undo history.
void paint(Fixture& fixture, Record& record, const char* gesture,
           const Play& how = Play());

// A mirror replicator across the vertical line x = 3, and a line assistant
// through (-40, -10) and (40, 10).
TMetaObjectP mirrorReplicator();
TMetaObjectP lineAssistant();

void addVectorBrushCases(std::vector<Case>& cases);
void addToonzRasterBrushCases(std::vector<Case>& cases);
void addFullColorBrushCases(std::vector<Case>& cases);
void addEraserCases(std::vector<Case>& cases);

// Draws the same gestures with the vector Brush and with the exported builder
// alone, while there is no application for it to read, and requires the same
// strokes of both.
void checkVectorBuilderAlone(Fixture& fixture);
// The same for the Toonz raster and the raster Brush, and for the Normal mode
// of the three Erasers: the builder alone must leave the tool's pixels (or
// strokes).
void checkRasterBrushBuildersAlone(Fixture& fixture);
void checkEraserBuildersAlone(Fixture& fixture);
// A click, a press and release without moving, lays one dab with the Toonz
// raster Brush (pencil, blurred and MyPaint engines) and the raster Brush
// (classic and MyPaint brushes), and the dab is one undo step.
void checkRasterClickLaysOneDab(Fixture& fixture);

// Gives a recorded gesture to an input manager as a tablet does, without a
// tool: press, drags and release at the recorded times.
void feed(TInputManager& manager, const Gesture& samples);

// Runs `alone` while there is no application for a builder to read.
template <class Function>
void withoutApplication(Fixture& fixture, Function alone) {
  TTool::setApplication(nullptr);
  try {
    alone();
  } catch (...) {
    TTool::setApplication(&fixture.app);
    throw;
  }
  TTool::setApplication(&fixture.app);
}

}  // namespace brushstroke

#endif
