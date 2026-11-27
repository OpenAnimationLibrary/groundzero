#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

class TVectorImage;

namespace GroundzeroAutomation {
class Context;
struct Document;

// The deformers toolset (contract w6-deformers R4): deformer.chain.inspect,
// deformer.weights.get, deformer.weights.set and deformer.bake. Deformer
// effects themselves are created, connected and edited with the fx.* tools.
QJsonArray deformerOperations();
// Execute a deformer tool after dispatcher validation.
//
// Args:
//   context: Worker document registry and mutation-outcome tracking.
//   method: One of the tools of deformerOperations().
//   params: Strict-schema arguments with the document's current revision.
// Returns:
//   The tool's bounded result.
// Throws:
//   Error: revision_conflict, invalid_handle, unsupported_target, locked,
//   resource_limit and the bake's plan refusals.
QJsonValue executeDeformer(Context& context, const QString& method,
                           const QJsonObject& params);

// The document a deformer tool names, at the revision the call expects.
Document& automationDeformerDocument(Context& context,
                                     const QJsonObject& params);

// The steps per native unit of a PLI file's stroke points: the writer
// (tiio_pli.cpp) stores every control point at 1/StoredPliPrecision.
constexpr double StoredPliPrecision = 128.0 * 128.0;

// Moves every control point of every stroke to the nearest PLI grid point, so
// a baked drawing renders as it will read back after a save; a point already
// on the grid is unchanged.
void roundToStoredGrid(TVectorImage& image);

// The weight painting tools, defined in automation_deformer_weights.cpp.
void addDeformerWeightTools(QJsonArray& catalog);
QJsonValue getDeformerWeights(Context& context, const QJsonObject& params);
QJsonValue setDeformerWeights(Context& context, const QJsonObject& params);

}  // namespace GroundzeroAutomation
