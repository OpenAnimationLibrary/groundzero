#include "automation.h"
#include "automation_vector_groups.h"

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

#include <array>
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
    // Not take(): Qt 5.15.2's QJsonObject::take does not detach first, so it
    // would empty the digest in `structure` too.
    QJsonObject span = value.toObject();
    require(span.value("content_digest").toString().startsWith("sha256:"),
            "A group span has no content digest");
    span.remove("content_digest");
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
  require(result.value("write_admission").toBool() &&
              result.value("unsupported_reasons").toArray().isEmpty() &&
              result.value("write_depth_limit").toInt() == 8,
          "A canonical nested drawing admits writes up to depth 8");
  require(image->enterGroup(0), "Could not enter the native fixture group");
  const int entered        = image->isInsideGroup();
  const auto enteredResult = inspect(context, target);
  require(enteredResult.value("inside_group_depth").toInt() == entered,
          "Structure inspection lost the current native group context");
  require(spans(enteredResult) == expected,
          "Entered context must not change reported absolute group spans");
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

QJsonObject drawingCall(Context& context, const QString& method,
                 const QJsonObject& params) {
  return executeDrawing(context, method, params).toObject();
}

QJsonObject sharedWrite(QJsonObject params) {
  params.insert("sharing", "all_exposures");
  return params;
}

TStroke* lineStroke(double y, double thickness, int style = 1) {
  auto* stroke = new TStroke(std::vector<TThickPoint>{
      {-20, y, thickness}, {0, y, thickness}, {20, y, thickness}});
  stroke->setStyle(style);
  return stroke;
}

TStroke* squareStroke(double x, double y, double size, double thickness) {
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

QStringList strokeRoles(Context& context, const QJsonObject& target) {
  QJsonObject read = target;
  read.insert("limit", 128);
  QStringList result;
  for (const auto& stroke :
       drawingCall(context, "vector.inspect", read).value("strokes").toArray())
    result.append(stroke.toObject().value("role").toString());
  return result;
}

QJsonArray unrequestedKinds(const QJsonObject& plan) {
  return plan.value("unrequested").toArray();
}

// A write through its dry run: the plan's unrequested kinds are reported on
// stderr for the probe and accepted.
QJsonObject acceptedWrite(Context& context, const QString& method,
                     QJsonObject params, const char* probe) {
  auto preview = params;
  preview.insert("dry_run", true);
  const auto dry  = drawingCall(context, method, preview);
  const auto plan = dry.value("plan").toObject();
  if (qEnvironmentVariableIsSet("GROUNDZERO_VECTOR_PROBES"))
    std::cerr << "probe " << probe << ": unrequested "
              << QJsonDocument(unrequestedKinds(plan))
                     .toJson(QJsonDocument::Compact)
                     .toStdString()
              << " regions "
              << QJsonDocument(plan.value("regions").toObject())
                     .toJson(QJsonDocument::Compact)
                     .toStdString()
              << '\n';
  if (!unrequestedKinds(plan).isEmpty()) {
    params.insert("plan_digest", dry.value("plan_digest"));
    params.insert("accept_losses", unrequestedKinds(plan));
  }
  return drawingCall(context, method, params);
}

// A role change that makes Line Art Underlay and Overlay is refused until
// its plan is quoted; the dry run changes nothing (DRW-06 F2). Underlay and
// Overlay exist only once Line Art lies between two Colour Art strokes.
void testRoleShiftNeedsPlan(Context& context) {
  auto& document    = context.addDocument(std::make_unique<ToonzScene>());
  const auto target = makeDrawing(context, document);
  const auto image  = nativeImage(document, target);
  for (double y : {-10.0, 0.0, 10.0, 20.0}) image->addStroke(lineStroke(y, 1));
  auto params = sharedWrite(target);
  params.insert("action", "to_colour_art");
  params.insert("stroke_indices", QJsonArray{1});
  require(drawingCall(context, "vector.role.set", params).value("changed").toBool(),
          "One Colour Art stroke shifts no role");
  params.insert("stroke_indices", QJsonArray{3});
  rejects(context, "losses_not_accepted",
          [&] { drawingCall(context, "vector.role.set", params); });
  require(strokeRoles(context, target) ==
              QStringList({"line_art", "colour_art", "line_art", "line_art"}),
          "A refused role change changed roles");
  auto preview = params;
  preview.insert("dry_run", true);
  context.resetMutationStarted();
  const auto dry = drawingCall(context, "vector.role.set", preview);
  require(!context.mutationStarted() && !dry.value("changed").toBool(),
          "A role dry run published");
  const auto plan = dry.value("plan").toObject();
  require(unrequestedKinds(plan) == QJsonArray{"role_shift"},
          "The role plan must name the shifted roles only");
  require(plan.value("render_visibility").toArray().size() == 1,
          "The target's own hiding is reported, as requested");
  params.insert("plan_digest", dry.value("plan_digest"));
  params.insert("accept_losses", unrequestedKinds(plan));
  const auto done = drawingCall(context, "vector.role.set", params);
  require(done.value("changed").toBool(), "The accepted role change failed");
  require(strokeRoles(context, target) ==
              QStringList({"underlay", "colour_art", "line_art", "colour_art"}),
          "Roles after the accepted change are wrong");
  auto again = sharedWrite(target);
  again.insert("action", "to_colour_art");
  again.insert("stroke_indices", QJsonArray{1, 3});
  require(!drawingCall(context, "vector.role.set", again).value("changed").toBool(),
          "to_colour_art on Colour Art must be a no-op");
  again.insert("action", "to_line_art");
  rejects(context, "invalid_params",
          [&] { drawingCall(context, "vector.role.set", again); });
  again.insert("width", QJsonObject{{"uniform_radius", 2.5}});
  again.insert("stroke_indices", QJsonArray{0});
  rejects(context, "unsupported_target",
          [&] { drawingCall(context, "vector.role.set", again); });
  context.removeDocument(document.id);
}

// to_line_art gives each control point the profile's radius at its
// normalized arc position, never below 0.05 (DRW-08 F2).
void testLineArtProfile(Context& context) {
  auto& document    = context.addDocument(std::make_unique<ToonzScene>());
  const auto target = makeDrawing(context, document);
  nativeImage(document, target)->addStroke(lineStroke(0, 0));
  auto params = sharedWrite(target);
  params.insert("action", "to_line_art");
  params.insert("stroke_indices", QJsonArray{0});
  params.insert(
      "width",
      QJsonObject{{"profile",
                   QJsonArray{QJsonObject{{"position", 0}, {"radius", 0.05}},
                              QJsonObject{{"position", 1}, {"radius", 4}}}}});
  drawingCall(context, "vector.role.set", params);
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
// zero radius. A copy lies exactly on its original; that used to drop the
// region the original bounded, in memory and after reopen alike (BUGS.md
// M34). The region and its paint now stay, so the plan names no lost paint.
// Copies of open strokes change no region.
void testColourArtCopies(Context& context) {
  auto& document    = context.addDocument(std::make_unique<ToonzScene>());
  const auto target = makeDrawing(context, document);
  const auto image  = nativeImage(document, target);
  image->addStroke(squareStroke(-5, -5, 10, 1));
  image->addStroke(lineStroke(20, 1));
  image->addStroke(lineStroke(30, 1));
  image->group(1, 2);
  require(regionStyle(image, TPointD(0, 0)) >= 0, "Fixture has no region");
  image->fill(TPointD(0, 0), 1);
  auto params = sharedWrite(target);
  params.insert("action", "create_colour_art_copies");
  const auto result =
      acceptedWrite(context, "vector.role.set", params, "P-VW-10 painted copies");
  require(!unrequestedKinds(result.value("plan").toObject())
               .contains(QJsonValue(QString("painted_region_lost"))),
          "The copies' plan names the paint as lost");
  require(regionStyle(nativeImage(document, target), TPointD(0, 0)) == 1,
          "The copies took the paint off the region they lie on");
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
  require(!drawingCall(context, "vector.role.set", params).value("changed").toBool(),
          "Copies of drawings with copies must be a no-op");
  auto& open       = context.addDocument(std::make_unique<ToonzScene>());
  const auto lines = makeDrawing(context, open);
  for (double y : {0.0, 10.0}) nativeImage(open, lines)->addStroke(lineStroke(y, 1));
  auto plain = sharedWrite(lines);
  plain.insert("action", "create_colour_art_copies");
  const auto copied = drawingCall(context, "vector.role.set", plain);
  require(copied.value("added").toInt() == 2 &&
              unrequestedKinds(copied.value("plan").toObject()).isEmpty(),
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
  image->addStroke(lineStroke(-10, 1));
  image->addStroke(lineStroke(-5, 1));
  image->addStroke(lineStroke(0, 0));
  image->group(0, 2);
  auto params = sharedWrite(target);
  params.insert("action", "move_to_overlay");
  params.insert("stroke_indices", QJsonArray{0});
  rejects(context, "unsupported_grouping",
          [&] { drawingCall(context, "vector.role.set", params); });
  params.insert("stroke_indices", QJsonArray{0, 1});
  const auto moved =
      acceptedWrite(context, "vector.role.set", params, "VR overlay move");
  require(moved.value("targets").toArray() == QJsonArray({1, 2}),
          "The group must move above the Colour Art");
  require(strokeRoles(context, target) ==
              QStringList({"colour_art", "line_art", "line_art"}),
          "A move above all Colour Art is plain Line Art");
  require(nativeImage(document, target)->getGroupDepth(1) == 1,
          "The moved group lost its membership");
  auto none = sharedWrite(target);
  none.insert("action", "move_to_underlay");
  none.insert("stroke_indices", QJsonArray{1, 2});
  auto* drawing = nativeImage(document, target).getPointer();
  for (int point = 0; point < 3; ++point) {
    TThickPoint control = drawing->getStroke(0)->getControlPoint(point);
    control.thick       = 1;
    drawing->getStroke(0)->setControlPoint(point, control);
  }
  rejects(context, "unsupported_target",
          [&] { drawingCall(context, "vector.role.set", none); });
  context.removeDocument(document.id);
}

QJsonObject copyEndOf(const QJsonObject& target) {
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
  image->addStroke(squareStroke(-5, -5, 10, 1));
  image->addStroke(lineStroke(20, 1));
  image->group(0, 2);
  image->findRegions();
  image->fill(TPointD(0, 0), 1);
  auto* palette    = document.level(target.value("level_id").toString())
                         ->getSimpleLevel()
                         ->getPalette();
  const int styles = palette->getStyleCount();
  QJsonObject from = copyEndOf(source);
  from.insert("first_index", 0);
  from.insert("count", 1);
  QJsonObject to = copyEndOf(target);
  to.insert("position", "top");
  QJsonObject params{{"document_id", document.id},
                     {"sharing", "all_exposures"},
                     {"source", from},
                     {"destination", to}};
  rejects(context, "unsupported_grouping",
          [&] { drawingCall(context, "vector.strokes.copy", params); });
  from.insert("count", 2);
  params.insert("source", from);
  params.insert("offset", QJsonObject{{"x", 30}, {"y", 0}});
  params.insert("style_map", QJsonArray{QJsonObject{{"from", 1}, {"to", 1}}});
  const auto result =
      acceptedWrite(context, "vector.strokes.copy", params, "P-VW-11 copy");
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
          [&] { drawingCall(context, "vector.strokes.copy", same); });
  context.removeDocument(document.id);
}

// P-VW-12: stage space conjugates by the column placement the editor's
// selection tool uses (TXsheet::getPlacement) under a rotated pegbar.
void testStageSpace(Context& context) {
  auto& document    = context.addDocument(std::make_unique<ToonzScene>());
  const auto target = makeDrawing(context, document);
  const auto image  = nativeImage(document, target);
  image->addStroke(lineStroke(0, 1));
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
  auto params = sharedWrite(target);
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
  const auto result = drawingCall(context, "vector.transform", params);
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

// ---- Nested-group writes (w5-nested-groups NG-1 to NG-3) -----------------

QJsonObject groupWrite(const QJsonObject& target, int first, int depth,
                       int count = -1, int before = -1) {
  auto params = sharedWrite(target);
  params.insert("first_index", first);
  if (depth >= 0) params.insert("parent_depth", depth);
  if (count >= 0) params.insert("count", count);
  if (before >= 0) params.insert("before_index", before);
  return params;
}

QJsonArray spanList(std::initializer_list<std::array<int, 4>> rows) {
  QJsonArray result;
  int index = 0;
  for (const auto& row : rows)
    result.append(QJsonObject{
        {"index", index++},
        {"parent_index", row[0] < 0 ? QJsonValue() : QJsonValue(row[0])},
        {"first_index", row[1]},
        {"count", row[2]},
        {"depth", row[3]}});
  return result;
}

QString refusalReason(Context& context, const QString& method,
                      const QJsonObject& params, const QString& code) {
  QString reason;
  rejects(context, code, [&] {
    try {
      drawingCall(context, method, params);
    } catch (const Error& error) {
      reason = error.details.value("reason").toString();
      throw;
    }
  });
  return reason;
}

// NG-1 (DRW-06 F1, nested half): a split group, as an older editor's move
// of a subgroup out of its parent left one, is reported and refuses every
// write without reordering anything. canMoveStrokes now refuses that move,
// so the drawing is built as the move left it: the stroke outside the group
// is put back between the parent's halves. An interleaved group cannot be
// built natively (see P-NG-6); its rule is checked by the model's property
// case.
void testInterleavedRefusedWithoutReorder(Context& context) {
  auto& document   = context.addDocument(std::make_unique<ToonzScene>());
  const auto split = makeDrawing(context, document);
  const auto moved = nativeImage(document, split);
  addNativeStrokes(moved, 5);
  moved->group(1, 2);
  moved->group(0, 3);
  require(!moved->canMoveStrokes(1, 2, 4),
          "A move that splits the parent group is admitted");
  VIStroke* outside = cloneVIStroke(moved->getVIStroke(3));
  delete moved->removeStroke(3, false);
  moved->insertStrokeAt(outside, 1, false);
  const auto result = inspect(context, split);
  require(result.value("unsupported_reasons").toArray() ==
                  QJsonArray{"split_group"} &&
              !result.value("write_admission").toBool(),
          "A split group must be reported");
  rejectEveryWrite(context, split);
  context.removeDocument(document.id);
}

// NG-2: root writes on nested drawings; a root group over whole groups
// nests them (D-NG-9).
void testNestedRootWrites(Context& context) {
  auto& document    = context.addDocument(std::make_unique<ToonzScene>());
  const auto target = makeDrawing(context, document);
  addNativeStrokes(nativeImage(document, target), 6);
  drawingCall(context, "vector.group.create", groupWrite(target, 0, -1, 2));
  drawingCall(context, "vector.group.create", groupWrite(target, 2, -1, 2));
  auto result =
      drawingCall(context, "vector.group.create", groupWrite(target, 0, 0, 4));
  require(
      spans(result) == spanList({{-1, 0, 4, 1}, {0, 0, 2, 2}, {0, 2, 2, 2}}),
      "A root group over two groups must nest them");
  require(refusalReason(context, "vector.group.create",
                        groupWrite(target, 0, -1, 1),
                        "unsupported_grouping") == "partial_group",
          "A range inside a group needs its parent_depth");
  result = drawingCall(context, "vector.order.move", groupWrite(target, 0, -1, 4, 6));
  require(
      spans(result) == spanList({{-1, 2, 4, 1}, {0, 2, 2, 2}, {0, 4, 2, 2}}),
      "A nested root group moves whole");
  result = drawingCall(context, "vector.group.remove", groupWrite(target, 2, -1));
  require(spans(result) == spanList({{-1, 2, 2, 1}, {-1, 4, 2, 1}}),
          "Removing a root group lifts its children");
  context.removeDocument(document.id);
}

// N {A {0, 1}, B {2, 3}, own 4 5 6}, then an ungrouped stroke 7.
QJsonObject nestedFixture(Context& context, Document& document) {
  const auto target = makeDrawing(context, document);
  const auto image  = nativeImage(document, target);
  addNativeStrokes(image, 8);
  image->group(0, 2);
  image->group(2, 2);
  image->group(0, 7);
  return target;
}

// NG-3: create, remove and move inside a group, and every refusal leaves
// the drawing as it was.
void testParentDepthWrites(Context& context) {
  auto& document    = context.addDocument(std::make_unique<ToonzScene>());
  const auto target = nestedFixture(context, document);
  const QJsonArray start =
      spanList({{-1, 0, 7, 1}, {0, 0, 2, 2}, {0, 2, 2, 2}});
  require(spans(inspect(context, target)) == start, "Unexpected fixture");
  auto result =
      drawingCall(context, "vector.group.create", groupWrite(target, 0, 1, 4));
  require(
      spans(result) ==
          spanList({{-1, 0, 7, 1}, {0, 0, 4, 2}, {1, 0, 2, 3}, {1, 2, 2, 3}}),
      "A group inside a group nests its children");
  result = drawingCall(context, "vector.group.remove", groupWrite(target, 0, 1));
  require(spans(result) == start, "Removing it restores the tree");
  result = drawingCall(context, "vector.order.move", groupWrite(target, 2, 1, 2, 0));
  require(
      spans(result) == spanList({{-1, 0, 7, 1}, {0, 0, 2, 2}, {0, 2, 2, 2}}) &&
          result.value("order_mapping")
                  .toArray()[2]
                  .toObject()
                  .value("index") == 0,
      "A subgroup moves among its siblings");
  const auto before = inspect(context, target);
  const std::vector<std::pair<QJsonObject, QString>> refused{
      {groupWrite(target, 0, 1, 7), "single_child_group"},
      {groupWrite(target, 5, 1, 1), "interleaved_strokes"},
      {groupWrite(target, 1, 1, 2), "partial_group"}};
  for (const auto& [params, reason] : refused)
    require(refusalReason(context, "vector.group.create", params,
                          "unsupported_grouping") == reason,
            "A nested create was refused for another reason");
  require(refusalReason(context, "vector.order.move",
                        groupWrite(target, 0, 1, 2, 8),
                        "unsupported_grouping") == "cross_group_move",
          "A move out of the container must be refused");
  require(refusalReason(context, "vector.order.move",
                        groupWrite(target, 4, 1, 1, 1),
                        "unsupported_grouping") == "split_destination",
          "A move into a sibling group must be refused");
  require(refusalReason(context, "vector.order.move",
                        groupWrite(target, 0, 1, 2, 5),
                        "unsupported_grouping") == "interleaved_strokes",
          "A move between own strokes must be refused");
  require(inspect(context, target) == before, "A refusal changed the tree");
  context.removeDocument(document.id);
}

// Depth 8 is the deepest a write leaves (D-NG-3).
void testWriteDepthLimit(Context& context) {
  auto& document    = context.addDocument(std::make_unique<ToonzScene>());
  const auto target = makeDrawing(context, document);
  const auto image  = nativeImage(document, target);
  addNativeStrokes(image, 2);
  for (int depth = 0; depth < 7; ++depth) image->group(0, 1);
  drawingCall(context, "vector.group.create", groupWrite(target, 0, 0, 2));
  require(nativeImage(document, target)->getGroupDepth(0) == 8,
          "A write to depth 8 must succeed");
  auto& deeper      = context.addDocument(std::make_unique<ToonzScene>());
  const auto other  = makeDrawing(context, deeper);
  const auto native = nativeImage(deeper, other);
  addNativeStrokes(native, 2);
  for (int depth = 0; depth < 8; ++depth) native->group(0, 1);
  require(
      refusalReason(context, "vector.group.create", groupWrite(other, 0, 0, 2),
                    "resource_limit") == "depth_limit",
      "A write past depth 8 must be refused");
  context.removeDocument(document.id);
  context.removeDocument(deeper.id);
}

// P-NG-8: a subgroup of some of a group's own strokes that bound a painted
// region together is refused; the whole run keeps the paint.
void testNestedPaintedBoundary(Context& context) {
  auto& document    = context.addDocument(std::make_unique<ToonzScene>());
  const auto target = makeDrawing(context, document);
  const auto image  = nativeImage(document, target);
  const std::vector<TPointD> corners{{-5, -5}, {5, -5}, {5, 5}, {-5, 5}};
  for (int side = 0; side < 4; ++side) {
    const TPointD a = corners[side], b = corners[(side + 1) % 4];
    auto* stroke = new TStroke(std::vector<TThickPoint>{
        {a.x, a.y, 1}, {(a.x + b.x) / 2, (a.y + b.y) / 2, 1}, {b.x, b.y, 1}});
    stroke->setStyle(1);
    image->addStroke(stroke);
  }
  image->addStroke(lineStroke(20, 1));
  image->group(4, 1);
  image->group(0, 5);
  require(regionStyle(image, TPointD(0, 0)) >= 0, "Fixture has no region");
  image->fill(TPointD(0, 0), 1);
  require(
      refusalReason(context, "vector.group.create", groupWrite(target, 0, 1, 2),
                    "unsupported_grouping") == "painted_boundary",
      "Splitting a painted boundary must be refused");
  drawingCall(context, "vector.group.create", groupWrite(target, 0, 1, 4));
  require(regionStyle(nativeImage(document, target), TPointD(0, 0)) == 1,
          "The whole boundary run keeps its paint");
  context.removeDocument(document.id);
}

QJsonObject enteredContextOf(const QJsonObject& result) {
  return result.value("entered_context").toObject();
}

// P-NG-7 (DRW-06 F3, detached half): an entered group comes back by its
// member strokes: the same group, else its nearest surviving ancestor.
void testEnteredContextRestoredByMember(Context& context) {
  auto& document    = context.addDocument(std::make_unique<ToonzScene>());
  const auto target = nestedFixture(context, document);
  auto image        = nativeImage(document, target);
  require(image->enterGroup(0) && image->enterGroup(0) &&
              image->isInsideGroup() == 2,
          "Could not enter the fixture's subgroup");
  auto result =
      drawingCall(context, "vector.group.create", groupWrite(target, 2, 1, 5));
  require(enteredContextOf(result) == QJsonObject{{"before_depth", 2},
                                           {"after_depth", 2},
                                           {"restored", "same"}} &&
              nativeImage(document, target)->isInsideGroup() == 2,
          "A write beside the entered group keeps it");
  result = drawingCall(context, "vector.group.remove", groupWrite(target, 0, 1));
  require(enteredContextOf(result) == QJsonObject{{"before_depth", 2},
                                           {"after_depth", 1},
                                           {"restored", "ancestor"}} &&
              nativeImage(document, target)->isInsideGroup() == 1,
          "Removing the entered group enters its parent");
  result = drawingCall(context, "vector.group.create", groupWrite(target, 0, 0, 8));
  require(enteredContextOf(result) == QJsonObject{{"before_depth", 1},
                                           {"after_depth", 2},
                                           {"restored", "same"}},
          "Wrapping the entered group keeps it, one level deeper");
  context.removeDocument(document.id);
}

// Role writes take root and flat-group content only: a target whose group
// holds a nested group, and any target of a drawing inside an entered group,
// are refused before anything is written.
void testRoleWritesRefuseNestedAndEnteredContent(Context& context) {
  auto& document    = context.addDocument(std::make_unique<ToonzScene>());
  const auto target = makeDrawing(context, document);
  const auto image  = nativeImage(document, target);
  for (double y : {-10.0, 0.0, 10.0}) image->addStroke(lineStroke(y, 1));
  image->group(0, 2);
  image->group(0, 3);
  auto params = sharedWrite(target);
  params.insert("action", "to_colour_art");
  params.insert("stroke_indices", QJsonArray{0});
  const auto before = inspect(context, target);
  require(refusalReason(context, "vector.role.set", params,
                        "unsupported_grouping") == "nested_content",
          "A role write in a group that holds a nested group must be refused");
  require(inspect(context, target) == before &&
              strokeRoles(context, target) ==
                  QStringList({"line_art", "line_art", "line_art"}),
          "A refused role write changed the drawing");
  context.removeDocument(document.id);
  auto& open        = context.addDocument(std::make_unique<ToonzScene>());
  const auto flat   = makeDrawing(context, open);
  const auto shown  = nativeImage(open, flat);
  for (double y : {-10.0, 0.0}) shown->addStroke(lineStroke(y, 1));
  shown->group(0, 2);
  require(shown->enterGroup(0), "Could not enter the flat fixture group");
  auto inside = sharedWrite(flat);
  inside.insert("action", "to_colour_art");
  inside.insert("stroke_indices", QJsonArray{0});
  require(refusalReason(context, "vector.role.set", inside,
                        "unsupported_grouping") == "nested_content",
          "A role write inside an entered group must be refused");
  require(strokeRoles(context, flat) == QStringList({"line_art", "line_art"}),
          "A refused role write inside an entered group changed the drawing");
  context.removeDocument(open.id);
}

// G {square 0, H {squares 1, 2}}, every square filled: regions form within
// one group, so square 0 paints alone and H's squares paint a ring and a
// centre.
QJsonObject paintedNest(Context& context, Document& document) {
  const auto target = makeDrawing(context, document);
  const auto image  = nativeImage(document, target);
  for (int index = 0; index < 3; ++index) {
    const double half = 12 - 4 * index;
    image->addStroke(squareStroke(-half, -half, 2 * half, 0.5));
  }
  image->group(1, 2);
  image->group(0, 3);
  image->findRegions();
  for (double x : {10.0, 6.0, 0.0}) image->fill(TPointD(x, 0), 1);
  return target;
}

// Where each pre-edit stroke went; native ids differ between documents.
QJsonArray placesOf(const QJsonObject& result) {
  QJsonArray places;
  for (const QJsonValue& row : result.value("order_mapping").toArray())
    places.append(row.toObject().value("index"));
  return places;
}

QString drawingDigest(Context& context, const QJsonObject& target) {
  return drawingCall(context, "drawing.inspect", target)
      .value("content_digest")
      .toString();
}

// The stepwise redo (AM-NG-1-8) is reached through the test hook and
// publishes exactly the drawing the regions-once path publishes: the same
// tree, order and canonical digest, which a saved package records and its
// reopen compares.
void testStepwiseRedoMatchesRegionsOnce(Context& context) {
  auto& once        = context.addDocument(std::make_unique<ToonzScene>());
  auto& stepwise    = context.addDocument(std::make_unique<ToonzScene>());
  const auto first  = paintedNest(context, once);
  const auto second = paintedNest(context, stepwise);
  require(drawingDigest(context, first) == drawingDigest(context, second),
          "The two fixtures differ");
  const int before = DrawingCommon::stepwiseGroupWrites();
  const auto quick =
      drawingCall(context, "vector.group.create", groupWrite(first, 0, 1, 1));
  require(DrawingCommon::stepwiseGroupWrites() == before,
          "A write that keeps its paint must not need the stepwise redo");
  DrawingCommon::forceStepwiseGroupWrites(true);
  QJsonObject slow;
  try {
    slow = drawingCall(context, "vector.group.create",
                       groupWrite(second, 0, 1, 1));
  } catch (...) {
    DrawingCommon::forceStepwiseGroupWrites(false);
    throw;
  }
  DrawingCommon::forceStepwiseGroupWrites(false);
  require(DrawingCommon::stepwiseGroupWrites() == before + 1,
          "The forced write did not take the stepwise redo");
  require(spans(slow) == spans(quick) && placesOf(slow) == placesOf(quick),
          "The stepwise redo built another tree or order");
  require(drawingDigest(context, first) == drawingDigest(context, second),
          "The stepwise redo published another drawing");
  require(regionStyle(nativeImage(stepwise, second), TPointD(10, 0)) == 1,
          "The stepwise redo lost the outer square's paint");
  context.removeDocument(once.id);
  context.removeDocument(stepwise.id);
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
  testInterleavedRefusedWithoutReorder(context);
  testNestedRootWrites(context);
  testParentDepthWrites(context);
  testWriteDepthLimit(context);
  testNestedPaintedBoundary(context);
  testEnteredContextRestoredByMember(context);
  testRoleWritesRefuseNestedAndEnteredContent(context);
  testStepwiseRedoMatchesRegionsOnce(context);
}

}  // namespace GroundzeroAutomation
