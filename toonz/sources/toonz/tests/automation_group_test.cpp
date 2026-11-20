#include "automation.h"

#include "tools/artlayer.h"

#include "tdoubleparam.h"
#include "tpalette.h"
#include "tregion.h"
#include "tstroke.h"
#include "tvectorimage.h"
#include "toonz/levelproperties.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/tstageobjecttree.h"
#include "toonz/txshcell.h"
#include "toonz/txshcolumn.h"
#include "toonz/txsheet.h"
#include "toonz/txshsimplelevel.h"

#include <QJsonDocument>

#include <cmath>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

namespace GroundzeroAutomation {
namespace {

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

QJsonObject makeDrawing(Context& context, Document& document,
                        const QString& name = "Native group fixture") {
  const auto level =
      executeScene(
          context, "level.create",
          {{"document_id", document.id}, {"name", name}, {"format", "vector"}})
          .toObject();
  const QJsonObject target{
      {"document_id", document.id},
      {"level_id", level.value("level_id")},
      {"drawing_id", QJsonObject{{"number", 1}, {"suffix", ""}}}};
  auto create = target;
  create.insert("format", "vector");
  executeDrawing(context, "drawing.create", create);
  return target;
}

TVectorImageP nativeImage(Document& document, const QJsonObject& target) {
  auto* level =
      document.level(target.value("level_id").toString())->getSimpleLevel();
  return level->getFrame(TFrameId(1), false);
}

void addNativeStrokes(const TVectorImageP& image, int count) {
  for (int index = 0; index < count; ++index) {
    const double x = index * 10;
    auto* stroke   = new TStroke(
        std::vector<TThickPoint>{{x, 0, 1}, {x + 2, 3, 1}, {x + 4, 0, 1}});
    stroke->setStyle(1);
    image->addStroke(stroke);
  }
}

QJsonObject inspect(Context& context, const QJsonObject& target) {
  return executeDrawing(context, "vector.structure", target).toObject();
}

// The spans without their content digests, which each span must carry.
QJsonArray spans(const QJsonObject& structure) {
  QJsonArray result;
  for (const QJsonValue& value : structure.value("groups").toArray()) {
    QJsonObject span = value.toObject();
    require(span.take("content_digest").toString().startsWith("sha256:"),
            "A group span has no content digest");
    result.append(span);
  }
  return result;
}

void rejects(Context& context, const QString& code,
             const std::function<void()>& operation) {
  context.resetMutationStarted();
  try {
    operation();
  } catch (const Error& error) {
    require(error.code == code,
            "Group rejection returned the wrong error code");
    require(!context.mutationStarted(),
            "Group rejection crossed the publication boundary");
    return;
  }
  throw std::runtime_error(
      ("Invalid native group request unexpectedly succeeded; expected " + code)
          .toStdString());
}

void rejectEveryWrite(Context& context, const QJsonObject& target) {
  auto params = target;
  params.insert("sharing", "all_exposures");
  params.insert("first_index", 0);
  const auto before = inspect(context, target);
  rejects(context, "unsupported_grouping",
          [&] { executeDrawing(context, "vector.group.remove", params); });
  params.insert("count", 1);
  rejects(context, "unsupported_grouping",
          [&] { executeDrawing(context, "vector.group.create", params); });
  params.insert("before_index", 0);
  rejects(context, "unsupported_grouping",
          [&] { executeDrawing(context, "vector.order.move", params); });
  require(inspect(context, target) == before,
          "Rejected group writes changed native structure");
}

void testNestedInspection(Context& context) {
  auto& document    = context.addDocument(std::make_unique<ToonzScene>());
  const auto target = makeDrawing(context, document);
  const auto image  = nativeImage(document, target);
  addNativeStrokes(image, 5);
  image->group(2, 2);
  image->group(0, 5);
  const auto result = inspect(context, target);
  const QJsonArray expected{QJsonObject{{"index", 0},
                                        {"parent_index", QJsonValue::Null},
                                        {"first_index", 0},
                                        {"count", 5},
                                        {"depth", 1}},
                            QJsonObject{{"index", 1},
                                        {"parent_index", 0},
                                        {"first_index", 3},
                                        {"count", 2},
                                        {"depth", 2}}};
  require(spans(result) == expected,
          "Nested inspection must report exact native parent spans after "
          "native rearrangement");
  require(!result.value("write_admission").toBool(),
          "Nested drawing incorrectly admits writes");
  require(result.value("unsupported_reasons").toArray() ==
              QJsonArray{"nested_groups"},
          "Nested drawing must report the concrete unsupported reason");
  rejectEveryWrite(context, target);
  require(image->enterGroup(0), "Could not enter the native fixture group");
  const int entered        = image->isInsideGroup();
  const auto enteredResult = inspect(context, target);
  require(enteredResult.value("inside_group_depth").toInt() == entered,
          "Structure inspection lost the current native group context");
  require(spans(enteredResult) == expected,
          "Entered context must not change reported absolute group spans");
  rejectEveryWrite(context, target);
  require(image->isInsideGroup() == entered,
          "Rejected writes changed entered group context");
  context.removeDocument(document.id);
}

void testDepthLimit(Context& context) {
  auto& document    = context.addDocument(std::make_unique<ToonzScene>());
  const auto target = makeDrawing(context, document);
  const auto image  = nativeImage(document, target);
  addNativeStrokes(image, 1);
  for (int depth = 0; depth < 16; ++depth) image->group(0, 1);
  require(inspect(context, target).value("groups").toArray().size() == 16,
          "The admitted depth boundary must inspect all native groups");
  image->group(0, 1);
  rejects(context, "resource_limit", [&] { inspect(context, target); });
  require(image->getGroupDepth(0) == 17,
          "Depth rejection changed native grouping");
  context.removeDocument(document.id);
}

void testStructureCountBoundary(Context& context) {
  auto& document    = context.addDocument(std::make_unique<ToonzScene>());
  const auto target = makeDrawing(context, document);
  const auto image  = nativeImage(document, target);
  addNativeStrokes(image, 4096);
  require(inspect(context, target).value("stroke_count").toInt() == 4096,
          "Structure must admit exactly 4096 bounded native strokes");
  addNativeStrokes(image, 1);
  rejects(context, "resource_limit", [&] { inspect(context, target); });
  require(image->getStrokeCount() == 4097,
          "Count rejection changed native geometry");
  context.removeDocument(document.id);
}

void testNativeNoOp(Context& context) {
  auto& document   = context.addDocument(std::make_unique<ToonzScene>());
  auto target      = makeDrawing(context, document);
  const auto image = nativeImage(document, target);
  addNativeStrokes(image, 2);
  image->group(0, 2);
  auto* level =
      document.level(target.value("level_id").toString())->getSimpleLevel();
  level->getProperties()->setDirtyFlag(false);
  const auto before = inspect(context, target);
  target.insert("sharing", "all_exposures");
  target.insert("first_index", 0);
  target.insert("count", 2);
  context.resetMutationStarted();
  const auto result =
      executeDrawing(context, "vector.group.create", target).toObject();
  require(!result.value("changed").toBool(),
          "An exact native group must be a no-op");
  require(!context.mutationStarted(),
          "A group no-op must not mark a native mutation");
  require(!level->getProperties()->getDirtyFlag(),
          "A group no-op dirtied the native level");
  require(nativeImage(document, target) == image,
          "A group no-op replaced the native frame");
  require(inspect(context, target) == before,
          "A group no-op changed native structure");
  context.removeDocument(document.id);
}

void testGroupCountBoundary(Context& context) {
  auto& document    = context.addDocument(std::make_unique<ToonzScene>());
  const auto target = makeDrawing(context, document);
  const auto image  = nativeImage(document, target);
  addNativeStrokes(image, 257);
  for (int index = 0; index < 256; ++index)
    for (int depth = 0; depth < 16; ++depth) image->group(index, 1);
  require(inspect(context, target).value("groups").toArray().size() == 4096,
          "Structure must admit exactly 4096 bounded native group nodes");
  image->group(256, 1);
  rejects(context, "resource_limit", [&] { inspect(context, target); });
  require(image->getGroupDepth(256) == 1,
          "Group-count rejection changed native membership");
  context.removeDocument(document.id);
}

void testDuplicateNativeIds(Context& context) {
  auto& document    = context.addDocument(std::make_unique<ToonzScene>());
  const auto target = makeDrawing(context, document);
  const auto image  = nativeImage(document, target);
  addNativeStrokes(image, 2);
  image->getStroke(1)->setId(image->getStroke(0)->getId());
  rejects(context, "unsupported_geometry", [&] { inspect(context, target); });
  require(image->getStroke(1)->getId() == image->getStroke(0)->getId(),
          "Ambiguous-identity rejection changed the source stroke IDs");
  context.removeDocument(document.id);
}

// ---- Roles, transforms and flat group copy (w5-vector slice VR) ----------

QJsonObject call(Context& context, const QString& method,
                 const QJsonObject& params) {
  return executeDrawing(context, method, params).toObject();
}

QJsonObject write(QJsonObject params) {
  params.insert("sharing", "all_exposures");
  return params;
}

TStroke* line(double y, double thickness, int style = 1) {
  auto* stroke = new TStroke(std::vector<TThickPoint>{
      {-20, y, thickness}, {0, y, thickness}, {20, y, thickness}});
  stroke->setStyle(style);
  return stroke;
}

TStroke* square(double x, double y, double size, double thickness) {
  auto* stroke =
      new TStroke(std::vector<TThickPoint>{{x, y, thickness},
                                           {x + size / 2, y, thickness},
                                           {x + size, y, thickness},
                                           {x + size, y + size / 2, thickness},
                                           {x + size, y + size, thickness},
                                           {x + size / 2, y + size, thickness},
                                           {x, y + size, thickness},
                                           {x, y + size / 2, thickness},
                                           {x, y, thickness}});
  stroke->setStyle(1);
  stroke->setSelfLoop(true);
  return stroke;
}

int regionStyle(const TVectorImageP& image, const TPointD& point) {
  image->findRegions();
  TRegion* region = image->getRegion(point);
  return region ? region->getStyle() : -1;
}

QStringList roles(Context& context, const QJsonObject& target) {
  QJsonObject read = target;
  read.insert("limit", 128);
  QStringList result;
  for (const auto& stroke :
       call(context, "vector.inspect", read).value("strokes").toArray())
    result.append(stroke.toObject().value("role").toString());
  return result;
}

QJsonArray kinds(const QJsonObject& plan) {
  return plan.value("unrequested").toArray();
}

// A write through its dry run: the plan's unrequested kinds are reported on
// stderr for the probe and accepted.
QJsonObject accepted(Context& context, const QString& method,
                     QJsonObject params, const char* probe) {
  auto preview = params;
  preview.insert("dry_run", true);
  const auto dry  = call(context, method, preview);
  const auto plan = dry.value("plan").toObject();
  if (qEnvironmentVariableIsSet("GROUNDZERO_VECTOR_PROBES"))
    std::cerr << "probe " << probe << ": unrequested "
              << QJsonDocument(kinds(plan))
                     .toJson(QJsonDocument::Compact)
                     .toStdString()
              << " regions "
              << QJsonDocument(plan.value("regions").toObject())
                     .toJson(QJsonDocument::Compact)
                     .toStdString()
              << '\n';
  if (!kinds(plan).isEmpty()) {
    params.insert("plan_digest", dry.value("plan_digest"));
    params.insert("accept_losses", kinds(plan));
  }
  return call(context, method, params);
}

// A role change that makes Line Art Underlay and Overlay is refused until
// its plan is quoted; the dry run changes nothing (DRW-06 F2). Underlay and
// Overlay exist only once Line Art lies between two Colour Art strokes.
void testRoleShiftNeedsPlan(Context& context) {
  auto& document    = context.addDocument(std::make_unique<ToonzScene>());
  const auto target = makeDrawing(context, document);
  const auto image  = nativeImage(document, target);
  for (double y : {-10.0, 0.0, 10.0, 20.0}) image->addStroke(line(y, 1));
  auto params = write(target);
  params.insert("action", "to_colour_art");
  params.insert("stroke_indices", QJsonArray{1});
  require(call(context, "vector.role.set", params).value("changed").toBool(),
          "One Colour Art stroke shifts no role");
  params.insert("stroke_indices", QJsonArray{3});
  rejects(context, "losses_not_accepted",
          [&] { call(context, "vector.role.set", params); });
  require(roles(context, target) ==
              QStringList({"line_art", "colour_art", "line_art", "line_art"}),
          "A refused role change changed roles");
  auto preview = params;
  preview.insert("dry_run", true);
  context.resetMutationStarted();
  const auto dry = call(context, "vector.role.set", preview);
  require(!context.mutationStarted() && !dry.value("changed").toBool(),
          "A role dry run published");
  const auto plan = dry.value("plan").toObject();
  require(kinds(plan) == QJsonArray{"role_shift"},
          "The role plan must name the shifted roles only");
  require(plan.value("render_visibility").toArray().size() == 1,
          "The target's own hiding is reported, as requested");
  params.insert("plan_digest", dry.value("plan_digest"));
  params.insert("accept_losses", kinds(plan));
  const auto done = call(context, "vector.role.set", params);
  require(done.value("changed").toBool(), "The accepted role change failed");
  require(roles(context, target) ==
              QStringList({"underlay", "colour_art", "line_art", "colour_art"}),
          "Roles after the accepted change are wrong");
  auto again = write(target);
  again.insert("action", "to_colour_art");
  again.insert("stroke_indices", QJsonArray{1, 3});
  require(!call(context, "vector.role.set", again).value("changed").toBool(),
          "to_colour_art on Colour Art must be a no-op");
  again.insert("action", "to_line_art");
  rejects(context, "invalid_params",
          [&] { call(context, "vector.role.set", again); });
  again.insert("width", QJsonObject{{"uniform_radius", 2.5}});
  again.insert("stroke_indices", QJsonArray{0});
  rejects(context, "unsupported_target",
          [&] { call(context, "vector.role.set", again); });
  context.removeDocument(document.id);
}

// to_line_art gives each control point the profile's radius at its
// normalized arc position, never below 0.05 (DRW-08 F2).
void testLineArtProfile(Context& context) {
  auto& document    = context.addDocument(std::make_unique<ToonzScene>());
  const auto target = makeDrawing(context, document);
  nativeImage(document, target)->addStroke(line(0, 0));
  auto params = write(target);
  params.insert("action", "to_line_art");
  params.insert("stroke_indices", QJsonArray{0});
  params.insert(
      "width",
      QJsonObject{{"profile",
                   QJsonArray{QJsonObject{{"position", 0}, {"radius", 0.05}},
                              QJsonObject{{"position", 1}, {"radius", 4}}}}});
  call(context, "vector.role.set", params);
  const TStroke& stroke = *nativeImage(document, target)->getStroke(0);
  // PLI keeps a stroke's radii in 255 steps of its widest radius.
  require(stroke.getControlPoint(0).thick > 0 &&
              stroke.getControlPoint(0).thick < 0.1,
          "The profile's first radius is not at the start");
  require(std::abs(stroke.getControlPoint(2).thick - 4) < 0.05,
          "The profile's last radius is not at the end");
  require(!ArtLayer::hasZeroThickness(stroke), "to_line_art left Colour Art");
  context.removeDocument(document.id);
}

// P-VW-10: native Colour Art copies go below everything, ungrouped, with
// zero radius. A copy coincides with its original, and the native region
// computation then drops the region the original bounded, in memory and
// after reopen alike, so the plan names the lost paint (AM-VW-2-1); copies
// of open strokes change no region.
void testColourArtCopies(Context& context) {
  auto& document    = context.addDocument(std::make_unique<ToonzScene>());
  const auto target = makeDrawing(context, document);
  const auto image  = nativeImage(document, target);
  image->addStroke(square(-5, -5, 10, 1));
  image->addStroke(line(20, 1));
  image->addStroke(line(30, 1));
  image->group(1, 2);
  require(regionStyle(image, TPointD(0, 0)) >= 0, "Fixture has no region");
  image->fill(TPointD(0, 0), 1);
  auto params = write(target);
  params.insert("action", "create_colour_art_copies");
  rejects(context, "losses_not_accepted",
          [&] { call(context, "vector.role.set", params); });
  const auto result =
      accepted(context, "vector.role.set", params, "P-VW-10 painted copies");
  require(
      kinds(result.value("plan").toObject()) ==
          QJsonArray({"painted_region_lost", "other_group_regions_changed"}),
      "The copies' plan must name the lost paint");
  require(result.value("added").toInt() == 3 &&
              result.value("targets").toArray() == QJsonArray({0, 1, 2}),
          "Expected three copies below everything");
  const auto after = nativeImage(document, target);
  for (int index = 0; index < 3; ++index)
    require(ArtLayer::hasZeroThickness(*after->getStroke(index)) &&
                after->getGroupDepth(index) == 0,
            "A copy is not ungrouped Colour Art");
  require(after->getGroupDepth(4) == 1 && after->getGroupDepth(5) == 1,
          "The copies changed the existing group");
  require(!call(context, "vector.role.set", params).value("changed").toBool(),
          "Copies of drawings with copies must be a no-op");
  auto& open       = context.addDocument(std::make_unique<ToonzScene>());
  const auto lines = makeDrawing(context, open);
  for (double y : {0.0, 10.0}) nativeImage(open, lines)->addStroke(line(y, 1));
  auto plain = write(lines);
  plain.insert("action", "create_colour_art_copies");
  const auto copied = call(context, "vector.role.set", plain);
  require(copied.value("added").toInt() == 2 &&
              kinds(copied.value("plan").toObject()).isEmpty(),
          "Copies of open strokes have no unrequested consequence");
  context.removeDocument(document.id);
  context.removeDocument(open.id);
}

// Overlay moves complete flat groups above the last Colour Art stroke;
// partial groups and drawings without Colour Art are refused.
void testStackMoves(Context& context) {
  auto& document    = context.addDocument(std::make_unique<ToonzScene>());
  const auto target = makeDrawing(context, document);
  const auto image  = nativeImage(document, target);
  image->addStroke(line(-10, 1));
  image->addStroke(line(-5, 1));
  image->addStroke(line(0, 0));
  image->group(0, 2);
  auto params = write(target);
  params.insert("action", "move_to_overlay");
  params.insert("stroke_indices", QJsonArray{0});
  rejects(context, "unsupported_grouping",
          [&] { call(context, "vector.role.set", params); });
  params.insert("stroke_indices", QJsonArray{0, 1});
  const auto moved =
      accepted(context, "vector.role.set", params, "VR overlay move");
  require(moved.value("targets").toArray() == QJsonArray({1, 2}),
          "The group must move above the Colour Art");
  require(roles(context, target) ==
              QStringList({"colour_art", "line_art", "line_art"}),
          "A move above all Colour Art is plain Line Art");
  require(nativeImage(document, target)->getGroupDepth(1) == 1,
          "The moved group lost its membership");
  auto none = write(target);
  none.insert("action", "move_to_underlay");
  none.insert("stroke_indices", QJsonArray{1, 2});
  auto* drawing = nativeImage(document, target).getPointer();
  for (int point = 0; point < 3; ++point) {
    TThickPoint control = drawing->getStroke(0)->getControlPoint(point);
    control.thick       = 1;
    drawing->getStroke(0)->setControlPoint(point, control);
  }
  rejects(context, "unsupported_target",
          [&] { call(context, "vector.role.set", none); });
  context.removeDocument(document.id);
}

QJsonObject copyEnd(const QJsonObject& target) {
  return {{"level_id", target.value("level_id")},
          {"drawing_id", target.value("drawing_id")}};
}

// P-VW-11: a painted flat group copied to another level keeps its group, its
// paint (mapped style) and the destination palette.
void testStrokesCopy(Context& context) {
  auto& document    = context.addDocument(std::make_unique<ToonzScene>());
  const auto source = makeDrawing(context, document, "Copy source");
  const auto target = makeDrawing(context, document, "Copy destination");
  const auto image  = nativeImage(document, source);
  image->addStroke(square(-5, -5, 10, 1));
  image->addStroke(line(20, 1));
  image->group(0, 2);
  image->findRegions();
  image->fill(TPointD(0, 0), 1);
  auto* palette    = document.level(target.value("level_id").toString())
                         ->getSimpleLevel()
                         ->getPalette();
  const int styles = palette->getStyleCount();
  QJsonObject from = copyEnd(source);
  from.insert("first_index", 0);
  from.insert("count", 1);
  QJsonObject to = copyEnd(target);
  to.insert("position", "top");
  QJsonObject params{{"document_id", document.id},
                     {"sharing", "all_exposures"},
                     {"source", from},
                     {"destination", to}};
  rejects(context, "unsupported_grouping",
          [&] { call(context, "vector.strokes.copy", params); });
  from.insert("count", 2);
  params.insert("source", from);
  params.insert("offset", QJsonObject{{"x", 30}, {"y", 0}});
  params.insert("style_map", QJsonArray{QJsonObject{{"from", 1}, {"to", 1}}});
  const auto result =
      accepted(context, "vector.strokes.copy", params, "P-VW-11 copy");
  require(result.value("groups").toArray() ==
              QJsonArray{QJsonObject{{"first_index", 0}, {"count", 2}}},
          "The copied group must keep its membership");
  require(result.value("regions_copied").toInt() == 1,
          "The copied range forms its one region");
  const auto copied = nativeImage(document, target);
  require(regionStyle(copied, TPointD(30, 0)) == 1, "The copy lost its paint");
  require(palette->getStyleCount() == styles, "The copy changed the palette");
  require(nativeImage(document, source)->getStrokeCount() == 2,
          "The copy changed its source");
  auto same = params;
  same.insert("destination",
              QJsonObject{{"level_id", source.value("level_id")},
                          {"drawing_id", source.value("drawing_id")},
                          {"position", "before_index"},
                          {"before_index", 1}});
  same.remove("style_map");
  rejects(context, "unsupported_grouping",
          [&] { call(context, "vector.strokes.copy", same); });
  context.removeDocument(document.id);
}

// P-VW-12: stage space conjugates by the column placement the editor's
// selection tool uses (TXsheet::getPlacement) under a rotated pegbar.
void testStageSpace(Context& context) {
  auto& document    = context.addDocument(std::make_unique<ToonzScene>());
  const auto target = makeDrawing(context, document);
  const auto image  = nativeImage(document, target);
  image->addStroke(line(0, 1));
  auto* level =
      document.level(target.value("level_id").toString())->getSimpleLevel();
  TXsheet* xsheet = document.scene->getXsheet();
  xsheet->setCell(0, 0, TXshCell(level, TFrameId(1)));
  xsheet->setCell(0, 1, TXshCell(level, TFrameId(1)));
  TStageObject* peg = xsheet->getStageObject(TStageObjectId::PegbarId(0));
  peg->getParam(TStageObject::T_Angle)->setDefaultValue(90);
  peg->getParam(TStageObject::T_X)->setDefaultValue(1);
  xsheet->setStageObjectParent(TStageObjectId::ColumnId(0),
                               TStageObjectId::PegbarId(0));
  auto params = write(target);
  params.insert("coordinate_space", "drawing_native");
  params.insert("thickness_mode", "preserve");
  params.insert("matrix", QJsonObject{{"a11", 1},
                                      {"a12", 0},
                                      {"a13", 10},
                                      {"a21", 0},
                                      {"a22", 1},
                                      {"a23", 0}});
  params.insert("space", "stage");
  params.insert(
      "stage_reference",
      QJsonObject{{"column_id", document.idForColumn(xsheet->getColumn(0))},
                  {"frame", 0}});
  const auto result = call(context, "vector.transform", params);
  const auto matrix = result.value("image_matrix").toObject();
  const TAffine placement =
      xsheet->getPlacement(TStageObjectId::ColumnId(0), 0);
  const TAffine expected = placement.inv() * TTranslation(10, 0) * placement;
  require(std::abs(matrix.value("a13").toDouble() - expected.a13) < 1e-9 &&
              std::abs(matrix.value("a23").toDouble() - expected.a23) < 1e-9,
          "Stage space differs from the editor's column placement");
  require(std::abs(expected.a23 + 10) < 1e-9,
          "A 90 degree pegbar turns a stage x move into a drawing -y move");
  require(result.value("other_exposure_placements_differ").toInt() == 1,
          "The unrotated exposure must count as placed elsewhere");
  require(
      std::abs(
          nativeImage(document, target)->getStroke(0)->getControlPoint(0).y +
          10) < 0.01,
      "The drawing did not move by the image matrix");
  context.removeDocument(document.id);
}

}  // namespace

void runAutomationGroupTests(Context& context) {
  testNestedInspection(context);
  testDepthLimit(context);
  testStructureCountBoundary(context);
  testNativeNoOp(context);
  testGroupCountBoundary(context);
  testDuplicateNativeIds(context);
  testRoleShiftNeedsPlan(context);
  testLineArtProfile(context);
  testColourArtCopies(context);
  testStackMoves(context);
  testStrokesCopy(context);
  testStageSpace(context);
}

}  // namespace GroundzeroAutomation
