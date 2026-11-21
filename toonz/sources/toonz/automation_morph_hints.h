#pragma once

#include "tfilepath.h"
#include "tinbetween.h"
#include "tvectorimage.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

class ToonzScene;
class TXshSimpleLevel;

namespace GroundzeroAutomation {
class Context;

// inbetween.hints.list and inbetween.hints.set (contract drawing-tools I2
// with w6-inbetween IA-9): the morph hints a vector level keeps in the scene
// (level attribute morphHintsV1, include/toonz/morphhints.h), which the
// editor's Inbetween dialog reads.
QJsonArray morphHintOperations();
QJsonValue executeMorphHints(Context& context, const QString& method,
                             const QJsonObject& params);

// The saved hints of one drawing pair, resolved against the two drawings and
// turned to that pair's orientation, as the editor's dialog reads them
// (strokeselection.cpp getInbetweenStrokePairs, getInbetweenZoneHints).
struct SavedMorphHints final {
  TInbetween::StrokeCorrespondence pairs;
  std::vector<TInbetween::ZoneHint> zones;
  // The records used, oriented to the pair, for the review digest.
  QJsonArray records;
};

// Throws:
//   Error: unsupported_type (cause undecodable_hints) when the level's hints
//   do not decode; stale_target (reason saved_hint_unresolved, with the
//   record index) when a record of the pair does not resolve to exactly one
//   stroke of each drawing, where the editor would skip it.
SavedMorphHints savedMorphHints(TXshSimpleLevel& level, const TFrameId& first,
                                const TFrameId& last,
                                const TVectorImageP& firstImage,
                                const TVectorImageP& lastImage);

// Admit the morph hints of a scene's levels: at most 2 MiB of text per
// level. Text that does not decode is admitted and kept as it is
// (inbetween.hints.list reports it; nothing rewrites it).
void validateAutomationMorphHints(ToonzScene& scene);

#ifdef BUILD_UI_PORT_TESTS
void runAutomationMorphHintTests(Context& context);
#endif

}  // namespace GroundzeroAutomation
