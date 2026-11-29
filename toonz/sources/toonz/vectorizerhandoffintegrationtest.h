#pragma once

class QString;

// Run in the prepared disposable native runner. Drives the convert-to-vector
// run (Vectorizer, the thread behind the Convert To Vector popup) and the
// popup's swatch task on full-color and Toonz raster levels, and checks that
// each hands its worker thread a copy of the frame and of the palette, taken on
// the GUI thread, and that the new level and its palette are written on the GUI
// thread. Also runs a script that shows an image with the script console's
// view() and goes on painting it, and checks that the flipbook shows a copy.
// Resets the fixture scene before and after; returns false with the reason in
// \p error.
bool runVectorizerHandoffIntegrationTest(QString* error);
