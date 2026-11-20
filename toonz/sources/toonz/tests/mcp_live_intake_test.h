#pragma once

#include <QString>

// The live intake domain in the real editor (contract w4-live-fx, LI1 and
// LI2): level settings through live.level.settings.set and the Level
// Settings popup, and the editor's own Load path with every policy explicit.
// Writes three-route oracle cases under `folder`/intake-oracle for
// ci-scripts/mcp_live_intake_oracle.py and probe evidence to
// `folder`/intake-probes.json. Resets nothing; the caller resets the scene.
void runNativeLiveIntakeTests(const QString& folder);
