#pragma once

#include <QString>

#include <functional>
#include <map>

class QJsonObject;

// The live sheet domain's native tests, run inside the live GUI fixture on a
// freshly reset scene. S1's own tests run first, then each domain slice's,
// each on its own reset scene. Each slice fills in only its own function, in
// its own file.
void runNativeLiveSheetTests();

void runNativeLiveCellsTests();     // tests/mcp_live_cells_test.cpp     S2
void runNativeLiveColumnsTests();   // tests/mcp_live_columns_test.cpp   S3
void runNativeLiveSettingsTests();  // tests/mcp_live_settings_test.cpp  S4
void runNativeLiveObjectsTests();   // tests/mcp_live_objects_test.cpp   S5
void runNativeLiveCameraTests();    // tests/mcp_live_camera_test.cpp    S6
void runNativeLiveCurvesTests();    // tests/mcp_live_curves_test.cpp    S7
void runNativeLiveCurvesFxTests();  // tests/mcp_live_curves_fx_test.cpp S7b

// S1's three-way baseline (tests/mcp_live_sheet_oracle_test.cpp).
void runNativeLiveSheetOracleTests();
// S1's undo classes and commit-time probe P-LS12
// (tests/mcp_live_sheet_undo_test.cpp); the probe adds its measurements.
void runNativeLiveSheetUndoTests();
void runNativeLiveSheetTimingProbe(QJsonObject& probes);

// Native phases the SDK journeys of the sheet slices ask the live fixture
// for (tools/mcp/fixtures/live-<domain>.mjs), one table per slice in its
// test file; liveSheetPhases() joins them for mcpliveintegrationtest.cpp.
using LivePhases = std::map<QString, std::function<void()>>;
LivePhases liveSheetPhases();
LivePhases liveCellsPhases();
LivePhases liveColumnsPhases();
LivePhases liveSettingsPhases();
LivePhases liveObjectsPhases();
LivePhases liveCameraPhases();
LivePhases liveCurvesPhases();
LivePhases liveCurvesFxPhases();
