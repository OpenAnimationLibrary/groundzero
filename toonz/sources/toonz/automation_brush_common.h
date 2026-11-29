#pragma once

#include "automation.h"
#include "automation_brush_engine.h"

#include "timage.h"
#include "traster.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <vector>

class TPalette;
class TXshSimpleLevel;

namespace GroundzeroAutomation {

/// What the brushes toolset's tools share: schema pieces, request parsing,
/// digests and the measure of a raster change. The tools themselves are in
/// automation_brush.cpp (stroke, preview), automation_brush_erase.cpp and
/// automation_brush_range.cpp.
namespace BrushTool {

using Handler = QJsonObject (*)(Context&, Document&, const QJsonObject&);

QJsonObject numberRange(double minimum, double maximum);
QJsonObject strictObject(const QJsonObject& properties,
                         const QStringList& required);
/// A {min, max} pair of numbers, or of integers.
QJsonObject minMax(double minimum, double maximum, bool integers = false);
QJsonObject fittingSchema();
/// Gesture samples {x, y, t_ms}, with optional pressure.
QJsonObject samplesSchema(bool pressure);
/// A closed polygon of 3 to 1024 points {x, y}.
QJsonObject polygonSchema();
QJsonObject selectiveStyleSchema();

QString jsonDigest(const QJsonObject& object);
/// The request without its document, revision, operation and dry_run.
QString inputsDigest(QJsonObject params);
/// The engine and the build it ran in: what a determinism claim is about.
QString engineVersion(const QString& engine);

/// Throws: Error stale_revision unless expected_revision is current.
void requireRevision(const Document& document, const QJsonObject& params);
/// Throws: Error unsupported_type with the engine and the drawing's format
/// unless the engine paints that format.
void requireEngineFormat(const QString& engine, const QString& format);

/// The samples of a gesture; times never decrease, and with
/// `pressureInput` "samples" every sample has pressure, with "none" none.
BrushEngine::Gesture parseGesture(const QJsonArray& values,
                                  const QString& pressureInput);
/// Refuse a gesture whose path at the segmentation `step` would pass the
/// generated point budget, before any engine runs.
void preflightPoints(const BrushEngine::Gesture& gesture, double step,
                     int multiplier);
/// The polygon of an area erase: finite points, three of them distinct.
std::vector<TPointD> parsePolygon(const QJsonArray& values);
/// 0 for null (every style), else a style of `palette`.
int selectiveStyle(const QJsonValue& value, TPalette* palette);
/// Refuse a style a brush stroke would draw with when it is not on a palette
/// page: a removed style keeps its slot but is unpaged, and a level that uses
/// it is refused at save (M46, W8-16). Selective erasing may still name such a
/// style, which is how a stroke that already carries it is cleaned up.
void requirePagedStyle(TPalette* palette, int styleId);

/// What a raster engine changed: the bounding rectangle of the pixels that
/// differ, their count, and whether the savebox moved.
struct RasterChange final {
  TRect rect;
  qint64 pixels       = 0;
  bool saveboxChanged = false;
  QString digest;  //!< of the changed rectangle's pixels after the change
  bool changed() const { return pixels > 0 || saveboxChanged; }
};
RasterChange rasterChange(const TImageP& before, const TImageP& after);
/// {changed_rect, changed_pixels, engine_version}.
QJsonObject rasterJson(const RasterChange& change, const QString& engine);
QString rasterOutputDigest(const QString& engine, const RasterChange& change);

/// The vector bounds a published drawing must keep (strokes, control points,
/// PLI radii of the strokes with `ids`).
void requireVectorBounds(const TVectorImage& image, const std::vector<int>& ids,
                         TPalette* palette);
double cameraDpi(Document& document);

/// The vector engine's settings object; without `selection`, as
/// brush.stroke.range takes it, no paint_selection and no selection_id.
QJsonObject vectorBrushSchema(bool selection);
/// The vector engine's settings of a checked settings object.
///
/// Throws:
///   Error: unsupported_style for an absent style or one that cannot draw
///   or fill as the paint mode needs; invalid_params for size.min above
///   size.max or a paint mode without width.
BrushEngine::VectorSettings vectorSettings(const QJsonObject& brush,
                                           TPalette* palette, double cameraDpi);

/// The assistance of a stroke: off, or inline replicators and assistants
/// (slice B4) in the samples' coordinate space.
QJsonObject assistanceSchema();
struct InlineAssistance final {
  BrushEngine::Assistance engine;
  QJsonObject reported;  //!< {mode, multiplier, fingerprint}
};
/// Build the frozen assistance of a stroke; `imageToTrack` maps the samples'
/// coordinate space to the engine's track coordinates.
///
/// Throws:
///   Error: the refusals of Meta::buildObject, with details.object the
///   object's index (unsupported_kind for the jitter replicator, invalid_params
///   for an unknown point or field, a wrong type or a value out of its native
///   range, unsupported_geometry for coincident defining points);
///   invalid_params for a magnetism field; resource_limit past the
///   replication multiplier 32, 8 replicators or 16 assistants.
InlineAssistance parseAssistance(const QJsonObject& spec,
                                 const TAffine& imageToTrack);

void eraseCatalog(QJsonArray& tools);
void rangeCatalog(QJsonArray& tools);
QJsonObject brushStrokeRange(Context& context, Document& document,
                             const QJsonObject& params);
QJsonObject brushErase(Context& context, Document& document,
                       const QJsonObject& params);

}  // namespace BrushTool
}  // namespace GroundzeroAutomation
