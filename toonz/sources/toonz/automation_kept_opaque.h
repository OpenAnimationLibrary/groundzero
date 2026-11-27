#pragma once

#include "automation.h"

#include <QJsonArray>
#include <QString>

class ToonzScene;

namespace GroundzeroAutomation {

// Scene content the worker does not interpret but never drops (W7CL-52,
// W8-23): top-level scene tags this version of the editor does not know, which
// the scene holds verbatim and every save writes back, and tags a native
// loader skipped below the top level, which only the source file holds. An
// imported document keeps that file as its source copy.
//
// Each item is {kind, name, kept_in, bytes}: kind scene_tag or nested_tag;
// name the tag, or its path from the root tag; kept_in scene, source_copy or
// source_file; bytes the verbatim size of a kept scene tag, else null.

// The top-level tags the scene keeps (kept_in scene).
QJsonArray keptOpaqueSceneTags(const ToonzScene& scene);

// The tags a native loader skipped while the scene file was read, kept_in
// `keptIn` (source_copy for an import, source_file for a read-only document).
QJsonArray keptOpaqueNestedTags(const ToonzScene& scene, const QString& keptIn);

// Everything a document keeps opaque: its scene's tags, then the nested tags
// an import recorded, or the ones its read-only scene skipped.
QJsonArray keptOpaqueItems(const Document& document);

// SHA-256 of the scene's kept top-level tags (names, attributes, contents, in
// order), or an empty string when it keeps none: a package records it and its
// reopened scene must match.
QString opaqueSceneDigest(const ToonzScene& scene);

}  // namespace GroundzeroAutomation
