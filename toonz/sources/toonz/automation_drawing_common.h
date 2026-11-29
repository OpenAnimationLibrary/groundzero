#pragma once

#include "automation.h"
#include "automation_drawing.h"
#include "automation_vector_regions.h"
#include "tfilepath.h"
#include "tpixel.h"
#include "tvectorimage.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <map>

class TPalette;
class TStroke;
class TThickPoint;
class TXshSimpleLevel;

namespace GroundzeroAutomation {

/// Helpers shared by the drawing, renumber, vector, palette and raster tool
/// files.
///
/// Each of those files defines its own catalog and handlers inside this
/// namespace and registers them from drawingOperations() and executeDrawing()
/// in automation_drawing.cpp.
namespace DrawingCommon {

constexpr int kMaxPixels         = 16777216;
constexpr int kMaxPatch          = 16384;
constexpr int kMaxStrokes        = 4096;
constexpr int kMaxPoints         = 1025;
constexpr int kMaxStyles         = 4096;
constexpr int kMaxPages          = 128;
constexpr int kMaxVectorFrame    = 65535;
constexpr double kMaxCoordinate  = 32768.0;
constexpr double kMaxThickness   = 255.0;
constexpr int kMaxTransformEdges = 65536;

using DrawingHandler = QJsonObject (*)(Context&, Document&, const QJsonObject&);
using DrawingHandlers = std::map<QString, DrawingHandler>;

[[noreturn]] void invalid(const QString& message);
void keys(const QJsonObject& object, const QStringList& allowed);
double number(const QJsonObject& object, const QString& key, double minimum,
              double maximum);
int integer(const QJsonObject& object, const QString& key, int minimum,
            int maximum);
bool boolean(const QJsonObject& object, const QString& key,
             bool fallback = false);
QJsonArray array(const QJsonObject& object, const QString& key, int minimum,
                 int maximum);

TFrameId frameId(const QJsonObject& params, const QString& key = "drawing_id");
void validateFrameNumber(TXshSimpleLevel* level, const TFrameId& frame);
QJsonObject frameJson(const TFrameId& frame);
TXshSimpleLevel* simpleLevel(Document& document, const QJsonObject& params);
TImageP imageFor(TXshSimpleLevel* level, const TFrameId& frame);
void sharing(const QJsonObject& params);
TPalette* paletteFor(TXshSimpleLevel* level, bool write = false);
int styleId(const QJsonObject& params, TPalette* palette,
            const QString& key = "style_id");
/// A style a drawing write may attach to a stroke or region: it must also be
/// on a palette page. A removed style keeps its slot but is unpaged, and a
/// level that uses it is refused at save (M46).
int pagedStyleId(const QJsonObject& params, TPalette* palette,
                 const QString& key = "style_id");
QString imageFormat(const TImageP& image);
QJsonObject imageSummary(TXshSimpleLevel* level, const TFrameId& frame);
/// Put a drawing into its level as the document's new content. A vector
/// drawing is first made canonical (VectorBase::canonicalVector), so the
/// document always equals what its saved file reopens to; a refusal there
/// changes nothing. A raster drawing is stored exactly as it is (AM-VW-1-7).
void publish(Context& context, TXshSimpleLevel* level, const TFrameId& frame,
             const TImageP& image);
/// Put a drawing the caller already made canonical into its level.
void publish(Context& context, TXshSimpleLevel* level, const TFrameId& frame,
             const VectorBase::CanonicalVector& canonical);
void rasterDimensions(int width, int height);
void compatibleRaster(TXshSimpleLevel* level, const TDimension& size,
                      double dpi);
void initializeRaster(Context& context, TXshSimpleLevel* level,
                      const TDimension& size, double dpi);
TVectorImageP vectorFor(TXshSimpleLevel* level, const TFrameId& frame);
TPixel32 color(const QJsonObject& params, bool premultiplied);
QJsonObject colorJson(const TPixel32& pixel);

QJsonObject typed(const QString& type);
QJsonObject range(int minimum, int maximum);
QJsonObject choice(const QStringList& values);
QJsonObject drawingIdentity(int maximum = 999999);
QJsonObject target(bool drawing = true);
QJsonObject rgbaSchema();
QJsonObject boundedArray(const QJsonObject& items, int minimum, int maximum);

/// Check a native point against the admitted PLI range; defined with the vector
/// edit tools.
void validateNativePoint(const TThickPoint& point);
/// Check a native stroke's control points and style; defined with the vector
/// edit tools.
void validateNativeStroke(const TStroke& stroke, TPalette* palette);
/// The painted topology of a drawing as sorted signatures; defined with the
/// transform tool.
QJsonArray vectorTopology(const TVectorImageP& vector, const TAffine& affine,
                          bool nativeIds = false);
/// Compare a stroke with its transformed copy; defined with the transform tool.
bool verifyStrokeTransform(const TStroke& before, const TStroke& after,
                           const TAffine& affine, double thicknessScale);
/// Check a palette against the persistence profile; defined with the palette
/// tools.
void validatePaletteProfile(TPalette* palette, int maximumFrame);

void renumberCatalog(QJsonArray& tools);
void vectorEditCatalog(QJsonArray& tools);
void vectorFillCatalog(QJsonArray& tools);
void vectorTransformCatalog(QJsonArray& tools);
void vectorGroupCatalog(QJsonArray& tools);
void paletteCatalog(QJsonArray& tools);
void palettePageCatalog(QJsonArray& tools);
void paletteStyleCatalog(QJsonArray& tools);
void rasterCatalog(QJsonArray& tools);

void addRenumberHandlers(DrawingHandlers& handlers);
void addVectorEditHandlers(DrawingHandlers& handlers);
void addVectorFillHandlers(DrawingHandlers& handlers);
void addVectorTransformHandlers(DrawingHandlers& handlers);
void addVectorGroupHandlers(DrawingHandlers& handlers);
void addVectorSelectionHandlers(DrawingHandlers& handlers);
void addPaletteHandlers(DrawingHandlers& handlers);
void addRasterHandlers(DrawingHandlers& handlers);

}  // namespace DrawingCommon
}  // namespace GroundzeroAutomation
