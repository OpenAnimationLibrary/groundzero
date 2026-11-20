#pragma once

#include "automation.h"
#include "tgeometry.h"
#include "timage.h"
#include "tmetaimage.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <vector>

class TFrameId;
class TXshSimpleLevel;

namespace GroundzeroAutomation {

/// The objects of META drawings as typed data (w5-styles-raster item 20).
///
/// An object is a type name and a TVariant; its type's handler (an assistant
/// or a replicator of tnztools) reads its named points and properties from
/// that data. Nothing here needs a TTool or touches a scene.
namespace Meta {

constexpr int MaxObjects       = 64;
constexpr int MaxDrawingBytes  = 65536;
constexpr int MultiplierLimit  = 256;
constexpr double MaxCoordinate = 32768.0;

struct PointSpec final {
  QString name;
  TPointD position;
};

struct PropertySpec final {
  QString name;
  /// bool, double, int, string or enum.
  QString kind;
  QJsonValue minimum = QJsonValue::Null;
  QJsonValue maximum = QJsonValue::Null;
  QStringList items;
  QJsonValue defaultValue;
};

struct TypeSpec final {
  QString type;
  /// assistant or replicator.
  QString family;
  std::vector<PointSpec> points;
  std::vector<PropertySpec> properties;
  bool creatable = false;
  /// Empty when creatable; nondeterministic or not_in_profile otherwise.
  QString refusal;
};

/// Every assistant and replicator type the build registers, sorted by name;
/// each from a prototype made with setDefaults, as the Edit Assistants tool
/// makes a new object.
const std::vector<TypeSpec>& typeSpecs();
/// The registered type of this name, or null.
const TypeSpec* findTypeSpec(const QString& type);

/// Build one new object from a typed specification
/// {type, enabled (optional, default true), points: [{name, x, y}],
/// properties: [{name, value}]}: the type's defaults, then the given values,
/// then the type's own fixData until the data is a fixed point of the tzm
/// file's 12-digit numbers. Omitted points and properties keep the
/// defaults; every property is written into the data.
///
/// Throws:
///   Error: unsupported_kind (unknown or uncreatable type, details type and
///   refusal); invalid_params with details.reason unknown_point,
///   duplicate_point, unknown_property, duplicate_property, wrong_type,
///   out_of_range or not_integer (details name); unsupported_geometry
///   (coincident defining points, a zero-area grid or affine cell, or data
///   that does not settle).
TMetaObjectP buildObject(const QJsonObject& spec);

/// Apply an update {enabled (bool or null), points, properties} to a copy of
/// an editable object, with the checks of buildObject.
TMetaObjectP updatedObject(const TMetaObject& object,
                           const QJsonObject& update);

/// One object as assistants.inspect reports it: index, object_digest, type,
/// family, enabled, points, properties, multiplier, editable and
/// preserved_fields.
QJsonObject objectView(const TMetaObject& object, int index);

/// "sha256:" and the SHA-256 of the object's canonical record
/// (metaObjectRecord of automation_drawing_digest.h).
QString objectDigest(const TMetaObject& object);

/// Whether the worker can edit the object: a creatable type whose data is
/// typed, finite, inside its ranges and re-serializes to itself.
bool editable(const TMetaObject& object);

/// The copies the replicators of a drawing emit, chained in list order, with
/// the editor's rule: an enabled replicator that would take the product past
/// MultiplierLimit is skipped. With `refuseOverLimit` it is refused instead
/// (resource_limit, D-SR-25).
int chainMultiplier(const std::vector<TMetaObjectP>& objects,
                    bool refuseOverLimit);

/// The objects of a META drawing, in order (null entries dropped).
std::vector<TMetaObjectP> objectsOf(const TImageP& image);

/// A META drawing holding these objects.
TImageP drawingOf(const std::vector<TMetaObjectP>& objects);

/// The bytes of the drawing's objects as the tzm writer writes them.
int serializedBytes(const std::vector<TMetaObjectP>& objects);

/// Whether the level is a META level.
bool isMetaLevel(const TXshSimpleLevel* level);

/// Make the drawing canonical through its native file (canonicalDrawing) and
/// put it into the level, as DrawingCommon::publish does for vectors.
void publishDrawing(Context& context, TXshSimpleLevel* level,
                    const TFrameId& frame, const TImageP& image);

/// drawing.create, drawing.inspect and drawing.clone's description of a META
/// drawing: drawing_id, format meta, sharing, coordinate_space and
/// object_count.
QJsonObject drawingSummary(TXshSimpleLevel* level, const TFrameId& frame);

/// The persistence profile of a META level: at most 4096 drawings with ids
/// 1..999999 and lowercase suffixes, each a META drawing of at most
/// MaxObjects objects and MaxDrawingBytes bytes.
///
/// Throws:
///   Error: unsupported_drawing_id, resource_limit or unsupported_type.
void validateLevel(TXshSimpleLevel* level);

/// One copy a drawing's replicators make of a polyline: the indices of the
/// replicators that made it (empty for the original) and its points.
struct Copy final {
  std::vector<int> path;
  std::vector<TPointD> points;
};

/// One guideline an assistant offers at a sample point.
struct Guide final {
  int sample = 0;
  int object = 0;
  TPointD nearest;
  double magnetism = 0;
};

/// Apply the enabled, editable replicators of a drawing to a polyline in list
/// order with each one's own getPoints, as the editor chains them (one past
/// MultiplierLimit copies is skipped). Copy j of every point belongs to
/// copy j of the polyline.
///
/// Throws:
///   Error: resource_limit when copies times points pass `maxPoints`;
///   unsupported_geometry when a copy leaves -32768..32768.
std::vector<Copy> replicate(const std::vector<TMetaObjectP>& objects,
                            const std::vector<TPointD>& polyline,
                            int maxPoints);

/// The guidelines each enabled, editable assistant offers at each sample,
/// with the point of the guideline nearest to the sample (getGuidelines and
/// TGuideline::nearestPoint, which need no TTool).
///
/// Throws:
///   Error: resource_limit past `maxGuides` guidelines.
std::vector<Guide> guides(const std::vector<TMetaObjectP>& objects,
                          const std::vector<TPointD>& samples, int maxGuides);

/// Bounds of a .tzm file the worker did not write (D-SR-26).
constexpr int MaxFileBytes  = 4 * 1024 * 1024;
constexpr int MaxFileDepth  = 16;
constexpr int MaxFileFrames = 4096;

/// Pre-parse a .tzm file the worker did not write, before any native load
/// (D-SR-26): at most MaxFileBytes, nesting depth MaxFileDepth,
/// MaxFileFrames frames and MaxObjects objects per frame; only finite
/// numbers, no \u escapes (the native reader decodes them wrongly); type tzm
/// and version 0; every object with a type, and every object of a
/// registered type with typed, finite, in-range values (the native loader
/// would drop the whole frame otherwise). Runs in the parse helper.
///
/// Returns:
///   {frames, objects, types}.
/// Throws:
///   Error: resource_limit past a bound; rejected for anything else, with a
///   message naming the problem.
QJsonObject tzmSummary(const QByteArray& bytes);

}  // namespace Meta
}  // namespace GroundzeroAutomation
