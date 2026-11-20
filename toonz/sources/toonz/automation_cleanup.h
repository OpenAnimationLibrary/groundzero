#pragma once

#include "automation.h"

#include "timage.h"
#include "tgeometry.h"
#include "tpalette.h"
#include "trasterimage.h"

#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>

namespace GroundzeroAutomation {

// The longest side of a cleanup preview image.
constexpr int CleanupPreviewSide = 1024;
// The drawings a cleanup.preview job processes.
constexpr int CleanupPreviewDrawings = 4;

// ---------------------------------------------------------------- worker

// The embedded field guides as conversion.capabilities lists them: name,
// hole count and the SHA-256 they are pinned to.
QJsonArray fieldGuideCatalog();
QStringList fieldGuideNames();

// Refuse cleanup settings the schema cannot express: a camera past
// 16,777,216 pixels or outside 10 to 2400 DPI, black and colours that do not
// match the line processing, a morphological intensity without morphological
// antialias, autocenter fields of the other type.
//
// Throws:
//   Error: invalid_params with details.field, or resource_limit.
void requireCleanupSettings(const QJsonObject& settings);
// The output DPI of the settings' camera: width_px / width_inch.
double cleanupOutputDpi(const QJsonObject& settings);
// rgba8 without line processing, toonzRaster with it.
QString cleanupOutputFormat(const QJsonObject& settings);

// ---------------------------------------------------------------- helper

// Capture the job's settings in this helper's cleanup parameters: the
// embedded field guide written into the private configuration folder, the
// cleanup palette, camera and processing options. Run once per helper.
//
// Throws:
//   Error: rejected when the guide fails its digest or does not load.
void prepareCleanupHelper(const QJsonObject& settings);
// The Toonz palette of the job's cleanup palette.
TPaletteP cleanupOutputPalette();

struct CleanedDrawing final {
  // A Toonz raster drawing with line processing, else an RGBA one; for the
  // camera test view the resampled drawing.
  TImageP image;
  QImage preview;
  // cleanup_registration of the contract.
  QJsonObject registration;
  bool empty            = false;
  bool autocenterFailed = false;
};

// Clean one scan with the captured settings.
//
// Args:
//   settings: The job's cleanup settings (with view for previews).
//   source: The decoded scan; released by the native cleanup.
//   sourceDpi: The scan's DPI; never the native 65 DPI fallback.
//   first: Whether this is the job's first drawing.
//   palette: The output palette of Toonz raster drawings.
CleanedDrawing cleanDrawing(const QJsonObject& settings, TRasterImageP source,
                            const TPointD& sourceDpi, bool first,
                            TPalette* palette);

#ifdef BUILD_UI_PORT_TESTS
void runAutomationCleanupTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
