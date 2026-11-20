#include "tests/mcp_live_sheet_test.h"

// Slice S4 of the W4 live sheet contract fills this in: its proofs (one
// entry, stale rejection, agent undo, scene switch, reopen, modal, busy,
// shutdown, the same edit three ways, retry, notifications, preferences) on
// the sheet fixture (tests/mcp_live_sheet_fixture.h).
void runNativeLiveSettingsTests() {}

LivePhases liveSettingsPhases() { return {}; }
