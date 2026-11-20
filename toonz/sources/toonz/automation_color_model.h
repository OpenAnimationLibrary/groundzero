#pragma once

#include "automation.h"

#include "tfilepath.h"

#include <QJsonArray>
#include <QJsonObject>

class TPalette;
class TXshSimpleLevel;

namespace GroundzeroAutomation {

// Palette colour models (library-palettes slice 5): palette.color_model
// .inspect, .set, .repick and .remove.
QJsonArray colorModelOperations();
QJsonValue executeColorModel(Context& context, const QString& method,
                             const QJsonObject& params);

// Whether a palette's reference image is one the persistence profile admits:
// none, a worker-private copy `.../color-models/<sha256>.png`, or a package
// asset `$scenefolder/assets/level-<n>-color-model.png`, with no frame list.
bool colorModelAdmitted(TPalette& palette);

// The colour model entry of a level's package manifest: {sha256} of the image
// bytes, or null when the palette has none.
//
// Throws:
//   Error: asset_unavailable when the image cannot be read.
QJsonValue colorModelManifest(TXshSimpleLevel& level);

// While a level is written into a package: copies its colour model image to
// `assets/level-<index>-color-model.png` and points the palette at the copy
// through $scenefolder; the destructor restores the document's path.
class ColorModelPackageCopy final {
public:
  // Throws:
  //   Error: asset_unavailable when the image cannot be read,
  //   package_write_failed when the copy cannot be written.
  ColorModelPackageCopy(TXshSimpleLevel& level, const QString& directory,
                        int index);
  ~ColorModelPackageCopy();
  ColorModelPackageCopy(const ColorModelPackageCopy&)            = delete;
  ColorModelPackageCopy& operator=(const ColorModelPackageCopy&) = delete;

private:
  TPalette* m_palette = nullptr;
  TFilePath m_path;
};

}  // namespace GroundzeroAutomation
