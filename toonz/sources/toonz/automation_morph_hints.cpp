#include "automation_morph_hints.h"
#include "automation.h"
#include "automation_drawing_common.h"
#include "automation_vector_regions.h"

#include "tstroke.h"
#include "toonz/levelset.h"
#include "toonz/morphhints.h"
#include "toonz/toonzscene.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <set>

// Morph hints (contract drawing-tools I2, w6-inbetween IA-9, D-W6I-6): the
// records the editor's Stroke Selection writes (strokeselection.cpp
// markMorphHint) and its Inbetween dialog reads. Anchors are computed on the
// canonical drawing, so a hint set here still resolves after the package is
// reopened; records that no longer resolve are reported as stale and
// records stored the other way round as reversed, where the editor skips or
// swaps them silently.
namespace GroundzeroAutomation {
using namespace DrawingCommon;
namespace {

constexpr int kMaxPairRecords = 256;

[[noreturn]] void refuseHints(const QString& message,
                              const QJsonObject& details = {}) {
  throw Error("invalid_params", message, details);
}

struct LevelHints final {
  bool decoded = true;
  QJsonArray records;
  int bytes = 0;
};

LevelHints levelHints(const TXshSimpleLevel& level) {
  LevelHints hints;
  const std::string& text = level.getMorphHints();
  hints.bytes             = int(text.size());
  hints.decoded           = MorphHints::decode(text, hints.records);
  return hints;
}

TXshSimpleLevel* vectorLevel(Document& document, const QJsonObject& params) {
  TXshSimpleLevel* level = simpleLevel(document, params);
  if (level->getType() != PLI_XSHLEVEL)
    throw Error("unsupported_type", "Morph hints belong to vector levels.");
  return level;
}

QJsonObject drawingJson(const QJsonObject& frame) {
  return {{"number", frame.value("number")}, {"suffix", frame.value("letter")}};
}

// How many strokes of `image` an anchor matches: 1 resolves it.
int matchCount(const QJsonObject& anchor, const TVectorImageP& image) {
  if (!image) return 0;
  int count = 0;
  for (UINT index = 0; index < image->getStrokeCount(); ++index)
    if (MorphHints::matches(anchor, image->getStroke(index))) ++count;
  return count;
}

// A record turned to the pair (first, last), as the editor's dialog turns
// it; `reversed` when it was stored the other way round.
QJsonObject oriented(QJsonObject record, bool& reversed) {
  reversed = true;
  for (const auto& [a, b] :
       {std::pair{"first", "last"}, std::pair{"firstFrame", "lastFrame"},
        std::pair{"firstRect", "lastRect"},
        std::pair{"firstMembers", "lastMembers"}}) {
    if (!record.contains(a) && !record.contains(b)) continue;
    const QJsonValue value = record.value(a);
    record[a]              = record.value(b);
    record[b]              = value;
  }
  return record;
}

bool forPair(const QJsonObject& record, const TFrameId& first,
             const TFrameId& last, bool& reversed) {
  const TFrameId a = MorphHints::frame(record.value("firstFrame").toObject());
  const TFrameId b = MorphHints::frame(record.value("lastFrame").toObject());
  reversed         = a == last && b == first;
  return (a == first && b == last) || reversed;
}

TVectorImageP drawingOf(TXshSimpleLevel& level, const TFrameId& frame) {
  if (!level.isFid(frame)) return TVectorImageP();
  return level.getFrame(frame, false);
}

QJsonValue rectJson(const QJsonValue& value) {
  if (!value.isArray()) return QJsonValue();
  const QJsonArray rect = value.toArray();
  return QJsonObject{{"x0", rect.at(0)},
                     {"y0", rect.at(1)},
                     {"x1", rect.at(2)},
                     {"y1", rect.at(3)}};
}

int resolvedMembers(const QJsonValue& members, const TVectorImageP& image) {
  int resolved = 0;
  for (const QJsonValue& anchor : members.toArray())
    if (matchCount(anchor.toObject(), image) == 1) ++resolved;
  return resolved;
}

// One record's status against the level's current drawings.
QJsonObject recordStatus(TXshSimpleLevel& level, const QJsonObject& record,
                         int index, bool reversed) {
  const QJsonObject firstFrame = record.value("firstFrame").toObject();
  const QJsonObject lastFrame  = record.value("lastFrame").toObject();
  const TVectorImageP first = drawingOf(level, MorphHints::frame(firstFrame));
  const TVectorImageP last  = drawingOf(level, MorphHints::frame(lastFrame));
  const int firstMatches = matchCount(record.value("first").toObject(), first);
  const int lastMatches  = matchCount(record.value("last").toObject(), last);
  const bool zone        = record.value("kind").toString() == "zone";
  const QJsonValue firstMembers = record.value("firstMembers");
  const QJsonValue lastMembers  = record.value("lastMembers");
  const int membersFirst =
      zone ? resolvedMembers(firstMembers, first) : (firstMatches == 1);
  const int membersLast =
      zone ? resolvedMembers(lastMembers, last) : (lastMatches == 1);
  const bool complete =
      !zone || (membersFirst == firstMembers.toArray().size() &&
                membersLast == lastMembers.toArray().size());
  QString status = "resolved";
  if (!first || !last)
    status = "drawing_missing";
  else if (firstMatches == 0 || lastMatches == 0 || !complete)
    status = "stale";
  else if (firstMatches > 1 || lastMatches > 1)
    status = "ambiguous";
  const auto indexOf = [](const QJsonObject& anchor, const TVectorImageP& image,
                          int matches) {
    return matches == 1 ? QJsonValue(MorphHints::resolve(anchor, image))
                        : QJsonValue();
  };
  return {{"record_index", index},
          {"kind", record.value("kind")},
          {"first_drawing_id", drawingJson(firstFrame)},
          {"last_drawing_id", drawingJson(lastFrame)},
          {"status", status},
          {"reversed", reversed},
          {"first_index",
           indexOf(record.value("first").toObject(), first, firstMatches)},
          {"last_index",
           indexOf(record.value("last").toObject(), last, lastMatches)},
          {"first_rect", rectJson(record.value("firstRect"))},
          {"last_rect", rectJson(record.value("lastRect"))},
          {"members_resolved",
           QJsonObject{{"first", membersFirst}, {"last", membersLast}}}};
}

struct PairFilter final {
  bool active = false;
  TFrameId first, last;
};

PairFilter pairFilter(const QJsonObject& params) {
  PairFilter filter;
  const bool first = params.contains("first_drawing_id");
  if (first != params.contains("last_drawing_id"))
    refuseHints("Name both drawings of the pair, or neither.",
                {{"reason", "half_pair"}});
  if (!first) return filter;
  filter.active = true;
  filter.first  = frameId(params, "first_drawing_id");
  filter.last   = frameId(params, "last_drawing_id");
  if (filter.first == filter.last)
    refuseHints("The two drawings of a pair must differ.",
                {{"reason", "same_drawing"}});
  return filter;
}

QJsonArray statusRows(TXshSimpleLevel& level, const QJsonArray& records,
                      const PairFilter& filter) {
  QJsonArray rows;
  for (int index = 0; index < records.size(); ++index) {
    QJsonObject record = records.at(index).toObject();
    bool reversed      = false;
    if (filter.active) {
      if (!forPair(record, filter.first, filter.last, reversed)) continue;
      if (reversed) record = oriented(record, reversed);
    }
    rows.append(recordStatus(level, record, index, reversed));
  }
  return rows;
}

QJsonObject listHints(Context&, Document& document, const QJsonObject& params) {
  if (requiredString(params, "expected_revision") != document.revisionText())
    throw Error("stale_revision", "The document changed; list the hints again.",
                {{"revision", document.revisionText()}});
  TXshSimpleLevel* level  = vectorLevel(document, params);
  const PairFilter filter = pairFilter(params);
  const LevelHints hints  = levelHints(*level);
  return {{"document_id", document.id},
          {"revision", document.revisionText()},
          {"level_id", params.value("level_id")},
          {"decoded", hints.decoded},
          {"records", statusRows(*level, hints.records, filter)},
          {"bytes", hints.bytes}};
}

// The anchor of one stroke of the canonical drawing; it must match that
// stroke alone (an identical stroke would make it ambiguous).
QJsonObject anchorOf(const TVectorImageP& canonical, int index,
                     const char* side) {
  if (index >= int(canonical->getStrokeCount()))
    refuseHints("A hint names a stroke the drawing lacks.",
                {{"reason", "out_of_range"}, {"side", side}, {"index", index}});
  const QJsonObject anchor = MorphHints::anchor(canonical, index);
  if (!MorphHints::validAnchor(anchor) ||
      MorphHints::resolve(anchor, canonical) != index)
    throw Error(
        "unsupported_geometry",
        "The stroke has an identical twin, so a hint could not tell "
        "them apart.",
        {{"cause", "ambiguous_anchor"}, {"side", side}, {"index", index}});
  return anchor;
}

QJsonArray rectArray(const QJsonObject& rect, const char* side) {
  const double x0 = rect.value("x0").toDouble(),
               y0 = rect.value("y0").toDouble();
  const double x1 = rect.value("x1").toDouble(),
               y1 = rect.value("y1").toDouble();
  if (x0 > x1 || y0 > y1)
    refuseHints("A zone rectangle needs x0 <= x1 and y0 <= y1.",
                {{"reason", "inverted_rect"}, {"side", side}});
  return {x0, y0, x1, y1};
}

QJsonArray memberAnchors(const TVectorImageP& canonical,
                         const QJsonArray& members, const char* side) {
  QJsonArray anchors;
  std::set<int> seen;
  for (const QJsonValue& value : members) {
    if (!seen.insert(value.toInt()).second)
      refuseHints("A zone names each member stroke once.",
                  {{"reason", "duplicate_member"}, {"side", side}});
    anchors.append(anchorOf(canonical, value.toInt(), side));
  }
  return anchors;
}

struct PairImages final {
  TFrameId first, last;
  TVectorImageP firstImage, lastImage;
};

QJsonObject newRecord(const QJsonObject& input, const PairImages& pair) {
  const bool zone = input.value("kind").toString() == "zone";
  QJsonObject record{{"kind", zone ? "zone" : "pair"},
                     {"firstFrame", MorphHints::frame(pair.first)},
                     {"lastFrame", MorphHints::frame(pair.last)}};
  if (!zone) {
    record["first"] =
        anchorOf(pair.firstImage, input.value("first_index").toInt(), "first");
    record["last"] =
        anchorOf(pair.lastImage, input.value("last_index").toInt(), "last");
    return record;
  }
  const QJsonArray first = memberAnchors(
      pair.firstImage, input.value("first_members").toArray(), "first");
  const QJsonArray last = memberAnchors(
      pair.lastImage, input.value("last_members").toArray(), "last");
  record["first"] = first.at(0);
  record["last"]  = last.at(0);
  record["firstRect"] =
      rectArray(input.value("first_rect").toObject(), "first");
  record["lastRect"] = rectArray(input.value("last_rect").toObject(), "last");
  record["firstMembers"] = first;
  record["lastMembers"]  = last;
  return record;
}

// Two pair records naming the same stroke on one side conflict, as the
// editor's re-pairing replaces the earlier one.
void requireDistinctPairs(const QJsonArray& inputs) {
  std::set<int> firsts, lasts;
  for (const QJsonValue& value : inputs) {
    const QJsonObject input = value.toObject();
    if (input.value("kind").toString() != "pair") continue;
    if (!firsts.insert(input.value("first_index").toInt()).second ||
        !lasts.insert(input.value("last_index").toInt()).second)
      refuseHints("Pair records name each stroke at most once per side.",
                  {{"reason", "conflict"}});
  }
}

PairImages canonicalPair(Context& context, TXshSimpleLevel& level,
                         const PairFilter& filter) {
  PairImages pair{filter.first, filter.last, {}, {}};
  TPalette* palette = paletteFor(&level);
  pair.firstImage =
      VectorBase::canonicalVector(context, vectorFor(&level, filter.first),
                                  palette, filter.first)
          .image;
  pair.lastImage =
      VectorBase::canonicalVector(context, vectorFor(&level, filter.last),
                                  palette, filter.last)
          .image;
  return pair;
}

QJsonObject setHints(Context& context, Document& document,
                     const QJsonObject& params) {
  TXshSimpleLevel* level = vectorLevel(document, params);
  PairFilter filter      = pairFilter(params);
  if (!filter.active)
    refuseHints("Name the drawing pair the hints are for.",
                {{"reason", "half_pair"}});
  const LevelHints hints = levelHints(*level);
  if (!hints.decoded)
    throw Error("unsupported_type",
                "The level's morph hints do not decode; they are kept as "
                "they are and not replaced.",
                {{"cause", "undecodable_hints"}});
  const QJsonArray inputs = params.value("records").toArray();
  requireDistinctPairs(inputs);
  const PairImages pair = canonicalPair(context, *level, filter);
  QJsonArray records;
  for (const QJsonValue& value : hints.records) {
    bool reversed = false;
    if (!forPair(value.toObject(), filter.first, filter.last, reversed))
      records.append(value);
  }
  for (const QJsonValue& value : inputs)
    records.append(newRecord(value.toObject(), pair));
  const std::string text = MorphHints::encode(records);
  if (records.size() > MorphHints::MaxRecords ||
      int(text.size()) > MorphHints::MaxBytes)
    throw Error("resource_limit",
                "A level keeps at most 2048 morph hint records in 2 MiB.",
                {{"bound", "morph_hints"},
                 {"records", records.size()},
                 {"bytes", int(text.size())}});
  if (text != level->getMorphHints()) {
    context.markMutationStarted();
    level->setMorphHints(text);
    level->setDirtyFlag(true);
  }
  return {{"level_id", params.value("level_id")},
          {"records", statusRows(*level, records, filter)},
          {"level_record_count", records.size()},
          {"bytes", int(text.size())}};
}

QJsonObject frameSchema() { return drawingIdentity(kMaxVectorFrame); }

QJsonObject hintRectSchema() {
  const QJsonObject coordinate{{"type", "number"},
                               {"minimum", -kMaxCoordinate},
                               {"maximum", kMaxCoordinate}};
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties", QJsonObject{{"x0", coordinate},
                                     {"y0", coordinate},
                                     {"x1", coordinate},
                                     {"y1", coordinate}}},
          {"required", QJsonArray{"x0", "y0", "x1", "y1"}}};
}

QJsonObject recordSchema() {
  const QJsonObject index = range(0, kMaxStrokes - 1);
  const QJsonObject pair{
      {"type", "object"},
      {"additionalProperties", false},
      {"properties", QJsonObject{{"kind", QJsonObject{{"const", "pair"}}},
                                 {"first_index", index},
                                 {"last_index", index}}},
      {"required", QJsonArray{"kind", "first_index", "last_index"}}};
  const QJsonObject members = boundedArray(index, 1, kMaxStrokes);
  const QJsonObject zone{
      {"type", "object"},
      {"additionalProperties", false},
      {"properties", QJsonObject{{"kind", QJsonObject{{"const", "zone"}}},
                                 {"first_rect", hintRectSchema()},
                                 {"last_rect", hintRectSchema()},
                                 {"first_members", members},
                                 {"last_members", members}}},
      {"required", QJsonArray{"kind", "first_rect", "last_rect",
                              "first_members", "last_members"}}};
  return {{"oneOf", QJsonArray{pair, zone}}};
}

}  // namespace

QJsonArray morphHintOperations() {
  QJsonArray tools;
  QJsonObject properties = target(false);
  properties.insert(
      "expected_revision",
      QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 80}});
  properties.insert("first_drawing_id", frameSchema());
  properties.insert("last_drawing_id", frameSchema());
  tools.append(operation(
      "inbetween.hints.list",
      "List a vector level's saved morph hints, the stroke pairs and zones "
      "the editor's Inbetween reads, each resolved against the current "
      "drawings: resolved, stale (no stroke matches), ambiguous (several "
      "do) or drawing_missing; with a drawing pair, only its records, "
      "turned to it, reversed when stored the other way round. Hints that "
      "do not decode are reported (decoded false), never rewritten.",
      properties, {"document_id", "expected_revision", "level_id"}));
  properties.remove("expected_revision");
  properties.insert("records",
                    boundedArray(recordSchema(), 0, kMaxPairRecords));
  tools.append(operation(
      "inbetween.hints.set",
      "Replace the saved morph hints of one drawing pair, by stroke index at "
      "this revision: pair records, and zone records with their rectangles "
      "and member strokes. Anchors are taken from the canonical drawing, so "
      "they resolve after the package is reopened; a stroke with an "
      "identical twin is refused. Records of other pairs are kept; an empty "
      "list clears the pair. inbetween.review and inbetween.generate read "
      "them with matching.use_saved_hints.",
      properties,
      {"document_id", "level_id", "first_drawing_id", "last_drawing_id",
       "records"},
      true));
  return tools;
}

QJsonValue executeMorphHints(Context& context, const QString& method,
                             const QJsonObject& params) {
  Document& document = context.document(requiredString(params, "document_id"));
  if (method == "inbetween.hints.list")
    return listHints(context, document, params);
  if (method == "inbetween.hints.set")
    return setHints(context, document, params);
  throw Error("method_not_found", "Unknown morph hint operation: " + method);
}

SavedMorphHints savedMorphHints(TXshSimpleLevel& level, const TFrameId& first,
                                const TFrameId& last,
                                const TVectorImageP& firstImage,
                                const TVectorImageP& lastImage) {
  const LevelHints hints = levelHints(level);
  if (!hints.decoded)
    throw Error("unsupported_type",
                "The level's morph hints do not decode; clear them with "
                "inbetween.hints.set after fixing them, or do not use them.",
                {{"cause", "undecodable_hints"}});
  SavedMorphHints saved;
  for (int index = 0; index < hints.records.size(); ++index) {
    QJsonObject record = hints.records.at(index).toObject();
    bool reversed      = false;
    if (!forPair(record, first, last, reversed)) continue;
    if (reversed) record = oriented(record, reversed);
    bool complete =
        matchCount(record.value("first").toObject(), firstImage) == 1 &&
        matchCount(record.value("last").toObject(), lastImage) == 1;
    for (const QJsonValue& member : record.value("firstMembers").toArray())
      complete = complete && matchCount(member.toObject(), firstImage) == 1;
    for (const QJsonValue& member : record.value("lastMembers").toArray())
      complete = complete && matchCount(member.toObject(), lastImage) == 1;
    if (!complete)
      throw Error(
          "stale_target",
          "A saved morph hint of this pair no longer resolves to one "
          "stroke; list the hints and set them again.",
          {{"reason", "saved_hint_unresolved"}, {"record_index", index}});
    saved.records.append(record);
    if (record.value("kind").toString() == "pair")
      saved.pairs.emplace_back(
          MorphHints::resolve(record.value("first").toObject(), firstImage),
          MorphHints::resolve(record.value("last").toObject(), lastImage));
    else
      saved.zones.emplace_back(
          MorphHints::rect(record.value("firstRect").toArray()),
          MorphHints::rect(record.value("lastRect").toArray()));
  }
  return saved;
}

void validateAutomationMorphHints(ToonzScene& scene) {
  TLevelSet* levels = scene.getLevelSet();
  for (int index = 0; index < levels->getLevelCount(); ++index) {
    TXshSimpleLevel* level = levels->getLevel(index)->getSimpleLevel();
    if (!level) continue;
    if (int(level->getMorphHints().size()) > MorphHints::MaxBytes)
      throw Error("resource_limit", "A level's morph hints exceed 2 MiB.",
                  {{"bound", "morph_hints"},
                   {"level", QString::fromStdWString(level->getName())}});
  }
}

}  // namespace GroundzeroAutomation
