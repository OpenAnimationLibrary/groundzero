#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include "tdoubleparam.h"
#include "timage.h"

#include <vector>

class TFrameId;
class ToonzScene;
class TStageObject;
class TXshColumn;
class TXshSimpleLevel;

namespace GroundzeroAutomation {
class Context;
struct AnimationKeyEdit;
struct Document;

// Render a fixed Plastic rig in memory through the render jobs' path
// (MovieRenderer started on the application thread): a 32 by 32 raster bar,
// its mesh and a two-vertex skeleton whose child vertex turns 60 degrees at
// frame 1. Contract w6-deformers PA-2, the in-worker form of probe P11.
//
// Args:
//   context: Worker whose scratch directory receives the two frames.
// Returns:
//   Empty when frame 0 shows the bar where it rests and frame 1 shows it
//   bent; else the reason: render_failed, cleared_tile (no pixels, as the
//   native code leaves a tile without a surface) or undeformed.
QString runPlasticRenderCheck(Context& context);

// Whether a row of `scene`'s sheets reaches a PlasticDeformerFx: a level
// column whose parent is a mesh column with a Plastic deformation, a mesh
// cell at the row and a parent handle that is not a hook (scenefx.cpp). Rows
// of the top sheet are checked one by one; a nested sheet holding such a rig
// counts at every row, since its rows depend on the instance's cells.
//
// Args:
//   scene: The scene a render plan names.
//   start: First top-sheet row.
//   end: Last top-sheet row (inclusive).
bool automationRowsUsePlastic(ToonzScene& scene, int start, int end);

// A double as the scene writer keeps it by default: six significant digits,
// and zero for magnitudes below 1e-8 (tstream.cpp). Vertex animation curves
// are saved this way, so the worker stores their keys rounded and a saved and
// reopened scene equals the document. Mesh files and skeleton vertex rest
// positions keep every digit (W6D-4) and are not rounded.
double automationStoredDouble(double value);
// Native stage units (a skeleton coordinate, a vertex distance) in inches to
// 1e-6: the native value over Stage::inch, as the tools report them.
double automationPlasticInches(double native);

// PA-6 admission of a mesh level: at most 4096 drawings, each a mesh image
// with a positive DPI and 1 to 64 meshes of 3 to 4096 vertices and 1 to 8192
// triangles, finite coordinates, valid vertex indices and rigidity exactly 1
// or 10000.
//
// Throws:
//   Error: unsupported_level for anything else.
void validateAutomationMeshLevel(TXshSimpleLevel* level);
// The C0-style content digest of a mesh drawing: SHA-256 of its canonical
// record (DPI, each mesh's vertices with rigidity and its triangles).
QString automationMeshDigest(const TImageP& image);
// The bytes a mesh drawing holds, for the asset accounting: 24 per vertex
// (position and rigidity) and 12 per triangle.
qint64 automationMeshBytes(const TImageP& image);
// PA-6 admission of the scene's mesh columns: mesh columns hold only mesh
// cells and mesh cells sit only in mesh columns; a Plastic deformation sits
// only on a mesh column, whose cycle option is off and whose level-column
// children have no hook parent handle.
//
// Throws:
//   Error: unsupported_column or unsupported_target with details.reason.
void validateAutomationPlastic(ToonzScene& scene);

// The Plastic tools of the deformers toolset (contract w6-deformers R6).
QJsonArray plasticOperations();
// Execute a Plastic tool after dispatcher validation.
//
// Args:
//   context: Worker document registry and mutation-outcome tracking.
//   method: One of the tools of plasticOperations().
//   params: Strict-schema arguments with the document's current revision.
// Returns:
//   The tool's bounded result.
// Throws:
//   Error: revision_conflict, invalid_handle, unsupported_target,
//   unsupported_level, render_unavailable, resource_limit, locked and the
//   tools' own refusals, all before any change.
QJsonValue executePlastic(Context& context, const QString& method,
                          const QJsonObject& params);

// PA-6 admission of a stage object's Plastic deformation (called for every
// object by validateAutomationRig): skeletons of 1 to 256 packed vertices
// with vertex 0 the root, parents before children, unique names and
// numbers; at most 64 skeletons with ids from 1; Skeleton Id values naming
// attached skeletons; no orphan vertex animation; one hook number per name.
//
// Throws:
//   Error: unsupported_target with details.reason.
void validateAutomationPlasticObject(TStageObject& object);
// The skeleton tools, defined in automation_plastic_skeleton.cpp; the
// dispatch falls through to the mesh tools.
void addPlasticSkeletonTools(QJsonArray& catalog);
QJsonValue executePlasticSkeleton(Context& context, const QString& method,
                                  const QJsonObject& params);

// The mesh tools, defined in automation_plastic_mesh.cpp.
void addPlasticMeshTools(QJsonArray& catalog);
QJsonValue executePlasticMesh(Context& context, const QString& method,
                              const QJsonObject& params);
// Whether a column shows a drawing of a level at some row.
bool automationColumnShows(TXshColumn* column, TXshSimpleLevel* level,
                           const TFrameId& fid);


// One Plastic animation curve of a mesh column (contract w6-deformers PA-8):
// a vertex name's vertex_angle (degree), vertex_distance (inch) or vertex_so
// (scalar), or the column's plastic_skeleton_id (constant keys naming
// attached skeletons).
struct AutomationPlasticCurve final {
  TStageObject* object = nullptr;
  TDoubleParam* curve  = nullptr;
  QString channel;
  QString unit;
  // The vertex name; empty for plastic_skeleton_id.
  QString vertex;
  // vertex_distance: its native values are stage units (the fxLength
  // measure), Stage::inch per inch, as skeleton coordinates are.
  bool inches = false;
};

// Whether a column handle names a mesh column of the document.
bool automationIsMeshColumn(Document& document, const QJsonObject& params);
// The Plastic curves of the mesh column `column_id` names: with
// plastic_vertex that vertex name's three channels, else plastic_skeleton_id
// and the three channels of every vertex name.
//
// Throws:
//   Error: unsupported_target (no Plastic deformation), unsupported_channel
//   (a vertex name the deformation lacks), resource_limit (more than
//   `maxChannels`).
std::vector<AutomationPlasticCurve> automationPlasticCurves(
    Document& document, const QJsonObject& params, int maxChannels);
// A private copy of the curve in the caller's unit: for vertex_distance,
// values and speed handles in inches to 1e-6 (automationPlasticInches).
//
// Throws:
//   Error: unsupported_interpolation for an expression, similar-shape or file
//   key on a converted curve.
TDoubleParamP automationPlasticShown(const AutomationPlasticCurve& curve);
// Checks an edit planned on the shown curve: on plastic_skeleton_id every
// key constant with an attached skeleton id, and the default value when no
// key is left.
//
// Throws:
//   Error: invalid_argument with details.reason skeleton_id_value or
//   constant_keys.
void automationRequirePlasticEdit(const AutomationPlasticCurve& curve,
                                  const TDoubleParam& shown,
                                  const AnimationKeyEdit& edit);
// Writes an edit planned on the shown curve to the native curve in native
// units (vertex_distance: in the scene writer's precision) and drops the
// rig's cached deformation.
void automationApplyPlasticEdit(const AutomationPlasticCurve& curve,
                                const AnimationKeyEdit& edit);

}  // namespace GroundzeroAutomation
