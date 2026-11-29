#pragma once

// Run inside the native live fixture after it prepares its scene. Fills the
// root scene to every declared live limit; the caller resets it afterwards.
void runNativeLiveSceneTests();
