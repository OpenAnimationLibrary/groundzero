#pragma once

// Run inside the native live fixture after it prepares its scene, with the
// editor's recovery mode off: the status reads, the retry is refused by name,
// and neither moves the document, its history or the recovery preferences.
void runNativeLiveRecoveryTests();
