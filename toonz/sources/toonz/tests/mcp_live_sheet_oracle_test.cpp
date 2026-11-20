#include "tests/mcp_live_sheet_test.h"

#include <QJsonObject>

#include "tests/mcp_live_sheet_fixture.h"

// S1's three-way baseline: the sheet fixture saved by the editor before any
// edit must equal the same scene opened, imported as editable and saved by
// the detached worker (ci-scripts/mcp_live_sheet_oracle.py). Every domain
// case compares an edit against this round trip, so it has to hold first.
void runNativeLiveSheetOracleTests() {
  LiveSheetTest::OracleCase identity("identity");
  identity.saveBefore();
  identity.saveRoute("live");
  identity.saveRoute("editor");
  identity.finish({}, {});
}
