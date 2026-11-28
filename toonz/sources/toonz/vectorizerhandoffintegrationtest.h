#pragma once

class QString;

// Run in the prepared disposable native runner. Drives the convert-to-vector
// run (Vectorizer, the thread behind the Convert To Vector popup) and the
// popup's swatch task on full-color and Toonz raster levels, and checks that
// each hands its worker thread a copy of the frame, taken on the GUI thread,
// and that the new level is written on the GUI thread. Resets the fixture
// scene before and after; returns false with the reason in \p error.
bool runVectorizerHandoffIntegrationTest(QString* error);
