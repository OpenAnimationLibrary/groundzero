#include "automation_vector_roles.h"
#include "automation_drawing_digest.h"
#include "automation_drawing_inspection.h"

#include "tools/artlayer.h"
#include "tools/widthprofile.h"

#include "tcolorstyles.h"
#include "tpalette.h"
#include "tregion.h"
#include "tstroke.h"
#include "tvectorimage.h"
#include "toonz/toonzscene.h"
#include "toonz/txshsimplelevel.h"

#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <vector>

namespace GroundzeroAutomation {
namespace DrawingCommon {

// ---- Shared target rules (vector.role.set, vector.transform, copy) --------

std::vector<int> strokeTargets(Document& document, const QJsonObject& params,
                               int count) {
  const bool handle = params.contains("selection_id");
  if (handle == params.contains("stroke_indices"))
    throw Error("invalid_params",
                "Provide exactly one of stroke_indices and selection_id",
                {{"reason", "targets"}});
  std::vector<int> result;
  if (handle) {
    result = resolveSelection(document, requiredString(params, "selection_id"),
                              requiredString(params, "level_id"),
                              frameJson(frameId(params)));
    if (result.empty()) invalid("The selection contains no strokes");
  } else {
    std::set<int> unique;
    for (const auto& value : array(params, "stroke_indices", 1, 128)) {
      const QJsonObject entry{{"index", value}};
      if (!unique.insert(integer(entry, "index", 0, kMaxStrokes - 1)).second)
        invalid("Stroke indices must be unique");
    }
    result.assign(unique.begin(), unique.end());
  }
  std::sort(result.begin(), result.end());
  if (result.back() >= count)
    throw Error("invalid_params", "A target stroke index exceeds the drawing",
                {{"reason", "targets"}, {"stroke_count", count}});
  return result;
}

void requireWritableDrawing(TXshSimpleLevel* level, const TFrameId& frame,
                            const QString& levelId) {
  const bool levelLocked = level->isReadOnly();
  if (!levelLocked && !level->isFrameReadOnly(frame)) return;
  throw Error(
      "locked", "The target drawing is read-only; nothing changed.",
      {{"level_id", levelId},
       {"drawing_id", frameJson(frame)},
       {"reason", levelLocked ? "level_read_only" : "frame_read_only"}});
}

namespace {

[[noreturn]] void refuseGrouping(const QString& reason, const QString& message,
                                 const QJsonObject& extra = {}) {
  QJsonObject details = extra;
  details.insert("reason", reason);
  throw Error("unsupported_grouping", message, details);
}

int rootGroup(const GroupStructure& structure, int stroke) {
  int group = structure.membership[stroke];
  while (group >= 0 && structure.groups[group].parent >= 0)
    group = structure.groups[group].parent;
  return group;
}

}  // namespace

std::vector<int> rootUnits(const GroupStructure& structure) {
  std::vector<int> units;
  for (size_t index = 0; index < structure.membership.size(); ++index) {
    const int group = rootGroup(structure, int(index));
    units.push_back(group < 0 ? int(index) : structure.groups[group].first);
  }
  return units;
}

bool rootBoundary(const std::vector<int>& units, int before) {
  if (before <= 0 || before >= int(units.size())) return true;
  return units[before] != units[before - 1];
}

void requireFlatTargets(const GroupStructure& structure,
                        const std::vector<int>& indices) {
  if (structure.entered != 0)
    refuseGrouping("nested_content",
                   "The drawing is inside an entered group; the vector tools "
                   "write root and flat-group content only");
  for (int index : indices) {
    const int group = rootGroup(structure, index);
    if (group < 0) continue;
    const auto& span = structure.groups[group];
    for (int member = span.first; member < span.first + span.count; ++member) {
      const int inner = structure.membership[member];
      if (inner >= 0 && structure.groups[inner].depth > 1)
        refuseGrouping("nested_content",
                       "A target stroke belongs to a nested group; the vector "
                       "tools write root and flat-group content only",
                       {{"stroke_index", index}});
    }
  }
}

namespace {

QJsonArray indexJson(const std::vector<int>& indices) {
  QJsonArray result;
  for (int index : indices) result.append(index);
  return result;
}

QJsonArray orderMapping(const std::vector<int>& order, int added) {
  std::vector<int> positions(order.size(), -1);
  for (size_t index = 0; index < order.size(); ++index)
    if (order[index] >= 0) positions[order[index]] = int(index);
  QJsonArray mapping;
  for (size_t index = 0; index + added < positions.size(); ++index)
    mapping.append(QJsonObject{{"previous_index", int(index)},
                               {"index", positions[index]}});
  return mapping;
}

// Membership of every group as the native ids of its strokes, so a write
// that only reorders or rethickens strokes can prove membership kept.
std::set<std::vector<int>> groupMembers(const TVectorImage& image) {
  const auto structure = groupStructure(TVectorImageP(image.clone()));
  std::set<std::vector<int>> result;
  for (const auto& group : structure.groups) {
    std::vector<int> ids;
    for (int index = group.first; index < group.first + group.count; ++index)
      ids.push_back(image.getStroke(index)->getId());
    std::sort(ids.begin(), ids.end());
    result.insert(ids);
  }
  return result;
}

// ---- vector.role.set ----------------------------------------------------

enum class RoleAction { ToColour, ToLine, Underlay, Overlay, Copies };

RoleAction roleAction(const QString& name) {
  static const std::map<QString, RoleAction> actions{
      {"to_colour_art", RoleAction::ToColour},
      {"to_line_art", RoleAction::ToLine},
      {"move_to_underlay", RoleAction::Underlay},
      {"move_to_overlay", RoleAction::Overlay},
      {"create_colour_art_copies", RoleAction::Copies}};
  const auto found = actions.find(name);
  if (found == actions.end()) invalid("Unknown art role action");
  return found->second;
}

struct RoleWrite final {
  RoleAction action;
  std::vector<int> targets{};
  // order[new index] = pre-edit index, -1 for an added stroke.
  std::vector<int> order{};
  int added    = 0;
  bool changed = false;
  // to_line_art: one uniform radius or (position, radius) knots.
  double uniform = 0;
  std::vector<std::pair<double, double>> profile{};
};

void readWidth(RoleWrite& write, const QJsonObject& params) {
  const bool wanted = write.action == RoleAction::ToLine;
  if (params.contains("width") != wanted)
    throw Error(
        "invalid_params",
        wanted ? "to_line_art needs width" : "Only to_line_art takes width",
        {{"reason", "width"}});
  if (!wanted) return;
  const QJsonObject width = params.value("width").toObject();
  keys(width, {"uniform_radius", "profile"});
  if (width.contains("uniform_radius") == width.contains("profile"))
    throw Error("invalid_params",
                "width takes exactly one of uniform_radius and profile",
                {{"reason", "width"}});
  if (width.contains("uniform_radius")) {
    write.uniform = number(width, "uniform_radius", WidthProfile::MinThickness,
                           kMaxThickness);
    return;
  }
  for (const auto& value : array(width, "profile", 2, 256)) {
    const QJsonObject knot = value.toObject();
    keys(knot, {"position", "radius"});
    write.profile.emplace_back(
        number(knot, "position", 0, 1),
        number(knot, "radius", WidthProfile::MinThickness, kMaxThickness));
  }
}

[[noreturn]] void refuseRoles(const std::vector<int>& indices,
                              const QString& expected) {
  throw Error("unsupported_target",
              "Every target must be " + expected + " for this action",
              {{"reason", "role_mismatch"},
               {"stroke_indices", indexJson(indices)},
               {"expected", expected}});
}

// to_colour_art takes Line Art (no-op when every target is Colour Art);
// every other targeted action takes Colour Art (to_line_art) or Line Art.
void checkTargetRoles(RoleWrite& write, const DrawingRoles& roles) {
  std::vector<int> colour, line;
  for (int index : write.targets)
    (roles.byStroke[index] == ArtLayer::COLOUR_ART ? colour : line)
        .push_back(index);
  if (write.action == RoleAction::ToColour) {
    if (!line.empty() && !colour.empty()) refuseRoles(colour, "line_art");
    write.changed = !line.empty();
  } else if (write.action == RoleAction::ToLine) {
    if (!line.empty()) refuseRoles(line, "colour_art");
    write.changed = true;
  } else if (!colour.empty()) {
    refuseRoles(colour, "line_art");
  }
}

// The complete root units the targets form; a target whose root group is
// not wholly targeted would split it.
std::vector<std::pair<int, int>> targetUnits(const GroupStructure& structure,
                                             const std::vector<int>& targets) {
  const auto units = rootUnits(structure);
  const std::set<int> wanted(targets.begin(), targets.end());
  std::vector<std::pair<int, int>> result;
  for (int index : targets) {
    if (!result.empty() && result.back().first == units[index]) continue;
    int end = index + 1;
    while (end < int(units.size()) && units[end] == units[index]) ++end;
    for (int member = units[index]; member < end; ++member)
      if (!wanted.count(member))
        refuseGrouping("split_group",
                       "Targets must form complete flat groups or ungrouped "
                       "strokes; this move would split a group",
                       {{"stroke_index", member}});
    result.emplace_back(units[index], end - units[index]);
  }
  return result;
}

// Underlay: each unit above the first Colour Art unit goes just below it, in
// order. Overlay: each unit below the last Colour Art unit goes just above
// it. The moves are those of vector.order.move, on root boundaries only.
void planStackMoves(RoleWrite& write, const GroupStructure& structure,
                    const DrawingRoles& roles) {
  if (roles.colourFirst < 0)
    throw Error("unsupported_target",
                "The drawing has no Colour Art to move Line Art below or above",
                {{"reason", "no_colour_art"}});
  const auto units = rootUnits(structure);
  auto moves       = targetUnits(structure, write.targets);
  auto& order      = write.order;
  if (write.action == RoleAction::Underlay) {
    int destination = units[roles.colourFirst];
    for (const auto& [first, count] : moves) {
      if (first < destination) continue;
      std::rotate(order.begin() + destination, order.begin() + first,
                  order.begin() + first + count);
      destination += count;
      write.changed = true;
    }
    return;
  }
  int destination = roles.colourLast + 1;
  while (!rootBoundary(units, destination)) ++destination;
  std::reverse(moves.begin(), moves.end());
  for (const auto& [first, count] : moves) {
    if (first >= destination) continue;
    std::rotate(order.begin() + first, order.begin() + first + count,
                order.begin() + destination);
    destination -= count;
    write.changed = true;
  }
}

RoleWrite prepareRoleWrite(Document& document, const QJsonObject& params,
                           const TVectorImage& image,
                           const GroupStructure& structure) {
  RoleWrite write{roleAction(requiredString(params, "action"))};
  readWidth(write, params);
  const int count = int(image.getStrokeCount());
  for (int index = 0; index < count; ++index) write.order.push_back(index);
  if (write.action == RoleAction::Copies) {
    if (params.contains("stroke_indices") || params.contains("selection_id"))
      throw Error("invalid_params", "create_colour_art_copies takes no targets",
                  {{"reason", "targets"}});
    requireFlatTargets(structure, write.order);
    write.changed = true;
    return write;
  }
  if (count == 0) invalid("The drawing has no strokes to target");
  write.targets = strokeTargets(document, params, count);
  requireFlatTargets(structure, write.targets);
  const DrawingRoles roles = drawingRoles(image);
  checkTargetRoles(write, roles);
  if (write.action == RoleAction::Underlay ||
      write.action == RoleAction::Overlay)
    planStackMoves(write, structure, roles);
  return write;
}

std::vector<double> lineArtRadii(const TStroke& stroke,
                                 const RoleWrite& write) {
  const int count = stroke.getControlPointCount();
  if (write.profile.empty()) return std::vector<double>(count, write.uniform);
  double widest = 0;
  for (const auto& knot : write.profile) widest = std::max(widest, knot.second);
  WidthProfile::Profile profile;
  for (const auto& [position, radius] : write.profile)
    profile.points.emplace_back(position, radius / widest);
  WidthProfile::normalize(profile);
  std::vector<double> lengths;
  for (int index = 0; index < count; ++index)
    lengths.push_back(stroke.getLengthAtControlPoint(index));
  auto radii = WidthProfile::mapToThickness(profile, lengths, widest,
                                            WidthProfile::MinThickness);
  // A closed stroke starts where it ends: one radius for both.
  if (stroke.isSelfLoop()) radii.back() = radii.front();
  return radii;
}

void rethicken(TVectorImage& candidate, const RoleWrite& write) {
  std::vector<std::unique_ptr<TStroke>> retained;
  std::vector<TStroke*> previous;
  for (int index : write.targets) {
    TStroke& stroke = *candidate.getStroke(index);
    retained.emplace_back(std::make_unique<TStroke>(stroke));
    previous.push_back(retained.back().get());
    if (write.action == RoleAction::ToColour) {
      ArtLayer::applyTarget(ArtLayer::TARGET_COLOUR_ART, stroke);
      continue;
    }
    const auto radii = lineArtRadii(stroke, write);
    for (int point = 0; point < stroke.getControlPointCount(); ++point) {
      TThickPoint control = stroke.getControlPoint(point);
      control.thick       = radii[point];
      stroke.setControlPoint(point, control);
    }
  }
  candidate.notifyChangedStrokes(write.targets, previous);
}

// Replays the planned order with native moves of whole root units.
void restack(TVectorImage& candidate, const RoleWrite& write) {
  std::vector<int> ids;
  for (int index : write.order)
    ids.push_back(candidate.getStroke(index)->getId());
  for (int position = 0; position < int(ids.size()); ++position) {
    int from = position;
    while (candidate.getStroke(from)->getId() != ids[position]) ++from;
    if (from == position) continue;
    int count = 1;
    while (from + count < int(ids.size()) &&
           position + count < int(ids.size()) &&
           candidate.getStroke(from + count)->getId() == ids[position + count])
      ++count;
    if (!candidate.canMoveStrokes(from, count, position))
      refuseGrouping("split_group",
                     "The native grouping model rejects this stack move");
    candidate.moveStrokes(from, count, position);
  }
}

void applyRoleWrite(TVectorImage& candidate, RoleWrite& write) {
  switch (write.action) {
  case RoleAction::ToColour:
  case RoleAction::ToLine:
    rethicken(candidate, write);
    break;
  case RoleAction::Underlay:
  case RoleAction::Overlay:
    restack(candidate, write);
    break;
  case RoleAction::Copies:
    write.added   = ArtLayer::createColourArt(candidate);
    write.changed = write.added > 0;
    write.order.insert(write.order.begin(), write.added, -1);
    for (int index = 0; index < write.added; ++index)
      write.targets.push_back(index);
    break;
  }
  candidate.findRegions();
}

// Every pre-edit stroke stands where the plan put it with its native id,
// style and centerline; groups keep their members; added strokes are Colour
// Art.
void verifyRoleWrite(const TVectorImage& original, const TVectorImage& after,
                     const RoleWrite& write) {
  if (after.getStrokeCount() != write.order.size())
    throw Error("native_error", "The art role write changed the stroke count");
  for (size_t index = 0; index < write.order.size(); ++index) {
    const TStroke& now = *after.getStroke(index);
    if (write.order[index] < 0) {
      if (!ArtLayer::hasZeroThickness(now))
        throw Error("native_error", "A Colour Art copy has a radius");
      continue;
    }
    const TStroke& was = *original.getStroke(write.order[index]);
    if (was.getId() != now.getId() || was.getStyle() != now.getStyle() ||
        was.getControlPointCount() != now.getControlPointCount())
      throw Error("native_error", "The art role write moved another stroke");
    for (int point = 0; point < was.getControlPointCount(); ++point)
      if (TPointD(was.getControlPoint(point)) !=
          TPointD(now.getControlPoint(point)))
        throw Error("native_error", "The art role write moved a centerline");
  }
  const auto before = groupMembers(original);
  const auto now    = groupMembers(after);
  if (!std::includes(now.begin(), now.end(), before.begin(), before.end()))
    throw Error("native_error", "The art role write changed group membership");
}

std::vector<int> targetsAfter(const RoleWrite& write) {
  if (write.action == RoleAction::Copies) return write.targets;
  std::vector<int> result;
  for (int target : write.targets)
    result.push_back(
        int(std::find(write.order.begin(), write.order.end(), target) -
            write.order.begin()));
  std::sort(result.begin(), result.end());
  return result;
}

VectorBase::PlanRequest roleRequest(const TVectorImage& after,
                                    const RoleWrite& write) {
  VectorBase::PlanRequest request;
  if (write.action == RoleAction::Copies)
    request.strokesAdded = write.added;
  else
    request.strokesChanged = int(write.targets.size());
  for (int index : targetsAfter(write)) {
    request.touchedIds.insert(after.getStroke(index)->getId());
    request.roleRequestedIds.insert(after.getStroke(index)->getId());
  }
  return request;
}

QJsonObject roleResult(const QJsonObject& params, const TVectorImageP& image,
                       const RoleWrite& write,
                       const VectorBase::VectorPlan& plan, bool published,
                       bool dryRun) {
  return {
      {"level_id", requiredString(params, "level_id")},
      {"drawing_id", frameJson(frameId(params))},
      {"changed", published},
      {"dry_run", dryRun},
      {"content_digest", drawingContentDigest(TImageP(image.getPointer()))},
      {"topology_digest", published ? plan.topologyAfter : plan.topologyBefore},
      {"plan", plan.plan.reported},
      {"plan_digest", plan.plan.digest},
      {"stroke_count", int(image->getStrokeCount())},
      {"geometry_indices_invalidated", published},
      {"scope", "detached"},
      {"sharing", "all_exposures"},
      {"undo_available", false},
      {"targets", indexJson(targetsAfter(write))},
      {"added", write.added},
      {"order_mapping", orderMapping(write.order, write.added)},
      {"role_counts", roleCountsJson(drawingRoles(*image))}};
}

QJsonObject setVectorRole(Context& context, Document& document,
                          const QJsonObject& params) {
  sharing(params);
  const auto request =
      consequenceRequest(params, VectorBase::vectorLossKinds());
  const QString levelId = requiredString(params, "level_id");
  auto* level           = simpleLevel(document, params);
  const auto frame      = frameId(params);
  validateFrameNumber(level, frame);
  const auto original = vectorFor(level, frame);
  requireWritableDrawing(level, frame, levelId);
  for (UINT index = 0; index < original->getStrokeCount(); ++index)
    validateNativeStroke(*original->getStroke(index), paletteFor(level));
  auto write =
      prepareRoleWrite(document, params, *original, groupStructure(original));
  TVectorImageP candidate(original->cloneImage());
  if (write.changed) applyRoleWrite(*candidate, write);
  if (!write.changed) {
    const auto plan = VectorBase::vectorPlan(*original, *original, {});
    return roleResult(params, original, write, plan, false, request.dryRun);
  }
  if (int(candidate->getStrokeCount()) > kMaxStrokes)
    throw Error("resource_limit", "The Colour Art copies exceed 4096 strokes",
                {{"bound", "strokes_per_drawing"}});
  requireAssetGrowth(*document.scene, qint64(write.added) * 1024);
  verifyRoleWrite(*original, *candidate, write);
  const auto canonical =
      VectorBase::canonicalVector(context, candidate, paletteFor(level), frame);
  const auto plan = VectorBase::vectorPlan(
      *original, *canonical.image, roleRequest(*canonical.image, write));
  if (request.dryRun)
    return roleResult(params, original, write, plan, false, true);
  requireAcceptedPlan(plan.plan, request);
  publish(context, level, frame, canonical);
  return roleResult(params, canonical.image, write, plan, true, false);
}

// ---- vector.strokes.copy -------------------------------------------------

struct CopyEnd final {
  QString levelId;
  TXshSimpleLevel* level = nullptr;
  TFrameId frame;
  TVectorImageP image;
};

CopyEnd copyEndpoint(Document& document, const QJsonObject& end) {
  CopyEnd result{requiredString(end, "level_id")};
  result.level = simpleLevel(document, end);
  result.frame = frameId(end);
  validateFrameNumber(result.level, result.frame);
  result.image = vectorFor(result.level, result.frame);
  for (UINT index = 0; index < result.image->getStrokeCount(); ++index)
    validateNativeStroke(*result.image->getStroke(index),
                         paletteFor(result.level));
  return result;
}

struct CopyPlan final {
  int first  = 0;
  int count  = 0;
  int before = 0;
  TPointD offset;
  std::map<int, int> styles{};
};

void readSourceRange(CopyPlan& plan, const QJsonObject& source,
                     const CopyEnd& from) {
  plan.first = integer(source, "first_index", 0, kMaxStrokes - 1);
  plan.count = integer(source, "count", 1, kMaxStrokes);
  if (plan.first + plan.count > int(from.image->getStrokeCount()))
    throw Error("invalid_params", "The source range exceeds the drawing",
                {{"reason", "source_range"}});
  const auto structure = groupStructure(from.image);
  std::vector<int> range;
  for (int index = plan.first; index < plan.first + plan.count; ++index)
    range.push_back(index);
  requireFlatTargets(structure, range);
  const auto units = rootUnits(structure);
  if (!rootBoundary(units, plan.first) ||
      !rootBoundary(units, plan.first + plan.count))
    refuseGrouping("partial_group",
                   "The source range must be complete flat groups or "
                   "ungrouped strokes");
}

void readDestination(CopyPlan& plan, const QJsonObject& destination,
                     const CopyEnd& to) {
  const QString position = requiredString(destination, "position");
  const int count        = int(to.image->getStrokeCount());
  if ((position == "before_index") != destination.contains("before_index"))
    throw Error("invalid_params",
                "before_index goes with position before_index only",
                {{"reason", "position"}});
  if (position == "top")
    plan.before = count;
  else if (position == "bottom")
    plan.before = 0;
  else if (position == "before_index")
    plan.before = integer(destination, "before_index", 0, count);
  else
    invalid("position must be top, bottom or before_index");
  const auto structure = groupStructure(to.image);
  requireFlatTargets(structure, {});
  if (!rootBoundary(rootUnits(structure), plan.before))
    refuseGrouping("split_destination",
                   "before_index would split a group of the destination");
}

bool styleFits(TPalette* palette, int style, bool stroke) {
  if (style == 0) return true;
  if (style < 0 || style >= palette->getStyleCount()) return false;
  const TColorStyle* native = palette->getStyle(style);
  return native && (stroke ? native->isStrokeStyle() : native->isRegionStyle());
}

std::map<int, int> requestedStyleMap(const QJsonObject& params) {
  std::map<int, int> result;
  if (!params.contains("style_map")) return result;
  for (const auto& value : array(params, "style_map", 0, 256)) {
    const QJsonObject entry = value.toObject();
    keys(entry, {"from", "to"});
    const int from = integer(entry, "from", 0, kMaxStyles - 1);
    if (!result.emplace(from, integer(entry, "to", 0, kMaxStyles - 1)).second)
      throw Error("invalid_params", "style_map names a style twice",
                  {{"reason", "style_map"}, {"style_id", from}});
  }
  return result;
}

// Same level: styles stay. Another level: every used stroke and region style
// maps, by style_map or the same id, to an existing destination style of the
// right kind. The palette never changes.
void mapStyles(CopyPlan& plan, const QJsonObject& params, const CopyEnd& from,
               const CopyEnd& to, const TVectorImage& split) {
  const auto requested = requestedStyleMap(params);
  const bool sameLevel = from.level == to.level;
  if (sameLevel && !requested.empty())
    throw Error("invalid_params", "A copy within one level keeps its styles",
                {{"reason", "style_map"}});
  std::set<int> strokeStyles, used;
  for (UINT index = 0; index < split.getStrokeCount(); ++index)
    strokeStyles.insert(split.getStroke(index)->getStyle());
  split.getUsedStyles(used);
  used.insert(strokeStyles.begin(), strokeStyles.end());
  used.insert(0);
  TPalette* palette = paletteFor(to.level);
  QJsonArray missing, wrong;
  for (int style : used) {
    if (style == 0) {
      plan.styles[0] = 0;
      continue;
    }
    const auto mapped  = requested.find(style);
    const int target   = mapped == requested.end() ? style : mapped->second;
    plan.styles[style] = target;
    if (sameLevel) continue;
    if (target != 0 &&
        (target >= palette->getStyleCount() || !palette->getStyle(target)))
      missing.append(style);
    else if (!styleFits(palette, target, strokeStyles.count(style) > 0))
      wrong.append(style);
  }
  if (!missing.isEmpty() || !wrong.isEmpty())
    throw Error("unsupported_style",
                "Map every copied style to an existing destination style of "
                "the same kind",
                {{"reason",
                  missing.isEmpty() ? "wrong_kind" : "missing_in_destination"},
                 {"missing_in_destination", missing},
                 {"wrong_kind", wrong}});
}

void requireCopyBounds(const TVectorImage& destination,
                       const TVectorImage& split) {
  int points = 0;
  for (const auto* image : {&destination, &split})
    for (UINT index = 0; index < image->getStrokeCount(); ++index)
      points += image->getStroke(index)->getControlPointCount();
  if (destination.getStrokeCount() + split.getStrokeCount() > UINT(kMaxStrokes))
    throw Error("resource_limit", "The copy exceeds 4096 strokes",
                {{"bound", "strokes_per_drawing"}});
  if (points > 32768)
    throw Error("resource_limit", "The copy exceeds 32768 control points",
                {{"bound", "control_points_per_drawing"}});
}

// The regions a run of strokes forms among itself, as style and boundary
// edges relative to the run's first stroke; parameters to 1e-6.
std::multiset<QString> ownRegions(const TVectorImage& image, int first,
                                  int count, const std::map<int, int>& styles) {
  std::map<int, int> relative;
  for (int index = 0; index < count; ++index)
    relative[image.getStroke(first + index)->getId()] = index;
  const auto regions = VectorBase::drawingRegions(image);
  std::multiset<QString> result;
  for (const auto& row : regions.rows) {
    QStringList edges;
    bool own = true;
    for (UINT index = 0; own && index < row.region->getEdgeCount(); ++index) {
      const TEdge* edge = row.region->getEdge(index);
      if (edge->m_index < 0) {
        edges.append("autoclose");
        continue;
      }
      const auto found = relative.find(edge->m_s->getId());
      own              = found != relative.end();
      if (own)
        edges.append(QString("%1:%2:%3")
                         .arg(found->second)
                         .arg(qRound64(edge->m_w0 * 1e6))
                         .arg(qRound64(edge->m_w1 * 1e6)));
    }
    if (!own) continue;
    edges.sort();
    const auto style = styles.find(row.style);
    result.insert(
        QString::number(style == styles.end() ? row.style : style->second) +
        "|" + edges.join(','));
  }
  return result;
}

void preflightCopy(const TStroke& stroke, const TPointD& offset) {
  for (int point = 0; point < stroke.getControlPointCount(); ++point) {
    const TThickPoint control = stroke.getControlPoint(point);
    validateNativePoint(TThickPoint(TPointD(control) + offset, control.thick));
  }
}

// The destination's own strokes keep their places, ids and centerlines; each
// copy is its source stroke moved by the offset with its style mapped, and
// the copied groups are new flat groups of the same membership.
void verifyCopy(const TVectorImage& destination, const TVectorImage& candidate,
                const TVectorImage& split, const CopyPlan& plan) {
  if (candidate.getStrokeCount() != destination.getStrokeCount() + plan.count)
    throw Error("native_error", "The native paste changed the stroke count");
  for (int index = 0; index < int(destination.getStrokeCount()); ++index) {
    const int now = index < plan.before ? index : index + plan.count;
    verifyStrokeTransform(*destination.getStroke(index),
                          *candidate.getStroke(now), TAffine(), 1.0);
  }
  const TAffine move = TTranslation(plan.offset);
  for (int index = 0; index < plan.count; ++index) {
    const TStroke& source = *split.getStroke(index);
    const TStroke& copy   = *candidate.getStroke(plan.before + index);
    bool equal = copy.getControlPointCount() == source.getControlPointCount() &&
                 copy.getStyle() == plan.styles.at(source.getStyle()) &&
                 copy.isSelfLoop() == source.isSelfLoop() &&
                 copy.getOpacity() == source.getOpacity() &&
                 copy.getOpacityProfile() == source.getOpacityProfile();
    for (int point = 0; equal && point < source.getControlPointCount();
         ++point) {
      const TThickPoint was = source.getControlPoint(point);
      const TThickPoint now = copy.getControlPoint(point);
      equal = TPointD(now) == move * TPointD(was) && now.thick == was.thick;
    }
    if (!equal)
      throw Error("native_error", "The native paste changed a copied stroke");
    for (int other = 0; other < plan.count; ++other)
      if ((split.getCommonGroupDepth(index, other) > 0) !=
          (candidate.getCommonGroupDepth(plan.before + index,
                                         plan.before + other) > 0))
        throw Error("native_error", "The native paste changed a copied group");
  }
}

QJsonArray copiedGroups(const TVectorImageP& image, const CopyPlan& plan) {
  QJsonArray result;
  for (const auto& group : groupStructure(image).groups)
    if (group.first >= plan.before &&
        group.first + group.count <= plan.before + plan.count)
      result.append(
          QJsonObject{{"first_index", group.first}, {"count", group.count}});
  return result;
}

QJsonObject copyResult(const QJsonObject& params, const TVectorImageP& image,
                       const CopyPlan& plan, const VectorBase::VectorPlan& vp,
                       int regionsCopied, bool published, bool dryRun) {
  const QJsonObject destination = params.value("destination").toObject();
  QJsonArray styles;
  for (const auto& [from, to] : plan.styles)
    if (from != 0) styles.append(QJsonObject{{"from", from}, {"to", to}});
  return {{"level_id", requiredString(destination, "level_id")},
          {"drawing_id", frameJson(frameId(destination))},
          {"changed", published},
          {"dry_run", dryRun},
          {"content_digest", drawingContentDigest(TImageP(image.getPointer()))},
          {"topology_digest", published ? vp.topologyAfter : vp.topologyBefore},
          {"plan", vp.plan.reported},
          {"plan_digest", vp.plan.digest},
          {"stroke_count", int(image->getStrokeCount())},
          {"geometry_indices_invalidated", published},
          {"scope", "detached"},
          {"sharing", "all_exposures"},
          {"undo_available", false},
          {"copied_first_index", plan.before},
          {"copied_count", plan.count},
          {"groups", copiedGroups(image, plan)},
          {"regions_copied", regionsCopied},
          {"styles_used", styles}};
}

// The native paste: the range split from a regions-computed clone of the
// source keeps its groups and edge styles, merges on top of a clone of the
// destination, then moves to its place with the native move rule.
TVectorImageP pasteCopy(const CopyEnd& to, const TVectorImageP& split,
                        const CopyPlan& plan) {
  TVectorImageP candidate(to.image->cloneImage());
  const int top = int(candidate->getStrokeCount());
  candidate->mergeImage(TVectorImageP(split->clone()),
                        TTranslation(plan.offset), plan.styles, false);
  if (plan.before != top) {
    if (!candidate->canMoveStrokes(top, plan.count, plan.before))
      refuseGrouping("split_destination",
                     "The native grouping model rejects this destination");
    candidate->moveStrokes(top, plan.count, plan.before);
  }
  candidate->findRegions();
  return candidate;
}

// The source with its regions computed, and the copied range split from it
// as the editor's copy does: the split strokes keep their edge styles, which
// the paste's region computation carries over.
std::pair<TVectorImageP, TVectorImageP> sourceRange(const CopyEnd& from,
                                                    const CopyPlan& plan) {
  TVectorImageP source(from.image->cloneImage());
  source->findRegions();
  std::vector<int> range;
  for (int index = plan.first; index < plan.first + plan.count; ++index)
    range.push_back(index);
  TVectorImageP split = source->splitImage(range, false);
  return {source, split};
}

QJsonObject copyVectorStrokes(Context& context, Document& document,
                              const QJsonObject& params) {
  sharing(params);
  const auto request =
      consequenceRequest(params, VectorBase::vectorLossKinds());
  const QJsonObject source      = params.value("source").toObject();
  const QJsonObject destination = params.value("destination").toObject();
  keys(source, {"level_id", "drawing_id", "first_index", "count"});
  keys(destination, {"level_id", "drawing_id", "position", "before_index"});
  const CopyEnd from = copyEndpoint(document, source);
  const CopyEnd to   = copyEndpoint(document, destination);
  requireWritableDrawing(to.level, to.frame, to.levelId);
  CopyPlan plan;
  readSourceRange(plan, source, from);
  readDestination(plan, destination, to);
  if (params.contains("offset")) {
    const QJsonObject offset = params.value("offset").toObject();
    keys(offset, {"x", "y"});
    plan.offset = TPointD(number(offset, "x", -kMaxCoordinate, kMaxCoordinate),
                          number(offset, "y", -kMaxCoordinate, kMaxCoordinate));
  }
  const auto [painted, split] = sourceRange(from, plan);
  mapStyles(plan, params, from, to, *split);
  requireCopyBounds(*to.image, *split);
  for (UINT index = 0; index < split->getStrokeCount(); ++index)
    preflightCopy(*split->getStroke(index), plan.offset);
  requireAssetGrowth(*document.scene, qint64(plan.count) * 1024);
  const TVectorImageP candidate = pasteCopy(to, split, plan);
  verifyCopy(*to.image, *candidate, *split, plan);
  const auto copied = ownRegions(*painted, plan.first, plan.count, plan.styles);
  if (ownRegions(*candidate, plan.before, plan.count, {}) != copied)
    throw Error("native_error",
                "The copied strokes do not form the regions they formed in "
                "the source; group them first so destination strokes cannot "
                "cross them",
                {{"reason", "copied_regions_changed"}});
  const auto canonical = VectorBase::canonicalVector(
      context, candidate, paletteFor(to.level), to.frame);
  VectorBase::PlanRequest wanted;
  wanted.strokesAdded = plan.count;
  for (int index = 0; index < plan.count; ++index) {
    const int id = canonical.image->getStroke(plan.before + index)->getId();
    wanted.touchedIds.insert(id);
    wanted.roleRequestedIds.insert(id);
  }
  const auto vp = VectorBase::vectorPlan(*to.image, *canonical.image, wanted);
  const int regions = int(copied.size());
  if (request.dryRun)
    return copyResult(params, to.image, plan, vp, regions, false, true);
  requireAcceptedPlan(vp.plan, request);
  publish(context, to.level, to.frame, canonical);
  return copyResult(params, canonical.image, plan, vp, regions, true, false);
}

}  // namespace

namespace {

QJsonObject handleSchema() {
  return {{"type", "string"},
          {"minLength", 1},
          {"maxLength", 128},
          {"pattern", "^[A-Za-z0-9_-]+$"}};
}

QJsonObject drawingEnd(const QStringList& extra) {
  QJsonObject properties{{"level_id", handleSchema()},
                         {"drawing_id", drawingIdentity(kMaxVectorFrame)}};
  QJsonArray required{"level_id", "drawing_id"};
  for (const QString& name : extra) required.append(name);
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties", properties},
          {"required", required}};
}

QJsonObject numberSchema(double minimum, double maximum) {
  return {{"type", "number"}, {"minimum", minimum}, {"maximum", maximum}};
}

QJsonObject widthSchema() {
  const QJsonObject knot{
      {"type", "object"},
      {"additionalProperties", false},
      {"properties", QJsonObject{{"position", numberSchema(0, 1)},
                                 {"radius", numberSchema(WidthProfile::MinThickness,
                                                     kMaxThickness)}}},
      {"required", QJsonArray{"position", "radius"}}};
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties",
           QJsonObject{{"uniform_radius",
                        numberSchema(WidthProfile::MinThickness, kMaxThickness)},
                       {"profile", boundedArray(knot, 2, 256)}}}};
}

void addConsequenceInputs(QJsonObject& properties) {
  const auto consequences =
      consequenceInputProperties(VectorBase::vectorLossKinds());
  for (auto it = consequences.begin(); it != consequences.end(); ++it)
    properties.insert(it.key(), it.value());
}

QJsonObject roleSetOperation() {
  QJsonObject properties = target();
  properties.insert("drawing_id", drawingIdentity(kMaxVectorFrame));
  properties.insert("sharing", choice({"all_exposures"}));
  properties.insert("action",
                    choice({"to_colour_art", "to_line_art", "move_to_underlay",
                            "move_to_overlay", "create_colour_art_copies"}));
  properties.insert("stroke_indices",
                    boundedArray(range(0, kMaxStrokes - 1), 1, 128));
  properties.insert(
      "selection_id",
      QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 128}});
  properties.insert("width", widthSchema());
  addConsequenceInputs(properties);
  return operation(
      "vector.role.set",
      "Change art roles: make strokes Colour Art (radius 0, kept by fills, "
      "skipped by renders) or Line Art (width: uniform_radius or a profile "
      "of radii by normalized arc position, never below 0.05), move complete "
      "flat groups or ungrouped Line Art below the first or above the last "
      "Colour Art stroke (Underlay, Overlay), or add native Colour Art "
      "copies of every Line Art stroke below everything (the native copies "
      "remove the regions their originals bound; the plan names the paint "
      "lost). Targets are "
      "stroke_indices or a selection_id. Hidden strokes, shifted roles of "
      "other strokes, region changes and strokes newly covered by fills come "
      "back as a plan; unrequested ones need plan_digest and accept_losses. "
      "Viewer-only role hiding is editor view state and is not offered.",
      properties,
      {"document_id", "level_id", "drawing_id", "sharing", "action"}, true);
}

QJsonObject strokesCopyOperation() {
  QJsonObject source = drawingEnd({"first_index", "count"});
  QJsonObject fields = source.value("properties").toObject();
  fields.insert("first_index", range(0, kMaxStrokes - 1));
  fields.insert("count", range(1, kMaxStrokes));
  source.insert("properties", fields);
  QJsonObject destination = drawingEnd({"position"});
  fields                  = destination.value("properties").toObject();
  fields.insert("position", choice({"top", "bottom", "before_index"}));
  fields.insert("before_index", range(0, kMaxStrokes));
  destination.insert("properties", fields);
  const QJsonObject mapping{
      {"type", "object"},
      {"additionalProperties", false},
      {"properties", QJsonObject{{"from", range(0, kMaxStyles - 1)},
                                 {"to", range(0, kMaxStyles - 1)}}},
      {"required", QJsonArray{"from", "to"}}};
  QJsonObject properties{
      {"document_id", typed("string")},
      {"sharing", choice({"all_exposures"})},
      {"source", source},
      {"destination", destination},
      {"offset",
       QJsonObject{
           {"type", "object"},
           {"additionalProperties", false},
           {"properties",
            QJsonObject{{"x", numberSchema(-kMaxCoordinate, kMaxCoordinate)},
                        {"y", numberSchema(-kMaxCoordinate, kMaxCoordinate)}}},
           {"required", QJsonArray{"x", "y"}}}},
      {"style_map", boundedArray(mapping, 0, 256)}};
  addConsequenceInputs(properties);
  return operation(
      "vector.strokes.copy",
      "Copy complete flat groups or ungrouped strokes, with their "
      "membership, outline, width, opacity and region paint, into the same "
      "or another vector drawing at its top, bottom or a root boundary "
      "(before_index), optionally offset. Within one level styles stay; from "
      "another level every used style maps to an existing destination style "
      "through style_map or the same id. No clipboard and no palette change; "
      "region effects in the destination come back as a plan.",
      properties, {"document_id", "sharing", "source", "destination"}, true);
}

}  // namespace

void vectorRolesCatalog(QJsonArray& tools) {
  tools.append(roleSetOperation());
  tools.append(strokesCopyOperation());
}

void addVectorRolesHandlers(DrawingHandlers& handlers) {
  handlers.insert({{"vector.role.set", setVectorRole},
                   {"vector.strokes.copy", copyVectorStrokes}});
}

}  // namespace DrawingCommon
}  // namespace GroundzeroAutomation
