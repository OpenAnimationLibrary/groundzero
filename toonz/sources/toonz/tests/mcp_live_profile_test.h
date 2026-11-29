#pragma once

// Run inside the native live fixture after it prepares its scene. Adds W6
// content to the root scene (amendment AM-LC-2: sub-xsheet, time remap,
// expression keys, offset layer, published channel, hook, pose); the caller
// resets the scene afterwards.
void runNativeLiveProfileTests();
