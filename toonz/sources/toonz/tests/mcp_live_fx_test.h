#pragma once

#include <functional>

class QMainWindow;

// The live FX domain's GUI suite (GROUNDZERO_NATIVE_UI_SUITE=mcp-live-fx):
// probes P-LF-1 to P-LF-3 and the proofs of every live.fx.* tool in the
// normal editor window. Writes <cwd>/mcp-live-fx/evidence.json and one
// three-route case per edit under <cwd>/mcp-live-fx/fx-oracle/ for
// ci-scripts/mcp_live_fx_oracle.py.
void startMcpLiveFxTest(QMainWindow* window,
                        std::function<void(int)> completed);
