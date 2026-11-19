#pragma once

// Run inside the native live fixture after it prepares its scene. Adds one
// column to the scene and changes the frame and selection; the caller resets
// the scene afterwards.
void runNativeLiveSessionTests();
