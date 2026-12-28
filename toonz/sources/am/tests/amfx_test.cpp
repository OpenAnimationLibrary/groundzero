// Production FX and native-column regression. The vector ink fixture uses
// the renderer's offscreen OpenGL context.
#include "../../stdfx/environmentreflectionfx.cpp"
#include "../../stdfx/imagebasedlightingfx.cpp"
#include "../../stdfx/ammaterialfx.cpp"
#include "../../stdfx/amdistortioncagefx.cpp"
#include "../../stdfx/inklinefx.cpp"
#include "../../stdfx/toonlinefx.cpp"
#include "../../stdfx/surfacesmoothing3dfx.cpp"
#include "../../stdfx/transform3dfx.cpp"
#include "../../stdfx/threepointlightfx.cpp"
#include "../../stdfx/pointlightfx.cpp"
#include "../../stdfx/merge3dfx.cpp"
#include "../../stdfx/multiplemodelsfx.cpp"
#include "../../stdfx/glbmodelfx.cpp"
#include "../../glb/tests/glbfixture.h"
#include "amfixture.h"
#include "../../glb/liverender.h"
#include "../../toonz/liverendercontroller.h"
#include "../../toonz/modelviewerbatch.h"
#include <QElapsedTimer>
#include <QThread>
#include "toonz/txshamlevel.h"
#include "toonz/toonzscene.h"
#include "toonz/txsheet.h"
#include "toonz/txshcell.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/vectoraction.h"
#include "toonz/txsheethandle.h"
#include "toonz/tfxhandle.h"
#include "toonz/scenefx.h"
#include "toonz/fxcommand.h"
#include "toonz/fxdag.h"
#include "toonz/tcolumnfxset.h"
#include "toonz/sceneproperties.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txshzeraryfxcolumn.h"
#include "toonz/tstageobject.h"
#include "toutputproperties.h"
#include "trenderer.h"
#include "tthread.h"
#include "tstream.h"
#include "tparamcontainer.h"
#include "tfxutil.h"
#include "tpalette.h"
#include "tstroke.h"
#include "tvectorimage.h"
#include <QGuiApplication>
#include <QTemporaryDir>
#include <QFile>
#include <iostream>

// An animated linear HDR panorama tests real upstream compute and render
// caches.
class EnvironmentTestImageFx final : public TStandardZeraryFx {
  FX_PLUGIN_DECLARATION(EnvironmentTestImageFx)
public:
  static int computes;
  EnvironmentTestImageFx() { enableComputeInFloat(true); }
  bool doGetBBox(double, TRectD &bbox, const TRenderSettings &) override {
    bbox = TRectD(-4, -2, 4, 2);
    return true;
  }
  bool canHandle(const TRenderSettings &, double) override { return true; }
  bool toBeComputedInLinearColorSpace(bool, bool) const override {
    return true;
  }
  std::string getAlias(double frame,
                       const TRenderSettings &info) const override {
    return "environment-test-image[" + std::to_string(frame) + info.toString() +
           "]";
  }
  void doCompute(TTile &tile, double frame, const TRenderSettings &) override {
    ++computes;
    TRasterFP raster = tile.getRaster();
    if (!raster || !raster->isLinear())
      throw std::runtime_error("environment input lost linear float pixels");
    raster->fill(frame < .5 ? TPixelF(4, 0, 0, 1) : TPixelF(0, 2, 0, 1));
  }
};
int EnvironmentTestImageFx::computes = 0;
FX_PLUGIN_IDENTIFIER(EnvironmentTestImageFx, "environmentTestImageFx")

namespace {
void require(bool condition, const char *message) {
  if (!condition) throw std::runtime_error(message);
}

void testViewerBatch(TXsheet *sheet) {
  const auto source = nativeModelSource(sheet, 0, 0, true, true);
  const auto camera = amModelCamera(sheet, 0);
  const ModelViewer::Batch solid(source, camera, 200, false, 1000000);
  const auto projected = prepareNativeModelGeometry(sheet, 0, 0, true);
  require(source.am && projected && !solid.wireframe &&
              !solid.vertices.empty() &&
              solid.vertices.size() == 3 * projected->triangles.size(),
          "missing filled model batch");
  for (std::size_t i = 0; i < solid.vertices.size(); ++i) {
    const auto &vertex   = solid.vertices[i];
    const auto &expected = projected->triangles[i / 3].vertices[i % 3];
    require(
        vertex.rgba == solid.vertices[i - i % 3].rgba &&
            vertex.rgba[3] == 200 &&
            std::abs(vertex.position[0] - expected[0]) < 1e-5 &&
            std::abs(vertex.position[1] - expected[1]) < 1e-5 &&
            std::abs(vertex.position[2] + solid.center - expected[2]) < 1e-6,
        "flat color, opacity or camera placement lost");
  }
  const ModelViewer::Batch lines(source, camera, 200, true, 1000000);
  const ModelViewer::Batch bounds(source, camera, 200, false, 0);
  require(lines.wireframe && !lines.boundsOnly && bounds.wireframe &&
              bounds.boundsOnly && bounds.vertices.size() == 36 &&
              solid.vertices.front().rgba[0] > 0 &&
              solid.vertices.front().rgba[0] < lines.vertices.front().rgba[0],
          "faceted lighting, explicit lines or large-model limits lost");
  auto changed = source;
  changed.am   = std::make_shared<otam::Mesh>(*source.am);
  auto moved   = source;
  moved.placement[3] += 1;
  auto shifted = camera;
  shifted.pose[3] += 1;
  require(solid.matches(nativeModelSource(sheet, 0, 0, true, true), camera, 200,
                        false, 1000000) &&
              !solid.matches(changed, camera, 200, false, 1000000) &&
              !solid.matches(moved, camera, 200, false, 1000000) &&
              !solid.matches(source, std::nullopt, 200, false, 1000000) &&
              !solid.matches(source, camera, 100, false, 1000000) &&
              !solid.matches(source, shifted, 200, false, 1000000) &&
              !solid.matches(source, camera, 200, true, 1000000) &&
              !solid.matches(source, camera, 200, false, 0),
          "stale or unnecessarily rebuilt Viewer triangles");

  // Deliberately submit the near pane first. The invisible face must not
  // consume the display budget or write depth in front of either pane.
  auto mesh        = std::make_shared<otam::Mesh>();
  const auto layer = [&](double z, float opacity) {
    otam::Triangle face{};
    face.vertices = {{{{-1, -1, z}}, {{1, -1, z}}, {{0, 1, z}}}};
    face.color    = {{1, 0, 0}};
    face.opacity  = opacity;
    mesh->triangles.push_back(face);
  };
  layer(100, .5f);
  layer(500, 0);
  layer(0, 1);
  layer(-100, .25f);
  const NativeModelSource panes{mesh, nullptr, otam::identity()};
  for (bool wireframe : {false, true}) {
    const ModelViewer::Batch batch(panes, AMModelCamera{}, 200, wireframe, 3);
    const auto &v = batch.vertices;
    require(!batch.boundsOnly && batch.opaqueVertices == 3 && v.size() == 9 &&
                v[0].rgba[3] == 200 && v[3].rgba[3] == 50 &&
                v[6].rgba[3] == 100 && v[3].position[2] < v[6].position[2],
            "Viewer lost opaque pass, surface alpha or back-to-front order");
  }
}

// In a scene the column and its cells are read before any FX that reference
// them. A column FX alone cannot identify the level type of its source.
struct RestoredModelFx {
  TXshLevelColumnP column;
  TFxP fx;

  RestoredModelFx(const TFilePath &path, TFx *original) {
    auto *source =
        dynamic_cast<TLevelColumnFx *>(original->getInputPort(0)->getFx());
    require(source && source->getColumn(), "missing model column fixture");
    {
      TOStream out(path);
      out << source->getColumn() << original;
    }
    TIStream in(path);
    TPersist *savedColumn = nullptr;
    TPersist *savedFx     = nullptr;
    in >> savedColumn;
    column = dynamic_cast<TXshLevelColumn *>(savedColumn);
    require(column && isNativeModelColumn(column->getFx()),
            "model column lost its native exposure");
    in >> savedFx;
    fx = dynamic_cast<TFx *>(savedFx);
    require(fx && fx->getInputPortCount() > 0 &&
                fx->getInputPort(0)->getFx() == column->getFx(),
            "restored FX lost its model column connection");
  }
};

void set(TFx &fx, const char *name, double value) {
  auto *parameter =
      dynamic_cast<TDoubleParam *>(fx.getParams()->getParam(name));
  require(parameter, "missing FX parameter");
  parameter->setValue(0, value);
}
double coverage(const TRaster32P &raster) {
  double result = 0;
  for (int y = 0; y < raster->getLy(); ++y)
    for (int x = 0; x < raster->getLx(); ++x) result += raster->pixels(y)[x].m;
  return result;
}
double brightness(const TRaster32P &raster) {
  double result = 0;
  for (int y = 0; y < raster->getLy(); ++y)
    for (int x = 0; x < raster->getLx(); ++x) {
      const auto p = raster->pixels(y)[x];
      result += p.r + p.g + p.b;
    }
  return result;
}
TRaster32P render(ToonzScene &scene, const TRenderSettings &settings,
                  double frame = 0) {
  const TFxP tree =
      buildSceneFx(&scene, scene.getXsheet(), frame,
                   TOutputProperties::AllLevels, 1, false, settings);
  auto *fx = dynamic_cast<TRasterFx *>(tree.getPointer());
  require(fx, "missing scene render tree");
  TRaster32P raster(128, 128);
  TTile tile(raster, TPointD(-64, -64));
  TRenderer renderer(1);
  renderer.enablePrecomputing(false);
  const auto id = TRenderer::buildRenderId();
  renderer.install(id);
  renderer.declareRenderStart(id);
  renderer.declareFrameStart(frame);
  fx->compute(tile, frame, settings);
  renderer.declareFrameEnd(frame);
  renderer.declareRenderEnd(id);
  renderer.uninstall();
  return raster;
}
void testVectorInkLine(const QTemporaryDir &temp) {
  ToonzScene scene;
  scene.setScenePath(TFilePath(temp.filePath("vector-ink.tnz")));
  scene.getProperties()->getOutputProperties()->setFrameRate(24);
  TXshSimpleLevelP level = new TXshSimpleLevel(L"Vector Ink");
  level->setScene(&scene);
  level->setType(PLI_XSHLEVEL);
  level->setPath(TFilePath(temp.filePath("vector-ink.pli")));
  level->setPalette(new TPalette);
  auto *palette  = level->getPalette();
  const int red  = palette->addStyle(TPixel32::Red);
  const int blue = palette->addStyle(TPixel32::Blue);

  TVectorImageP drawing(new TVectorImage);
  drawing->setPalette(palette);
  auto *loop = new TStroke({{-30, -12, 2},
                            {-20, -12, 2},
                            {-10, -12, 2},
                            {-10, 0, 2},
                            {-10, 12, 2},
                            {-20, 12, 2},
                            {-30, 12, 2},
                            {-30, 0, 2},
                            {-30, -12, 2}});
  loop->setSelfLoop();
  loop->setStyle(red);
  drawing->addStroke(loop, false);
  auto *line = new TStroke({{0, 0, 3}, {15, 0, 3}, {30, 0, 3}});
  line->setStyle(red);
  drawing->addStroke(line, false);
  drawing->findRegions();
  drawing->fill(TPointD(-20, 0), blue);
  const TFrameId fid(1);
  level->setFrame(fid, drawing);

  auto *xsheet = scene.getXsheet();
  require(xsheet->setCell(0, 0, TXshCell(level.getPointer(), fid)) &&
              xsheet->setCell(24, 0, TXshCell(level.getPointer(), fid)),
          "expose vector ink drawing");
  auto *column = xsheet->getColumn(0)->getLevelColumn();
  TFxP owner   = new InkLineFx;
  auto &ink    = *static_cast<InkLineFx *>(owner.getPointer());
  require(canConnectFxPort(ink.getInputPort(0), column->getFx()),
          "Ink Line rejected a vector column");
  ink.getInputPort(0)->setFx(column->getFx());

  TRenderSettings info;
  TRectD originalBounds, inkBounds;
  require(ink.doGetBBox(0, originalBounds, info), "vector ink bounds missing");
  set(ink, "startWidth", 12);
  require(ink.doGetBBox(0, inkBounds, info) &&
              inkBounds.getLx() > originalBounds.getLx(),
          "vector ink bounds did not grow with the profile width");

  auto action = VectorAction::forDrawing(drawing);
  VectorAction::Offsets offsets;
  for (int i = 0; i < line->getControlPointCount(); ++i)
    offsets[{1, i}] = TPointD(0, 24);
  action.setKeys(1, offsets);
  column->setVectorAction(
      {level.getPointer(), fid, TFilePath(temp.filePath("vector-ink.vact")), 0,
       std::make_shared<const VectorAction>(std::move(action))});
  TRectD posedBounds;
  require(
      ink.doGetBBox(24, posedBounds, info) && posedBounds.y1 > inkBounds.y1 + 5,
      "vector ink bounds ignored the current Action pose");

#if defined(LINUX) || defined(FREEBSD)
  // The native vector rasterizer uses an X11 OpenGL context on these platforms.
  if (qEnvironmentVariableIsEmpty("DISPLAY")) return;
#endif
  auto *dag = xsheet->getFxDag();
  dag->getInternalFxs()->addFx(owner.getPointer());
  dag->getTerminalFxs()->removeFx(column->getFx());
  dag->getTerminalFxs()->addFx(owner.getPointer());

  auto *color =
      dynamic_cast<TPixelParam *>(ink.getParams()->getParam("startColor"));
  auto *scope =
      dynamic_cast<TIntEnumParam *>(ink.getParams()->getParam("scope"));
  require(color && scope, "vector Ink Line controls missing");
  color->setValue(0, TPixel32::Green);
  set(ink, "startWidth", 3);
  const auto countColor = [](const TRaster32P &raster, const TPixel32 &color) {
    int count = 0;
    for (int y = 0; y < raster->getLy(); ++y)
      for (int x = 0; x < raster->getLx(); ++x)
        if (raster->pixels(y)[x] == color) ++count;
    return count;
  };
  const auto all = render(scene, info);
  require(
      countColor(all, TPixel32::Green) > 0 &&
          countColor(all, TPixel32::Blue) > 0 &&
          countColor(all, TPixel32::Red) == 0,
      "vector Ink Line did not replace the original ink and preserve paint");
  scope->setValue(1);
  const auto unfilled = render(scene, info);
  require(
      countColor(unfilled, TPixel32::Red) > 0 &&
          countColor(unfilled, TPixel32::Green) > 0 &&
          countColor(unfilled, TPixel32::Green) <
              countColor(all, TPixel32::Green),
      "unfilled ink did not preserve the painted region's original outline");
  const auto firstGreenRow = [](const TRaster32P &raster) {
    for (int y = 0; y < raster->getLy(); ++y)
      for (int x = 0; x < raster->getLx(); ++x)
        if (raster->pixels(y)[x] == TPixel32::Green) return y;
    return -1;
  };
  require(firstGreenRow(render(scene, info, 24)) > firstGreenRow(unfilled) + 5,
          "rendered ink did not follow the Vector Action");
  set(ink, "fadeIn", 100);
  require(countColor(render(scene, info), TPixel32::Green) <
              countColor(unfilled, TPixel32::Green),
          "vector ink fade did not change the rendered stroke");
  require(line->getStyle() == red && loop->getStyle() == red,
          "rendering Ink Line changed the source drawing");
}
std::shared_ptr<const otglb::RenderScene> evaluateEnvironment(
    T3DRenderSource &fx, double frame, const TRenderSettings &settings);
void testDistortionCage(const QTemporaryDir &temp) {
  const auto path = temp.filePath("cage.mdl");
  {
    QFile file(path);
    const auto source = amtest::rigidBoneSource();
    require(
        file.open(QIODevice::WriteOnly) &&
            file.write(source.data(), source.size()) == qint64(source.size()),
        "write distortion cage model fixture");
  }
  ToonzScene scene;
  scene.setScenePath(TFilePath(temp.filePath("cage.tnz")));
  auto *level = scene.loadLevel(TFilePath(path));
  require(level && level->getAMLevel(), "load distortion cage model");
  auto *xsheet = scene.getXsheet();
  require(xsheet->setCell(0, 0, TXshCell(level, TFrameId(1))) &&
              xsheet->setCell(8, 0, TXshCell(level, TFrameId(1))),
          "expose cage model at its two keyframes");
  auto *column     = xsheet->getColumn(0)->getFx();
  const auto model = amCageSourceModel(column, 0);
  require(model && model->bones.size() == 2, "missing source bone choices");
  TFxP owner = new AMDistortionCageFx;
  auto &cage = *static_cast<AMDistortionCageFx *>(owner.getPointer());
  require(canConnectFxPort(cage.getInputPort(0), column),
          "distortion cage rejects native source");
  cage.getInputPort(0)->setFx(column);
  const auto rest = cage.get3DRenderGeometry(0, nullptr);
  require(rest && !rest->triangles.empty(), "cage bypass lost native geometry");

  auto *state =
      dynamic_cast<TStringParam *>(cage.getParams()->getParam("cage"));
  require(state, "missing persistent cage settings");
  otam::DistortionCage grid;
  grid.sections = {1, 1, 1};
  grid.bonePath = model->bones.front().path;
  for (int x = 0; x <= 1; ++x)
    for (int y = 0; y <= 1; ++y)
      for (int z = 0; z <= 1; ++z) {
        auto &points = grid.points[{x, y, z}];
        points[0]    = {};
        points[8]    = {0.5, 0, 0};
      }
  state->setValue(QString::fromStdString(otam::writeCage(grid)).toStdWString());
  const auto deformed = cage.get3DRenderGeometry(8, nullptr);
  require(deformed && !deformed->triangles.empty() &&
              deformed->bounds[2] > rest->bounds[2] + 1,
          "animated bone cage did not move the bound right edge");
  // CP 6 is unbound and still anchors the left edge at its rest position.
  require(std::abs(deformed->bounds[0] - rest->bounds[0]) < 1e-6,
          "animated bone cage moved the unbound left edge");

  TRenderSettings info;
  require(cage.getAlias(0, info) != cage.getAlias(8, info),
          "cage keys share a render cache alias");
  auto *terminals = xsheet->getFxDag()->getTerminalFxs();
  terminals->removeFx(column);
  xsheet->getFxDag()->getInternalFxs()->addFx(owner.getPointer());
  terminals->addFx(owner.getPointer());
  const auto from = render(scene, info, 0);
  const auto to   = render(scene, info, 8);
  require(coverage(from) > 0 && coverage(to) > 0, "cage output is empty");
  bool changed = false;
  for (int y = 0; y < from->getLy() && !changed; ++y)
    for (int x = 0; x < from->getLx() && !changed; ++x)
      changed = from->pixels(y)[x] != to->pixels(y)[x];
  require(changed, "scene render ignored the cage deformation");

  RestoredModelFx saved(TFilePath(temp.filePath("cage-settings.xml")),
                        owner.getPointer());
  const TFxP &recovered = saved.fx;
  auto *savedState =
      dynamic_cast<TStringParam *>(recovered->getParams()->getParam("cage"));
  require(savedState && savedState->getValue() == state->getValue(),
          "serialized FX lost cage edits or bone path");

  set(cage, "strength", 0);
  require(cage.get3DRenderGeometry(8, nullptr)->bounds == rest->bounds,
          "zero strength changed input geometry");
}

void testToonLine(ToonzScene &source) {
  ToonzScene scene;
  auto *sheet = scene.getXsheet();
  require(sheet->setCell(0, 0, source.getXsheet()->getCell(0, 0)),
          "Toon Line test model exposure");
  auto *column = sheet->getColumn(0)->getFx();
  TFxP toon    = new ToonLineFx;
  TFxP light   = new ThreePointLightFx;
  require(canConnectFxPort(toon->getInputPort(0), column),
          "Toon Line rejected a native A:M model column");
  auto *dag      = sheet->getFxDag();
  auto *terminal = dag->getTerminalFxs();
  TRenderSettings info;
  const double base = coverage(render(scene, info));
  require(base > 0, "Toon Line model fixture has no fill");
  toon->getInputPort(0)->setFx(column);
  dag->getInternalFxs()->addFx(toon.getPointer());
  terminal->removeFx(column);
  terminal->addFx(toon.getPointer());
  set(*toon, "width", 6);
  set(*toon, "lightInfluence", 100);
  const double unlit = coverage(render(scene, info));
  require(unlit > base, "Toon Line did not extend the native silhouette");
  set(*toon, "bottomWeight", 100);
  require(coverage(render(scene, info)) > unlit,
          "Bottom Weight did not reach the native renderer");
  set(*toon, "bottomWeight", 0);
  set(*toon, "width", 0);
  require(coverage(render(scene, info)) == base,
          "Zero width altered the model");
  set(*toon, "width", 6);

  set(*light, "ambient", 0);
  set(*light, "fillIntensity", 0);
  set(*light, "rimIntensity", 0);
  set(*light, "keyElevation", 0);
  light->getInputPort(0)->setFx(column);
  toon->getInputPort(0)->setFx(light.getPointer());
  dag->getInternalFxs()->addFx(light.getPointer());
  set(*light, "keyAzimuth", 0);
  const double bright = coverage(render(scene, info));
  set(*light, "keyAzimuth", 180);
  const double shadow = coverage(render(scene, info));
  require(shadow > bright,
          "Upstream lighting did not thicken the shadow outline");

  toon->getInputPort(0)->setFx(column);
  light->getInputPort(0)->setFx(toon.getPointer());
  terminal->removeFx(toon.getPointer());
  terminal->addFx(light.getPointer());
  require(coverage(render(scene, info)) == shadow,
          "Downstream lighting changed the Toon Line result");

  TFxP point = new PointLightFx;
  dag->getInternalFxs()->addFx(point.getPointer());
  point->getInputPort(1)->setFx(column);
  set(*point, "positionZ", 100);
  set(*point, "falloffRadius", 100);
  set(*point, "intensity", 25);
  set(*point, "visibleSize", 5);
  set(*toon, "bottomWeight", 40);
  auto *mode =
      dynamic_cast<TIntEnumParam *>(point->getParams()->getParam("lightType"));
  auto *visible =
      dynamic_cast<TBoolParam *>(point->getParams()->getParam("visible"));
  require(mode && visible, "Point Light controls missing");
  terminal->removeFx(light.getPointer());
  for (int type : {0, 1, 2}) {
    mode->setValue(type);
    double withoutEmitter = 0;
    for (bool showEmitter : {false, true}) {
      visible->setValue(showEmitter);
      point->getInputPort(0)->setFx(column);
      toon->getInputPort(0)->setFx(point.getPointer());
      terminal->addFx(toon.getPointer());
      const auto toonLast = render(scene, info);
      terminal->removeFx(toon.getPointer());
      toon->getInputPort(0)->setFx(column);
      point->getInputPort(0)->setFx(toon.getPointer());
      terminal->addFx(point.getPointer());
      const auto lightLast = render(scene, info);
      terminal->removeFx(point.getPointer());
      require(coverage(toonLast) > base &&
                  coverage(toonLast) == coverage(lightLast) &&
                  brightness(toonLast) == brightness(lightLast),
              "Point Light and Toon Line failed to render in both node orders");
      if (showEmitter)
        require(brightness(toonLast) > withoutEmitter,
                "Point Light's visible source was lost in the Toon Line chain");
      else
        withoutEmitter = brightness(toonLast);
    }
  }
}

void testInkLine(const QString &path) {
  {
    QFile file(path);
    const auto &source = amtest::splineSource;
    require(
        file.open(QIODevice::WriteOnly) &&
            file.write(source.data(), source.size()) == qint64(source.size()),
        "write spline-only model fixture");
  }
  ToonzScene scene;
  scene.setScenePath(TFilePath(path).withType("tnz"));
  auto *level = scene.loadLevel(TFilePath(path));
  require(level && level->getAMLevel() &&
              level->getAMLevel()->mesh()->triangles.empty(),
          "spline-only native model failed to load");
  auto *xsheet = scene.getXsheet();
  require(xsheet->setCell(0, 0, TXshCell(level, TFrameId(1))),
          "expose spline-only model");
  auto *column = xsheet->getColumn(0)->getFx();
  TFxP owner   = new InkLineFx;
  auto &ink    = *static_cast<InkLineFx *>(owner.getPointer());
  require(canConnectFxPort(ink.getInputPort(0), column),
          "ink rejects spline-only column");
  ink.getInputPort(0)->setFx(column);
  require(ink.getAMGroups(0) == std::vector<std::wstring>{L"Lower"},
          "spline-only group unavailable to ink settings");
  TRenderSettings info;
  auto *terminals = xsheet->getFxDag()->getTerminalFxs();
  require(coverage(render(scene, info)) == 0,
          "source spline changed the raster without ink");
  xsheet->getFxDag()->getInternalFxs()->addFx(owner.getPointer());
  terminals->removeFx(column);
  terminals->addFx(owner.getPointer());
  const double whole = coverage(render(scene, info));
  require(whole > 0, "scene renderer dropped the spline-only ink");
  auto *group =
      dynamic_cast<TStringParam *>(ink.getParams()->getParam("group"));
  require(group, "ink group parameter");
  group->setValue(L"Lower");
  const double lower = coverage(render(scene, info));
  require(lower > 0 && lower < whole,
          "spline group did not limit the rendered ink");
  const auto flag = [&](const char *name) {
    return dynamic_cast<TBoolParam *>(ink.getParams()->getParam(name));
  };
  auto *width =
      dynamic_cast<TToneCurveParam *>(ink.getParams()->getParam("widthCurve"));
  auto *ramp =
      dynamic_cast<TSpectrumParam *>(ink.getParams()->getParam("colorRamp"));
  require(flag("useSplineProfile") && flag("useColorRamp") && width && ramp,
          "Ink Line spline profile controls are missing");
  flag("useSplineProfile")->setValue(true);
  require(coverage(render(scene, info)) == lower,
          "default spline profile changed ink coverage");
  auto points = width->getValue(0);
  for (auto &point : points) point.y = 255;
  width->setDefaultValue(points);
  const double wide = coverage(render(scene, info));
  require(wide > lower * 1.5, "spline profile did not widen rendered ink");
  flag("useColorRamp")->setValue(true);
  ramp->setDefaultValue(
      TSpectrum(TPixel32(0, 0, 0, 64), TPixel32(0, 0, 0, 64)));
  require(coverage(render(scene, info)) < wide * 0.4,
          "color ramp did not affect rendered opacity");
  flag("useSplineProfile")->setValue(false);
  set(ink, "fadeIn", 100);
  require(coverage(render(scene, info)) < lower,
          "ink fade did not affect output opacity");
  TFxP transformOwner = new Transform3DFx;
  auto &transform = *static_cast<Transform3DFx *>(transformOwner.getPointer());
  transform.getInputPort(0)->setFx(owner.getPointer());
  const auto before = transform.get3DRenderGeometry(0, nullptr);
  set(transform, "positionX", 20);
  const auto moved = transform.get3DRenderGeometry(0, nullptr);
  require(before && moved && !before->empty() && !moved->empty() &&
              std::abs(moved->bounds[0] - before->bounds[0] - 20) < 1e-6,
          "downstream transform lost or failed to move ink bounds");

  TFxP image       = new EnvironmentTestImageFx;
  TFxP environment = new EnvironmentReflectionFx;
  environment->getInputPort(0)->setFx(column);
  ink.getInputPort(0)->setFx(environment.getPointer());
  const auto bypassed = ink.get3DRenderScene(0, nullptr);
  require(bypassed && !bypassed->empty(),
          "disconnected environment dropped downstream ink");

  environment->getInputPort(1)->setFx(image.getPointer());
  const int computes = EnvironmentTestImageFx::computes;
  TRectD inkBounds;
  require(ink.doGetBBox(0, inkBounds, info) && !inkBounds.isEmpty() &&
              EnvironmentTestImageFx::computes == computes,
          "environment bounds dropped downstream ink or evaluated pixels");
  const auto reflected = evaluateEnvironment(ink, 0, info);
  require(reflected && !reflected->empty() &&
              EnvironmentTestImageFx::computes > computes,
          "active environment dropped downstream ink");
}

std::shared_ptr<const otglb::RenderScene> evaluateEnvironment(
    T3DRenderSource &fx, double frame, const TRenderSettings &settings) {
  TRenderer renderer(1);
  renderer.enablePrecomputing(false);
  const auto id = TRenderer::buildRenderId();
  renderer.install(id);
  renderer.declareRenderStart(id);
  renderer.declareFrameStart(frame);
  std::shared_ptr<const otglb::RenderScene> result;
  try {
    result = fx.get3DRenderScene(frame, nullptr, nullptr, nullptr, &settings);
  } catch (...) {
    renderer.declareFrameEnd(frame);
    renderer.declareRenderEnd(id);
    renderer.uninstall();
    throw;
  }
  renderer.declareFrameEnd(frame);
  renderer.declareRenderEnd(id);
  renderer.uninstall();
  return result;
}
TRasterFP evaluateEnvironmentFloat(TRasterFx &fx, double frame) {
  TRenderSettings settings;
  settings.m_bpp              = 128;
  settings.m_linearColorSpace = true;
  settings.m_colorSpaceGamma = 1.8;  // Deliberately differs from sRGB transfer.
  TRasterFP raster(32, 32);
  raster->setLinear(true);
  TTile tile(raster, TPointD(-16, -16));
  TRenderer renderer(1);
  renderer.enablePrecomputing(false);
  const auto id = TRenderer::buildRenderId();
  renderer.install(id);
  renderer.declareRenderStart(id);
  renderer.declareFrameStart(frame);
  try {
    fx.compute(tile, frame, settings);
  } catch (...) {
    renderer.declareFrameEnd(frame);
    renderer.declareRenderEnd(id);
    renderer.uninstall();
    throw;
  }
  renderer.declareFrameEnd(frame);
  renderer.declareRenderEnd(id);
  renderer.uninstall();
  return raster;
}
void testEnvironmentRenderTree(ToonzScene &sourceScene, TFx &fx,
                               const TRenderSettings &settings) {
  // Generators are exposed through zerary columns in real scenes. A bare
  // zero-port FX has no column placement and is skipped by FxBuilder.
  ToonzScene scene;
  auto *sheet = scene.getXsheet();
  require(sheet->setCell(0, 0, sourceScene.getXsheet()->getCell(0, 0)),
          "environment tree model exposure");
  TFxP image                      = new EnvironmentTestImageFx;
  TXshZeraryFxColumnP imageColumn = new TXshZeraryFxColumn(2);
  imageColumn->getZeraryColumnFx()->setZeraryFx(image.getPointer());
  sheet->insertColumn(1, imageColumn.getPointer());
  TFxP root = fx.clone(false);
  root->getInputPort(0)->setFx(sheet->getColumn(0)->getFx());
  root->getInputPort(1)->setFx(imageColumn->getZeraryColumnFx());
  sheet->getFxDag()->getInternalFxs()->addFx(root.getPointer());
  const auto tree = buildSceneFx(&scene, 0, sheet, root, BSFX_NO_TR);
  auto *typed     = dynamic_cast<T3DRenderSource *>(tree.getPointer());
  require(typed, "environment tree lost typed geometry");
  const auto result = evaluateEnvironment(*typed, 0, settings);
  require(result && result->sampleShader,
          "environment lost during production render-tree expansion");
}

void testGeneratedEnvironment(TFx *column) {
  TFxP card    = TFxUtil::makeColorCard(TPixel32::Red);
  TFxP checker = TFxUtil::makeCheckboard(TPixel32::Black, TPixel32::White, 64);
  TFxP reflection = new EnvironmentReflectionFx;
  auto &fx = *static_cast<EnvironmentReflectionFx *>(reflection.getPointer());
  fx.getInputPort(0)->setFx(column);
  fx.getInputPort(1)->setFx(checker.getPointer());
  TRenderSettings settings, predicted;
  settings.m_shrinkX = settings.m_shrinkY = 2;
  TRectD request;
  fx.transform(0, 1, TRectD(2, 3, 6, 7), settings, request, predicted);
  require(request == TRectD(-1024, -512, 1024, 512) &&
              predicted.m_shrinkX == 1 && predicted.m_shrinkY == 1,
          "unbounded environment prediction depended on output tile");
  const auto scene = evaluateEnvironment(fx, 0, settings);
  const auto live  = otglb::prepareLiveFrame(*scene);
  require(!live.batches.empty() && !live.batches[0].reflections.empty(),
          "missing checker reflection");
  const auto map = live.batches[0].reflections[0].map;
  require(map && map->width() == 2048 && map->height() == 1024,
          "checker panorama size");
  const auto &pixels = map->pixels();
  require(std::abs(pixels[16 * 2048 + 16][0] - pixels[16 * 2048 + 80][0]) > .9,
          "checker pattern missing or changed by shrink");

  TFxP lighting = new ImageBasedLightingFx;
  auto &ibl     = *static_cast<ImageBasedLightingFx *>(lighting.getPointer());
  ibl.getInputPort(0)->setFx(column);
  ibl.getInputPort(1)->setFx(card.getPointer());
  const auto output = evaluateEnvironmentFloat(ibl, 0);
  const auto color  = output->pixels(16)[16];
  require(color.r > .99 && color.g < .001 && color.b < .001,
          "color card did not illuminate the model");
}

void testEnvironment(ToonzScene &scene, TFx *column, TRasterFx *snapshot,
                     const QString &path) {
  TFxP imageOwner = new EnvironmentTestImageFx;
  TFxP owner      = new EnvironmentReflectionFx;
  auto &fx        = *static_cast<EnvironmentReflectionFx *>(owner.getPointer());
  fx.getInputPort(0)->setFx(column);
  fx.getInputPort(1)->setFx(imageOwner.getPointer());
  TRenderSettings settings;
  TRectD bounds;
  const int before = EnvironmentTestImageFx::computes;
  require(fx.doGetBBox(0, bounds, settings) && !bounds.isEmpty(),
          "environment bounds");
  require(EnvironmentTestImageFx::computes == before,
          "bounds evaluated environment pixels");
  otglb::RenderTile tile;
  tile.width = tile.height = 32;
  tile.x = tile.y     = -16;
  const auto redScene = evaluateEnvironment(fx, 0, settings);
  const auto p        = otglb::renderTile(*redScene, tile)[16 * 32 + 16];
  require(p.r > 1 && p.g < .001 && p.alpha == 1,
          "native reflection or HDR missing");
  const auto live = otglb::prepareLiveFrame(*redScene);
  require(!live.batches.empty() && !live.batches[0].reflections.empty() &&
              redScene->surfaceShader && redScene->surfaceCount > 0,
          "native A:M lost live surface/environment data");
  LiveRenderController controller(nullptr);
  int presented        = 0;
  controller.completed = [&](std::shared_ptr<const otglb::LiveFrame> result,
                             const QString &error) {
    require(error.isEmpty(), "live controller preparation failed");
    if (result) {
      require(!result->batches.empty(), "live controller lost model");
      ++presented;
    }
  };
  auto wait = [&] {
    QElapsedTimer timer;
    timer.start();
    while (controller.busy() && timer.elapsed() < 10000) {
      QCoreApplication::processEvents();
      QThread::msleep(1);
    }
    require(!controller.busy(), "live controller failed to finish");
  };
  controller.prepare(fx.clone(true), 0, settings);
  controller.invalidate();
  wait();
  require(presented == 0, "obsolete live frame was presented");
  controller.prepare(fx.clone(true), 0, settings);
  wait();
  require(presented == 1, "current live frame was not presented");
  const auto linearOutput = evaluateEnvironmentFloat(fx, 0);
  require(
      std::abs(linearOutput->pixels(16)[16].r - otglb::srgbToLinear(p.r)) <
          .001,
      "reflection float output reinterpreted the sRGB transfer as power gamma");
  require(EnvironmentTestImageFx::computes > before,
          "environment input was not evaluated");
  // Clones, scene ports and typed geometry must survive the real render graph.
  TFxP cloned = fx.clone(false);
  require(cloned && !cloned->getInputPort(1)->getFx(),
          "shallow clone contract");
  cloned->getInputPort(0)->setFx(column);
  cloned->getInputPort(1)->setFx(imageOwner.getPointer());
  require(cloned && cloned->getInputPort(1)->getFx() &&
              cloned->getAlias(0, settings) == fx.getAlias(0, settings),
          "environment clone");
  RestoredModelFx saved(TFilePath(path), owner.getPointer());
  const TFxP &restored = saved.fx;
  require(restored && restored->getInputPortCount() == 2 &&
              restored->getInputPort("Source")->getFx() &&
              restored->getInputPort("Environment")->getFx(),
          "environment port persistence");
  testEnvironmentRenderTree(scene, fx, settings);
  // Imported reflectivity and additive/blended mode are evaluated per surface.
  const auto materialPath = path + ".mat";
  {
    QFile file(materialPath);
    require(file.open(QIODevice::WriteOnly), "reflection material fixture");
    file.write(
        "<MATERIALFILE><MATERIALS><MATERIAL><ATTRIBUTE>\nReflectivity="
        "100\nReflectiveBlend=100\n</ATTRIBUTE></MATERIAL></MATERIALS></"
        "MATERIALFILE>");
  }
  TFxP materialOwner = new AMMaterialFx;
  auto &material     = *static_cast<AMMaterialFx *>(materialOwner.getPointer());
  dynamic_cast<TStringParam *>(material.getParams()->getParam("materialFile"))
      ->setValue(materialPath.toStdWString());
  material.getInputPort(0)->setFx(column);
  fx.getInputPort(0)->setFx(&material);
  auto *mode =
      dynamic_cast<TIntEnumParam *>(fx.getParams()->getParam("materialMode"));
  mode->setValue(1);
  const auto authored      = evaluateEnvironment(fx, 0, settings);
  const auto authoredPixel = otglb::renderTile(*authored, tile)[16 * 32 + 16];
  require(std::abs(otglb::srgbToLinear(authoredPixel.r) - 4) < .001 &&
              authoredPixel.g < .001,
          "A:M authored reflection settings ignored");
  mode->setValue(0);
  fx.getInputPort(0)->setFx(column);
  // Downstream light/transform nodes must not discard or independently resample
  // it.
  TFxP lightOwner = new ThreePointLightFx;
  auto &light     = *static_cast<ThreePointLightFx *>(lightOwner.getPointer());
  light.getInputPort(0)->setFx(&fx);
  set(light, "masterIntensity", 0);
  const auto lit = evaluateEnvironment(light, 0, settings);
  const auto q   = otglb::renderTile(*lit, tile)[16 * 32 + 16];
  require(q.r > 1 && q.g < .001, "light master scaled away the environment");
  // Also preserve the environment when it is downstream of an explicit rig.
  light.getInputPort(0)->setFx(column);
  fx.getInputPort(0)->setFx(&light);
  const auto opposite = evaluateEnvironment(fx, 0, settings);
  require(otglb::renderTile(*opposite, tile)[16 * 32 + 16].r > 1,
          "upstream light dropped environment");
  fx.getInputPort(0)->setFx(column);
  fx.getInputPort(0)->setFx(snapshot);
  const auto green = evaluateEnvironment(fx, 1, settings);
  require(green && !green->empty(), "animated environment snapshot empty");
  const auto g = otglb::renderTile(*green, tile)[16 * 32 + 16];
  require(g.g > .9 && g.r < p.r, "animated environment cache stale");
  fx.getInputPort(0)->setFx(column);
  set(fx, "reflectivity", 0);
  const auto unchanged = evaluateEnvironment(fx, 0, settings);
  require(otglb::renderTile(*unchanged, tile)[16 * 32 + 16].r <= 1,
          "zero reflectivity changed base shading");
  int canceled = 1;
  require(!fx.get3DRenderScene(0, &canceled), "environment cancellation");
}

void testImageBasedLighting(ToonzScene &scene, TFx *column, TRasterFx *snapshot,
                            const QString &path) {
  TFxP owner = new ImageBasedLightingFx;
  auto &fx   = *static_cast<ImageBasedLightingFx *>(owner.getPointer());
  TFxP image = new EnvironmentTestImageFx;
  fx.getInputPort(0)->setFx(column);
  fx.getInputPort(1)->setFx(image.getPointer());
  TRenderSettings settings;
  TRectD bounds;
  const int before = EnvironmentTestImageFx::computes;
  require(fx.doGetBBox(0, bounds, settings) && !bounds.isEmpty() &&
              EnvironmentTestImageFx::computes == before,
          "IBL bounds evaluated pixels");
  otglb::RenderTile tile;
  tile.width = tile.height = 32;
  tile.x = tile.y     = -16;
  const auto prepared = evaluateEnvironment(fx, 0, settings);
  const auto p        = otglb::renderTile(*prepared, tile)[16 * 32 + 16];
  require(std::abs(otglb::srgbToLinear(p.r) - 4) < .001 && p.g < .001 &&
              p.alpha == 1,
          "IBL default light leaked or albedo/HDR lost");
  const auto linearOutput = evaluateEnvironmentFloat(fx, 0);
  require(std::abs(linearOutput->pixels(16)[16].r - 4) < .001 &&
              linearOutput->isLinear(),
          "IBL float output lost calibrated linear radiance");
  set(fx, "intensity", 0);
  const auto black = evaluateEnvironment(fx, 0, settings);
  require(otglb::renderTile(*black, tile)[16 * 32 + 16].r == 0,
          "zero IBL fell back to a headlight");
  set(fx, "intensity", 100);
  set(fx, "exposure", -1);
  const auto exposed = evaluateEnvironment(fx, 0, settings);
  require(std::abs(otglb::srgbToLinear(
                       otglb::renderTile(*exposed, tile)[16 * 32 + 16].r) -
                   2) < .001,
          "IBL exposure is not linear stops");
  set(fx, "exposure", 0);
  TFxP lightOwner = new ThreePointLightFx;
  auto &light     = *static_cast<ThreePointLightFx *>(lightOwner.getPointer());
  light.getInputPort(0)->setFx(&fx);
  set(light, "masterIntensity", 0);
  auto combined = evaluateEnvironment(light, 0, settings);
  require(
      std::abs(otglb::renderTile(*combined, tile)[16 * 32 + 16].r - p.r) < .001,
      "downstream light master changed IBL");
  light.getInputPort(0)->setFx(column);
  fx.getInputPort(0)->setFx(&light);
  combined = evaluateEnvironment(fx, 0, settings);
  require(
      std::abs(otglb::renderTile(*combined, tile)[16 * 32 + 16].r - p.r) < .001,
      "upstream light master changed IBL");
  fx.getInputPort(0)->setFx(column);
  auto cloned = TFxP(fx.clone(false));
  require(cloned && !cloned->getInputPort(1)->getFx(),
          "IBL shallow clone contract");
  cloned->getInputPort(0)->setFx(column);
  cloned->getInputPort(1)->setFx(image.getPointer());
  require(cloned->getAlias(0, settings) == fx.getAlias(0, settings),
          "IBL clone alias");
  RestoredModelFx saved(TFilePath(path), owner.getPointer());
  const TFxP &restored = saved.fx;
  require(restored && restored->getInputPort("Source")->getFx() &&
              restored->getInputPort("Environment")->getFx(),
          "IBL persistence");
  testEnvironmentRenderTree(scene, fx, settings);
  fx.getInputPort(0)->setFx(snapshot);
  require(fx.getAlias(0, settings) != fx.getAlias(1, settings),
          "animated IBL alias");
  const auto green = evaluateEnvironment(fx, 1, settings);
  const auto g     = otglb::renderTile(*green, tile)[16 * 32 + 16];
  require(g.r < .001 && g.g < .001,
          "IBL ignored red palette albedo or retained old image");
  fx.getInputPort(0)->setFx(column);
}

// This fixture has a single red patch. Change only its alpha, then compare
// the live column and a render snapshot through linked material/light FX.
void testMaterialOpacity(TXsheet *xsheet, TXshAMLevel &level,
                         AMMaterialFx &material, AMMaterialFx &gloss,
                         TIntEnumParam &diffuse) {
  TRenderSettings settings;
  TRasterFxP opaque = makeAMLevelRenderFx(xsheet, 0, 0);
  auto *style       = level.getPalette()->getStyle(2);
  require(style && style->getMainColor() == TPixel32::Red,
          "expected the opaque red surface fixture");
  style->setMainColor(TPixel32(255, 0, 0, 56));
  require(level.updatePaletteColors(), "alpha-only surface edit ignored");
  TRasterFxP translucent = makeAMLevelRenderFx(xsheet, 0, 0);
  require(
      opaque && translucent &&
          opaque->getAlias(0, settings) != translucent->getAlias(0, settings),
      "alpha-only surface edit reused the native render cache");
  const auto sample = [](TRasterFx &fx) {
    return evaluateEnvironmentFloat(fx, 0)->pixels(16)[16];
  };
  const auto native = sample(*translucent);
  require(std::abs(native.m - 56.f / 255) < 1e-5 &&
              std::abs(native.r - native.m) < 1e-5 && sample(*opaque).m == 1,
          "native surface alpha, premultiplication or snapshot isolation lost");
  gloss.getInputPort(0)->setFx(translucent.getPointer());
  require(std::abs(sample(gloss).m - native.m) < 1e-5,
          "fileless specular override discarded palette alpha");
  gloss.getInputPort(0)->setFx(&material);

  TFxP linked = new AMMaterialFx;
  linked->linkParams(&material);
  linked->getInputPort(0)->setFx(translucent.getPointer());
  TRasterFxP light       = new ThreePointLightFx;
  TRasterFxP linkedLight = new ThreePointLightFx;
  linkedLight->linkParams(light.getPointer());
  light->getInputPort(0)->setFx(&material);
  linkedLight->getInputPort(0)->setFx(linked.getPointer());
  for (int usePalette : {0, 1}) {
    diffuse.setValue(usePalette);
    for (auto *branch : {light.getPointer(), linkedLight.getPointer()}) {
      const auto p = sample(*branch);
      require(std::abs(p.m - .5f) < 1e-5,
              "linked material transparency did not replace palette alpha");
      require(usePalette ? p.r > .49 && p.b < .001 : p.b > .49,
              "linked material did not follow the shared diffuse source");
    }
  }
  diffuse.setValue(0);
  style->setMainColor(TPixel32::Red);
  require(level.updatePaletteColors(), "could not restore opaque fixture");
}

void testMaterials(ToonzScene &scene, TXshLevel *level, TFx *column,
                   const QString &path) {
  TFxP owner     = new AMMaterialFx;
  auto &material = *static_cast<AMMaterialFx *>(owner.getPointer());
  material.getInputPort(0)->setFx(column);
  auto stringParam = [&](const char *name) {
    auto *p =
        dynamic_cast<TStringParam *>(material.getParams()->getParam(name));
    require(p, "missing material parameter");
    return p;
  };
  const auto write = [&](const QByteArray &attributes) {
    QFile f(path);
    require(f.open(QIODevice::WriteOnly | QIODevice::Truncate),
            "write material");
    const auto bytes = QByteArray(
                           "<MATERIALFILE>\nProductVersion=19.5\n<MATERIALS><"
                           "MATERIAL><ATTRIBUTE>\n") +
                       attributes +
                       "\n</ATTRIBUTE></MATERIAL></MATERIALS></MATERIALFILE>";
    require(f.write(bytes) == bytes.size(), "complete material write");
  };
  write(
      "DiffuseColor=128 0 "
      "255\nAmbiance=100\nAmbianceBlend=100\nTransparency=50");
  stringParam("materialFile")->setValue(path.toStdWString());
  stringParam("group")->setValue(L"Red");
  const auto discovered = material.getAMGroups(0);
  require(discovered.size() == 1 && discovered[0] == L"Red",
          "material group chooser discovery");
  const auto summary = material.getAMMaterialSummary(0);
  require(summary.find(L"Specular Size:") != std::wstring::npos &&
              summary.find(L"Transparency: 50%") != std::wstring::npos,
          "material inspection omitted evaluated surface attributes");
  const auto original = level->getAMLevel()->mesh();
  const auto prepared = material.get3DRenderScene(0, nullptr);
  require(prepared && bool(prepared->sampleShader),
          "material was flattened before shading");
  otglb::RenderTile tile;
  tile.width = tile.height = 32;
  tile.x = tile.y   = -16;
  const auto pixels = otglb::renderTile(*prepared, tile);
  const auto p      = pixels[16 * 32 + 16];
  require(
      std::abs(p.alpha - .5f) < 1e-5 && p.b > .49 && p.r > .24 && p.g < .001,
      "material color/transparency or tessellation seam mismatch");
  TFxP glossOwner = new AMMaterialFx;
  auto &gloss     = *static_cast<AMMaterialFx *>(glossOwner.getPointer());
  gloss.getInputPort(0)->setFx(&material);
  auto *glossEnabled = dynamic_cast<TBoolParam *>(
      gloss.getParams()->getParam("overrideSpecular"));
  require(glossEnabled, "fileless gloss control");
  glossEnabled->setValue(true);
  set(gloss, "specularIntensity", 0);
  require(gloss.getAMMaterialSummary(0).find(L"Inherited from input") !=
              std::wstring::npos,
          "fileless inspection reported defaults as inherited values");
  const auto overlay   = gloss.get3DRenderScene(0, nullptr);
  const auto preserved = otglb::renderTile(*overlay, tile)[16 * 32 + 16];
  require(std::abs(preserved.alpha - p.alpha) < 1e-6 &&
              std::abs(preserved.b - p.b) < 1e-6,
          "fileless specular controls discarded upstream color/opacity");
  TRaster32P r(32, 32);
  TTile output(r, TPointD(-16, -16));
  TRenderSettings settings;
  material.doCompute(output, 0, settings);
  require(r->pixels(16)[16].m == 128, "material FX raster output");
  TFxP clone = material.clone(false);
  require(clone && !clone->getInputPort(0)->getFx(),
          "material shallow clone contract");
  clone->getInputPort(0)->setFx(column);
  require(clone->getAlias(0, settings) == material.getAlias(0, settings),
          "material clone alias");
  // Production render-tree expansion must forward assignments into snapshots.
  scene.getXsheet()->getFxDag()->getInternalFxs()->addFx(&material);
  const auto tree =
      buildSceneFx(&scene, 0, scene.getXsheet(), owner, BSFX_NO_TR);
  auto *source = dynamic_cast<T3DRenderSource *>(tree.getPointer());
  require(source && bool(source->get3DRenderScene(0, nullptr)->sampleShader),
          "material lost during render-tree expansion");
  RestoredModelFx saved(TFilePath(path + ".xml"), owner.getPointer());
  const TFxP &reopened = saved.fx;
  auto *restored =
      dynamic_cast<TStringParam *>(reopened->getParams()->getParam("group"));
  require(restored && restored->getValue() == L"Red",
          "material group persistence");
  // Diffuse color can follow the already evaluated level palette.
  auto *diffuse = dynamic_cast<TIntEnumParam *>(
      material.getParams()->getParam("diffuseSource"));
  require(diffuse, "diffuse selector");
  diffuse->setValue(1);
  const auto palette = material.get3DRenderScene(0, nullptr);
  const auto q       = otglb::renderTile(*palette, tile)[16 * 32 + 16];
  require(q.r > .49 && q.b < .001, "level palette color was replaced");
  diffuse->setValue(0);
  testMaterialOpacity(scene.getXsheet(), *level->getAMLevel(), material, gloss,
                      *diffuse);
  stringParam("group")->setValue(L"Missing");
  bool rejected = false;
  try {
    material.get3DRenderScene(0, nullptr);
  } catch (const std::runtime_error &) {
    rejected = true;
  }
  require(rejected, "misspelled material group silently ignored");
  stringParam("group")->setValue(L"");
  const auto alias = material.getAlias(0, settings);
  write("DiffuseColor=0 0 255\nAmbiance=100\nRoughness=50");
  require(material.getAlias(0, settings) != alias,
          "external material reload did not invalidate cache");
  rejected = false;
  try {
    material.get3DRenderScene(0, nullptr);
  } catch (const std::runtime_error &) {
    rejected = true;
  }
  require(rejected, "unsupported roughness silently rendered");
  auto *mode = dynamic_cast<TIntEnumParam *>(
      material.getParams()->getParam("unsupportedAttributes"));
  require(mode, "preview selector");
  mode->setValue(1);
  const auto preview = material.get3DRenderScene(0, nullptr);
  require(preview && !preview->warnings.empty(), "preview missing diagnostics");
  // Lights on either side of the material node must contribute before shading.
  TFxP lightingOwner = new ThreePointLightFx;
  auto &lighting =
      *static_cast<ThreePointLightFx *>(lightingOwner.getPointer());
  lighting.getInputPort(0)->setFx(&material);
  const auto after =
      lighting.get3DRenderScene(0, nullptr, nullptr, nullptr, &settings);
  lighting.getInputPort(0)->setFx(column);
  material.getInputPort(0)->setFx(&lighting);
  const auto before =
      material.get3DRenderScene(0, nullptr, nullptr, nullptr, &settings);
  const auto a = otglb::renderTile(*after, tile)[16 * 32 + 16];
  const auto b = otglb::renderTile(*before, tile)[16 * 32 + 16];
  require(std::abs(a.b - b.b) < 1e-6,
          "lighting order changed material shading");
  material.getInputPort(0)->setFx(column);
  int canceled = 1;
  require(!material.get3DRenderScene(0, &canceled), "material cancellation");
  require(!material.get3DRenderScene(1, nullptr),
          "material ignored empty exposure");
  require(level->getAMLevel()->mesh() == original,
          "material modified source geometry");
  scene.getXsheet()->getFxDag()->getInternalFxs()->removeFx(&material);
}
void testShine(ToonzScene &scene, const QString &path) {
  TRasterFxP snapshot = makeAMLevelRenderFx(scene.getXsheet(), 0, 0);
  TFxP owner          = new AMMaterialFx;
  auto &fx            = *static_cast<AMMaterialFx *>(owner.getPointer());
  fx.getInputPort(0)->setFx(snapshot.getPointer());
  auto *enabled =
      dynamic_cast<TBoolParam *>(fx.getParams()->getParam("overrideSpecular"));
  auto *color =
      dynamic_cast<TPixelParam *>(fx.getParams()->getParam("specularColor"));
  auto *intensity = dynamic_cast<TDoubleParam *>(
      fx.getParams()->getParam("specularIntensity"));
  auto *file =
      dynamic_cast<TStringParam *>(fx.getParams()->getParam("materialFile"));
  require(enabled && color && intensity && file, "shine controls missing");
  require(!enabled->getValue(), "shine override changed file defaults");
  enabled->setValue(true);
  require(
      fx.getAMMaterialSummary(0).find(L"OT3D Override") != std::wstring::npos,
      "inspection did not identify specular override");
  set(fx, "specularSize", 10);
  set(fx, "specularIntensity", 25);
  otglb::LightingRig rig;
  rig.lights.push_back(otglb::DiffuseLight{});
  const auto sample = [&](double frame, const otglb::LightingRig &lights) {
    auto rendered = fx.get3DRenderScene(frame, nullptr, &lights);
    require(rendered && bool(rendered->sampleShader),
            "no direct-light material shader");
    return rendered->sampleShader(0, {{1.0 / 3, 1.0 / 3, 1.0 / 3}});
  };
  const auto white = sample(0, rig);
  require(white.b > .5,
          "fileless shine did not add a white highlight to red palette");
  auto subtractiveRig = rig;
  auto subtract       = rig.lights.front();
  subtract.intensity  = -1;
  subtractiveRig.lights.push_back(subtract);
  const auto darkened = sample(0, subtractiveRig);
  require(
      darkened.r < .001 && darkened.b < .001 && darkened.alpha == white.alpha,
      "negative light failed to cancel A:M diffuse and shine");
  color->setValue(0, TPixel32::Red);
  require(sample(0, rig).b < .001, "specular color not applied");
  color->setValue(0, TPixel32::White);
  set(fx, "specularSize", 0);
  require(sample(0, rig).b < .001, "zero-size shine remained visible");
  set(fx, "specularSize", 10);
  intensity->setValue(1, 0.0);
  require(sample(1, rig).b < .001 && sample(0, rig).b > .5,
          "animated shine intensity not sampled");
  TRenderSettings settings;
  require(fx.getAlias(0, settings) != fx.getAlias(1, settings),
          "animated shine shared cache entry");
  const QString saved = path + ".xml";
  {
    TOStream os{TFilePath(saved)};
    os << owner.getPointer();
  }
  TPersist *persist = nullptr;
  {
    TIStream is{TFilePath(saved)};
    is >> persist;
  }
  TFxP restored = dynamic_cast<TFx *>(persist);
  auto *restoredIntensity =
      restored ? dynamic_cast<TDoubleParam *>(
                     restored->getParams()->getParam("specularIntensity"))
               : nullptr;
  require(restoredIntensity && restoredIntensity->getValue(1) == 0 &&
              restoredIntensity->getValue(0) == 25,
          "keyed shine did not survive persistence");
  // Imported reflective materials still provide direct-light highlights.
  {
    QFile f(path);
    require(f.open(QIODevice::WriteOnly), "write shine material");
    f.write(
        "<MATERIALFILE>\nProductVersion=19.5\n<MATERIALS><MATERIAL><ATTRIBUTE>"
        "\nDiffuseColor=0 0 0\nSpecularColor=255 255 "
        "255\nSpecularSize=10\nSpecularIntensity=25\nReflectivity=60\n</"
        "ATTRIBUTE></MATERIAL></MATERIALS></MATERIALFILE>");
  }
  file->setValue(path.toStdWString());
  enabled->setValue(false);
  const auto imported = sample(0, rig);
  require(imported.r > .5 && imported.g > .5 && imported.b > .5,
          "reflectivity blocked imported shine");
  const auto noLights = sample(0, otglb::LightingRig{});
  require(noLights.r < .001, "unlit material produced a specular highlight");
  otglb::LightingRig ambient;
  ambient.ambient = 1;
  require(sample(0, ambient).r < .001, "ambient light produced shine");
  rig.lights[0].color = {{0, 0, 1}};
  const auto blue     = sample(0, rig);
  require(blue.r < .001 && blue.b > .5,
          "direct light color did not tint shine");
  rig.lights[0].color = {{1, 1, 1}};
  const auto result   = fx.get3DRenderScene(0, nullptr, &rig);
  require(!result->warnings.empty(), "deferred reflection diagnostic missing");
  otglb::ModelTransform camera;
  camera.camera      = true;
  camera.position[0] = 1000;
  const std::vector<otglb::ModelTransform> moves{camera};
  const auto moved = fx.get3DRenderScene(0, nullptr, &rig, &moves);
  require(moved && moved->sampleShader(0, {{1.0 / 3, 1.0 / 3, 1.0 / 3}}).r <
                       imported.r * .8,
          "camera movement did not change specular response");
  enabled->setValue(true);
  set(fx, "specularIntensity", 0);
  require(sample(0, rig).r < .001,
          "zero-intensity override did not suppress imported shine");
}
void testSurfaceSmoothing() {
  auto mesh = std::make_shared<otam::Mesh>();
  mesh->triangles.push_back(
      {{{{-8, 0, 0}, {8, 0, 0}, {-8, 8, 0}}}, {.7f, .7f, .7f}, 0});
  mesh->triangles.push_back(
      {{{{8, 0, 0}, {-8, 0, 0}, {-8, -8, 4}}}, {.7f, .7f, .7f}, 1});
  mesh->adjoiningPatches = {{0, 1}};
  TRasterFxP native(makeAMLevelRenderFx(mesh));
  ThreePointLightFx light;
  // Use owned FX so the downstream ports hold and release references normally.
  TFxP smoothingOwner = new SurfaceSmoothing3DFx;
  auto &node =
      *static_cast<SurfaceSmoothing3DFx *>(smoothingOwner.getPointer());
  TFxP transformOwner = new Transform3DFx;
  auto &middle = *static_cast<Transform3DFx *>(transformOwner.getPointer());
  node.getInputPort(0)->setFx(native.getPointer());
  middle.getInputPort(0)->setFx(&node);
  light.getInputPort(0)->setFx(&middle);
  set(light, "ambient", 0);
  set(light, "fillIntensity", 0);
  set(light, "rimIntensity", 0);
  set(light, "keyAzimuth", 0);
  set(light, "keyElevation", 30);
  const auto result =
      light.get3DRenderScene(0, nullptr, nullptr, nullptr, nullptr);
  require(result && result->triangles.size() == 2 && bool(result->sampleShader),
          "surface smoothing did not reach the native lighting path");
  const auto seam = [&](const otglb::RenderScene &scene) {
    return std::abs(scene.sampleShader(0, {1, 0, 0}).r -
                    scene.sampleShader(1, {0, 1, 0}).r);
  };
  require(seam(*result) < 1e-6, "smoothed shading did not meet at the edge");
  const auto baked = node.get3DRenderScene(0, nullptr);
  require(baked && bool(baked->sampleShader), "standalone smoothing is unlit");
  TRenderSettings info;
  TRectD bounds;
  require(node.doGetBBox(0, bounds, info) && bounds.getLx() == 16 &&
              bounds.getLy() == 16,
          "smoothing changed native model bounds");
  const auto alias = node.getAlias(0, info);
  set(node, "creaseAngle", 5);
  const auto sharp =
      light.get3DRenderScene(0, nullptr, nullptr, nullptr, nullptr);
  require(sharp && seam(*sharp) > 0.01 && sharp->bounds == result->bounds,
          "crease limit did not preserve hard shading");
  set(node, "strength", 0);
  const auto bypass = node.get3DRenderScene(0, nullptr);
  require(bypass && !bypass->sampleShader &&
              bypass->triangles[0].color == mesh->triangles[0].color &&
              node.getAlias(0, info) != alias && !mesh->triangles[0].hasNormals,
          "smoothing bypass changed source data or reused the active alias");
  set(node, "strength", 100);
  info.m_flatRender = true;
  const auto flat = node.get3DRenderScene(0, nullptr, nullptr, nullptr, &info);
  require(flat && !flat->sampleShader &&
              flat->triangles[0].color == mesh->triangles[0].color,
          "Flat Render did not bypass surface smoothing");
  const int canceled = 1;
  require(!node.get3DRenderScene(0, &canceled),
          "smoothing FX ignored cancellation");

  TFxP image      = new EnvironmentTestImageFx;
  TFxP reflection = new EnvironmentReflectionFx;
  reflection->getInputPort(0)->setFx(native.getPointer());
  reflection->getInputPort(1)->setFx(image.getPointer());
  node.getInputPort(0)->setFx(reflection.getPointer());
  set(node, "creaseAngle", 55);
  info.m_flatRender    = false;
  const auto reflected = evaluateEnvironment(light, 0, info);
  require(reflected && reflected->sampleShader && seam(*reflected) < 1e-6 &&
              reflected->sampleShader(0, {1, 0, 0}).r > 1,
          "environment reflections did not preserve smoothed HDR shading");
  const auto linear = evaluateEnvironmentFloat(node, 0);
  require(linear->isLinear() && linear->pixels(16)[16].r > 2,
          "smoothing output lost linear HDR reflections");
}

// Invalid insertion must stop before it needs scene/selection handles or
// changes the graph. Only the current Xsheet is needed for preflight.
class Rejected3DFxApplication final : public TApplication {
  TXsheetHandle *m_sheet;

public:
  explicit Rejected3DFxApplication(TXsheetHandle *sheet) : m_sheet(sheet) {}
  TFrameHandle *getCurrentFrame() const override { return nullptr; }
  TXshLevelHandle *getCurrentLevel() const override { return nullptr; }
  TXsheetHandle *getCurrentXsheet() const override { return m_sheet; }
  TObjectHandle *getCurrentObject() const override { return nullptr; }
  TColumnHandle *getCurrentColumn() const override { return nullptr; }
  TSceneHandle *getCurrentScene() const override { return nullptr; }
  ToolHandle *getCurrentTool() const override { return nullptr; }
  TSelectionHandle *getCurrentSelection() const override { return nullptr; }
  TOnionSkinMaskHandle *getCurrentOnionSkin() const override { return nullptr; }
  TPaletteHandle *getCurrentPalette() const override { return nullptr; }
  TFxHandle *getCurrentFx() const override { return nullptr; }
  PaletteController *getPaletteController() const override { return nullptr; }
  TColorStyle *getCurrentLevelStyle() const override { return nullptr; }
  int getCurrentLevelStyleIndex() const override { return 0; }
  void setCurrentLevelStyleIndex(int, bool) override {}
};

void testMultipleModels(ToonzScene &source, TFx *glb,
                        const QTemporaryDir &temp) {
  ToonzScene scene;
  auto *sheet = scene.getXsheet();
  require(sheet->setCell(0, 0, source.getXsheet()->getCell(0, 0)),
          "Multiple Models A:M exposure");
  TXshZeraryFxColumnP glbColumn = new TXshZeraryFxColumn(2);
  glbColumn->getZeraryColumnFx()->setZeraryFx(glb);
  sheet->insertColumn(1, glbColumn.getPointer());
  TFx *columns[] = {sheet->getColumn(0)->getFx(), sheet->getColumn(1)->getFx()};
  TFxP owner     = new MultipleModelsFx;
  auto &models   = *static_cast<MultipleModelsFx *>(owner.getPointer());
  for (int i = 0; i < 12; ++i) {
    if (i)
      require(models.addInputPort("Model" + std::to_string(i + 1),
                                  createDynamicFxPort(&models, 0), 0),
              "Multiple Models dynamic input");
    auto *port = models.getInputPort(i);
    require(canConnectFxPort(port, columns[i % 2]) &&
                !canConnectFxPort(port, sheet->getFxDag()->getXsheetFx()),
            "Multiple Models lost typed input validation");
    port->setFx(columns[i % 2]);
  }
  TRenderSettings info;
  const auto geometry = models.get3DRenderGeometry(0, nullptr);
  require(geometry && geometry->layers.size() == 12,
          "Multiple Models dropped a mixed-model input");
  require(!geometry->materialGroups.empty(),
          "Multiple Models lost native material group metadata");
  const auto foreground = geometry->layers.back().scene;
  models.getInputPort(0)->setFx(columns[1]);
  models.getInputPort(1)->setFx(columns[0]);
  const auto reordered = models.get3DRenderGeometry(0, nullptr);
  require(reordered &&
              reordered->layers.back().scene->triangles.size() ==
                  geometry->layers.front().scene->triangles.size() &&
              reordered->layers[10].scene->triangles.size() ==
                  foreground->triangles.size(),
          "Multiple Models input stacking order was ignored");
  models.getInputPort(0)->setFx(columns[0]);
  models.getInputPort(1)->setFx(columns[1]);
  models.set3DInputAffine(0, TTranslation(50, 0));
  const auto placed = models.get3DRenderGeometry(0, nullptr);
  require(placed->layers.back().affine[2] == 50,
          "Multiple Models lost per-input placement");
  // Live column wrappers are scene-owned. Duplicate the FX and reconnect its
  // inputs; recursive cloning is exercised on the expanded render tree below.
  const TFxP cloned = models.clone(false);
  auto *copy        = dynamic_cast<MultipleModelsFx *>(cloned.getPointer());
  require(copy && copy->getInputPortCount() == 12,
          "Multiple Models clone lost dynamic inputs");
  for (int i = 0; i < 12; ++i) {
    require(!canConnectFxPort(copy->getInputPort(i),
                              sheet->getFxDag()->getXsheetFx()),
            "Multiple Models clone created an untyped input");
    copy->getInputPort(i)->setFx(models.getInputPort(i)->getFx());
  }
  require(copy->get3DRenderGeometry(0, nullptr)->layers.back().affine[2] == 50,
          "Multiple Models clone lost input placement");
  // One lighting node must reach every model, before it is rasterized.
  TFxP lighting = new ThreePointLightFx;
  lighting->getInputPort(0)->setFx(&models);
  auto *light = static_cast<ThreePointLightFx *>(lighting.getPointer());
  set(*light, "masterIntensity", 0);
  const auto dark =
      light->get3DRenderScene(0, nullptr, nullptr, nullptr, &info);
  for (const auto &layer : dark->layers)
    require(layer.scene->triangles[0].color == std::array<float, 3>{{0, 0, 0}},
            "Multiple Models shared lighting missed a branch");
  set(*light, "masterIntensity", 100);
  set(*light, "ambient", 100);
  const auto lit = light->get3DRenderScene(0, nullptr, nullptr, nullptr, &info);
  for (const auto &layer : lit->layers)
    require(layer.scene->triangles[0].color[0] > 0,
            "Multiple Models shared lighting lost a mixed model");
  TFxP toon = new ToonLineFx;
  toon->getInputPort(0)->setFx(light);
  auto *outline       = static_cast<ToonLineFx *>(toon.getPointer());
  const auto outlined = outline->get3DRenderScene(0, nullptr);
  require(outlined && outlined->toonLine &&
              outlined->layers[0].scene->layers.size() == 12,
          "Multiple Models output lost Toon Line compatibility");
  TRaster32P raster(128, 128);
  TTile tile(raster, TPointD(-64, -64));
  outline->doCompute(tile, 0, info);
  require(coverage(raster) > 0, "Multiple Models raster output is empty");
  TFxP point = new PointLightFx;
  point->getInputPort(0)->setFx(outline);
  auto *bulb            = static_cast<PointLightFx *>(point.getPointer());
  const auto pointScene = bulb->get3DRenderScene(0, nullptr);
  require(pointScene && pointScene->toonLine,
          "Multiple Models lost Toon Line through a shared Point Light");
  bulb->doCompute(tile, 0, info);
  require(coverage(raster) > 0,
          "Multiple Models shared Point Light output is empty");
  int canceled = 1;
  require(!models.get3DRenderScene(0, &canceled),
          "Multiple Models ignored cancellation");
  // Regression for Add/Insert FX after the raster-only Xsheet node.
  TXsheetHandle handle;
  handle.setXsheet(sheet);
  Rejected3DFxApplication app(&handle);
  QList<TFxP> selected;
  selected << sheet->getFxDag()->getXsheetFx();
  const int count = sheet->getFxDag()->getInternalFxs()->getFxCount();
  TFxP rejected   = new PointLightFx;
  TFxCommand::insertFx(rejected.getPointer(), selected,
                       QList<TFxCommand::Link>(), &app, 0, 0);
  TFxCommand::addFx(rejected.getPointer(), selected, &app, 0, 0);
  require(sheet->getFxDag()->getInternalFxs()->getFxCount() == count &&
              !rejected->getInputPort(0)->getFx() &&
              models.getInputPort(0)->getFx() == columns[0],
          "incompatible 3D insertion modified the graph");
  TFxP rasterFx  = TFxUtil::makeAffine(sheet->getFxDag()->getXsheetFx(),
                                       TTranslation(10, 0));
  auto *internal = sheet->getFxDag()->getInternalFxs();
  internal->addFx(rasterFx.getPointer());
  internal->addFx(light);
  const int replacementCount = internal->getFxCount();
  TFxHandle fxHandle;
  fxHandle.setFx(rasterFx.getPointer());
  QList<TFxP> replaceRaster;
  replaceRaster << rasterFx;
  TFxCommand::replaceFx(rejected.getPointer(), replaceRaster, &handle,
                        &fxHandle);
  require(
      rasterFx->getInputPort(0)->getFx() == sheet->getFxDag()->getXsheetFx() &&
          internal->getFxCount() == replacementCount &&
          fxHandle.getFx() == rasterFx.getPointer(),
      "replacement accepted raster input on a typed 3D port");
  fxHandle.setFx(light);
  QList<TFxP> replaceLight;
  replaceLight << lighting;
  TFxCommand::replaceFx(rasterFx.getPointer(), replaceLight, &handle,
                        &fxHandle);
  require(outline->getInputPort(0)->getFx() == light &&
              internal->getFxCount() == replacementCount &&
              fxHandle.getFx() == light,
          "replacement broke a downstream typed 3D connection");
  internal->removeFx(rasterFx.getPointer());
  internal->removeFx(light);
  models.set3DInputAffine(0, TAffine());
  sheet->getFxDag()->getInternalFxs()->addFx(&models);
  const TFxP tree = buildSceneFx(&scene, 0, sheet, owner, BSFX_NO_TR);
  auto *built     = dynamic_cast<MultipleModelsFx *>(tree.getPointer());
  require(built && built->get3DRenderGeometry(0, nullptr)->layers.size() == 12,
          "Multiple Models render tree flattened model inputs");
  const TFxP renderClone = tree->clone(true);
  auto *renderCopy = dynamic_cast<MultipleModelsFx *>(renderClone.getPointer());
  require(renderCopy &&
              renderCopy->get3DRenderGeometry(0, nullptr)->layers.size() == 12,
          "Multiple Models recursive render clone lost mixed-model inputs");
  const auto saved = temp.filePath("multiple-models.xml");
  {
    TOStream stream{TFilePath(saved)};
    stream << sheet;
  }
  TPersist *persist = nullptr;
  {
    TIStream stream{TFilePath(saved)};
    stream >> persist;
  }
  std::unique_ptr<TPersist> restoredOwner(persist);
  auto *restored = dynamic_cast<TXsheet *>(persist);
  require(restored, "Multiple Models scene restore failed");
  auto *fxs                = restored->getFxDag()->getInternalFxs();
  MultipleModelsFx *loaded = nullptr;
  for (int i = 0; i < fxs->getFxCount(); ++i)
    if (auto *fx = dynamic_cast<MultipleModelsFx *>(fxs->getFx(i))) loaded = fx;
  require(loaded && loaded->getInputPortCount() == 12,
          "Multiple Models persistence lost the dynamic stack");
  for (int i = 0; i < 12; ++i)
    require(loaded->getInputPort(i)->getFx() &&
                dynamic_cast<T3DSourcePort *>(loaded->getInputPort(i)),
            "Multiple Models persistence lost a typed connection");
}

void testRenderModes(ToonzScene &scene, TXshLevel *level, const QString &path) {
  auto *sheet  = scene.getXsheet();
  auto *column = sheet->getColumn(0)->getFx();
  TRenderSettings normal, dark, flat;
  dark.m_disableDefaultLighting = true;
  flat                          = dark;
  flat.m_flatRender             = true;
  require(!normal.m_flatRender && !normal.m_disableDefaultLighting &&
              !(normal == dark) && !(dark == flat) &&
              normal.toString() != dark.toString() &&
              dark.toString() != flat.toString(),
          "render modes share a cache identity or changed legacy defaults");
  const auto base  = render(scene, normal);
  const auto black = render(scene, dark);
  require(coverage(base) > 0 && brightness(base) > 0 &&
              coverage(black) == coverage(base) && brightness(black) == 0,
          "native model without a rig must render opaque black");
  TFxP owner  = new ThreePointLightFx;
  auto &light = *static_cast<ThreePointLightFx *>(owner.getPointer());
  light.getInputPort(0)->setFx(column);
  sheet->getFxDag()->getInternalFxs()->addFx(&light);
  sheet->getFxDag()->removeFromXsheet(column);
  sheet->getFxDag()->addToXsheet(&light);
  require(brightness(render(scene, dark)) > 0,
          "default lighting switch disabled an explicit native rig");
  set(light, "masterIntensity", 0);
  require(brightness(render(scene, normal)) == 0,
          "connected lighting FX did not affect normal output");
  require(brightness(render(scene, flat)) == brightness(base),
          "flat render failed to bypass the FX graph and lighting");
  // An output disconnection must not hide the source canvas in flat mode.
  sheet->getFxDag()->getOutputFx(0)->getInputPort(0)->setFx(nullptr);
  require(brightness(render(scene, flat)) == brightness(base),
          "flat render depended on a connected output FX");
  sheet->getColumn(0)->setPreviewVisible(false);
  require(coverage(render(scene, flat)) == 0,
          "flat render included a hidden source column");
  sheet->getColumn(0)->setPreviewVisible(true);
  auto *object = sheet->getStageObject(TStageObjectId::ColumnId(0));
  object->getParam(TStageObject::T_X)->setValue(0, 10);
  require(coverage(render(scene, flat)) == 0,
          "flat render discarded stage placement");
  object->getParam(TStageObject::T_X)->setValue(0, 0);
  // Settings must be independent for output and preview and survive reopening.
  scene.getProperties()->getOutputProperties()->setRenderSettings(flat);
  scene.getProperties()->getPreviewProperties()->setRenderSettings(dark);
  {
    TOStream out{TFilePath(path)};
    scene.getProperties()->saveData(out);
  }
  TSceneProperties restored;
  {
    TIStream in{TFilePath(path)};
    restored.loadData(in, false);
  }
  const auto &out     = restored.getOutputProperties()->getRenderSettings();
  const auto &preview = restored.getPreviewProperties()->getRenderSettings();
  require(out.m_flatRender && out.m_disableDefaultLighting &&
              !preview.m_flatRender && preview.m_disableDefaultLighting,
          "output/preview render modes did not survive persistence");
  // A nested xsheet inherits the flat composition policy.
  ToonzScene nestedScene;
  TXshChildLevelP child = new TXshChildLevel;
  child->setScene(&nestedScene);
  require(child->getXsheet()->setCell(0, 0, TXshCell(level, TFrameId(1))),
          "nested model exposure");
  child->getXsheet()->getFxDag()->getOutputFx(0)->getInputPort(0)->setFx(
      nullptr);
  require(nestedScene.getXsheet()->setCell(
              0, 0, TXshCell(child.getPointer(), TFrameId(1))),
          "nested exposure");
  require(brightness(render(nestedScene, flat)) > 0,
          "flat policy was lost in a nested xsheet");
  ToonzScene imageScene;
  TFxP image = TFx::create("colorCardFx");
  require(image, "image source unavailable");
  auto *color =
      dynamic_cast<TPixelParam *>(image->getParams()->getParam("color"));
  require(color, "image color parameter unavailable");
  color->setValue(0, TPixel32::Red);
  TXshZeraryFxColumnP imageColumn = new TXshZeraryFxColumn(1);
  imageColumn->getZeraryColumnFx()->setZeraryFx(image.getPointer());
  imageScene.getXsheet()->insertColumn(0, imageColumn.getPointer());
  const auto imageBase = brightness(render(imageScene, normal));
  require(imageBase > 0 && brightness(render(imageScene, dark)) == imageBase &&
              brightness(render(imageScene, flat)) == imageBase,
          "render modes changed unlit image source colors");
  scene.getProperties()->getOutputProperties()->setRenderSettings(normal);
}
void testSceneGroup(const QString &path, const QTemporaryDir &temp) {
  ToonzScene scene;
  auto *level     = scene.loadLevel(TFilePath(path));
  auto *sheet     = scene.getXsheet();
  TFxP mergeOwner = new Merge3DFx;
  auto &merge     = *static_cast<Merge3DFx *>(mergeOwner.getPointer());
  auto *shared =
      dynamic_cast<TBoolParam *>(merge.getParams()->getParam("sharedDepth"));
  require(shared && shared->getValue(),
          "new merge must default to shared 3D depth");
  for (int i = 0; i < 49; ++i) {
    require(sheet->setCell(0, i, TXshCell(level, TFrameId(1))),
            "expose group model");
    if (i >= 2) {
      const auto name = "Model" + std::to_string(i - 1);
      require(merge.addInputPort(name, merge.createDynamicPort(0), 0),
              "grow typed model input");
    }
    merge.getInputPort(i)->setFx(sheet->getColumn(i)->getFx());
    auto *object = sheet->getStageObject(TStageObjectId::ColumnId(i));
    object->getParam(TStageObject::T_X)->setValue(0, (i % 7) * 0.25);
    object->getParam(TStageObject::T_Y)->setValue(0, (i / 7) * 0.25);
    object->getParam(TStageObject::T_Z)->setValue(0, (i % 3) * 10);
  }
  const auto before  = merge.get3DRenderGeometry(0, nullptr);
  const auto sources = otglb::depthSources(*before);
  require(sources.size() == 49, "49-model scene geometry query");
  TFxP transformOwner = new Transform3DFx;
  auto &transform = *static_cast<Transform3DFx *>(transformOwner.getPointer());
  transform.getInputPort(0)->setFx(&merge);
  set(transform, "positionX", 30);
  set(transform, "positionY", -12);
  set(transform, "rotationY", 25);
  set(transform, "rotationZ", 30);
  set(transform, "scaleX", 120);
  const auto after  = transform.get3DRenderGeometry(0, nullptr);
  const auto moved  = otglb::depthSources(*after);
  const auto matrix = otam::multiply(
      otam::translation(30, -12, 0),
      otam::multiply(otam::rotation(0, 25, 30), otam::scaling(1.2, 1, 1)));
  require(moved.size() == 49, "group controller lost models");
  for (std::size_t i = 0; i < sources.size(); ++i) {
    const auto &a = *sources[i].scene, &b = *moved[i].scene;
    require(a.unprojectPoint && b.unprojectPoint,
            "editing geometry has no world pose");
    const auto p        = a.unprojectPoint(a.triangles[0].vertices[0]);
    const auto expected = otam::transform(matrix, p);
    const auto actual   = b.unprojectPoint(b.triangles[0].vertices[0]);
    for (int k = 0; k < 3; ++k)
      require(std::abs(expected[k] - actual[k]) < 1e-6,
              "group rotation/scale did not reach every world-space model");
  }
  auto built       = buildSceneFx(&scene, 0, sheet, transformOwner, BSFX_NO_TR);
  TFxP clone       = built->clone(true);
  const auto *copy = dynamic_cast<T3DRenderSource *>(clone.getPointer());
  require(
      copy &&
          otglb::depthSources(*copy->get3DRenderGeometry(0, nullptr)).size() ==
              49,
      "render clone lost expanded model inputs");
  auto *dag = sheet->getFxDag();
  dag->getInternalFxs()->addFx(&merge);
  dag->getInternalFxs()->addFx(&transform);
  const auto saved = temp.filePath("merge-group.xml");
  {
    TOStream stream{TFilePath(saved)};
    stream << sheet;
  }
  TPersist *persist = nullptr;
  {
    TIStream stream{TFilePath(saved)};
    stream >> persist;
  }
  std::unique_ptr<TPersist> owner(persist);
  auto *restored = dynamic_cast<TXsheet *>(persist);
  require(restored, "restore group sheet");
  auto *fxs                = restored->getFxDag()->getInternalFxs();
  Merge3DFx *restoredMerge = nullptr;
  for (int i = 0; i < fxs->getFxCount(); ++i)
    if (auto *fx = dynamic_cast<Merge3DFx *>(fxs->getFx(i))) restoredMerge = fx;
  require(restoredMerge && restoredMerge->getInputPortCount() == 49,
          "scene reload lost model inputs");
  for (int i = 0; i < 49; ++i)
    require(dynamic_cast<T3DSourcePort *>(restoredMerge->getInputPort(i)) &&
                restoredMerge->getInputPort(i)->getFx(),
            "scene reload lost typed model connection");
  require(dynamic_cast<TBoolParam *>(
              restoredMerge->getParams()->getParam("sharedDepth"))
              ->getValue(),
          "scene reload lost shared depth mode");

  // Old files have the same Foreground/Background names and no sharedDepth tag.
  TFxP empty        = new Merge3DFx;
  const auto legacy = temp.filePath("legacy-merge.xml");
  {
    TOStream stream{TFilePath(legacy)};
    stream << empty.getPointer();
  }
  QFile file(legacy);
  require(file.open(QIODevice::ReadOnly), "read legacy merge fixture");
  auto text = file.readAll();
  file.close();
  const auto start = text.indexOf("<sharedDepth>");
  const auto end   = text.indexOf("</sharedDepth>", start);
  require(start >= 0 && end >= start, "serialized Shared Depth parameter");
  text.remove(start, end + int(sizeof("</sharedDepth>") - 1) - start);
  require(file.open(QIODevice::WriteOnly | QIODevice::Truncate),
          "write legacy merge fixture");
  file.write(text);
  file.close();
  persist = nullptr;
  {
    TIStream stream{TFilePath(legacy)};
    stream >> persist;
  }
  std::unique_ptr<TPersist> legacyOwner(persist);
  auto *old = dynamic_cast<Merge3DFx *>(persist);
  require(old && !dynamic_cast<TBoolParam *>(
                      old->getParams()->getParam("sharedDepth"))
                      ->getValue(),
          "old 3D Merge scene changed composition");
}
}  // namespace
int main(int argc, char **argv) {
  QGuiApplication app(argc, argv);
  TThread::init();
  TRenderer::initialize();
  try {
    QTemporaryDir temp;
    require(temp.isValid(), "temporary directory");
    const QString path = temp.filePath("model.mdl");
    {
      QFile f(path);
      require(f.open(QIODevice::WriteOnly), "write fixture");
      require(f.write(amtest::source.data(), amtest::source.size()) ==
                  qint64(amtest::source.size()),
              "write complete fixture");
    }
    ToonzScene scene;
    scene.setScenePath(TFilePath(temp.filePath("scene.tnz")));
    auto *level = scene.loadLevel(TFilePath(path));
    require(level && level->getAMLevel(), "native model load");
    auto *xsheet = scene.getXsheet();
    require(xsheet->setCell(0, 0, TXshCell(level, TFrameId(1))),
            "expose model");
    auto *column = xsheet->getColumn(0)->getFx();
    require(isAMModelColumn(column), "native column classification");
    testViewerBatch(xsheet);
    TRasterFxP environmentSnapshot = makeAMLevelRenderFx(xsheet, 0, 0);
    testGeneratedEnvironment(column);
    testEnvironment(scene, column, environmentSnapshot.getPointer(),
                    temp.filePath("environment.xml"));
    testImageBasedLighting(scene, column, environmentSnapshot.getPointer(),
                           temp.filePath("ibl.xml"));
    testMaterials(scene, level, column, temp.filePath("surface.mat"));
    testInkLine(temp.filePath("ink-lines.mdl"));
    testDistortionCage(temp);
    testVectorInkLine(temp);
    testToonLine(scene);
    testShine(scene, temp.filePath("shine.mat"));
    testSurfaceSmoothing();
    testSceneGroup(path, temp);
    const auto original = level->getAMLevel()->mesh();
    TFxP transformOwner = new Transform3DFx;
    auto &transform =
        *static_cast<Transform3DFx *>(transformOwner.getPointer());
    TFxP lightOwner = new ThreePointLightFx;
    auto &light = *static_cast<ThreePointLightFx *>(lightOwner.getPointer());
    auto *port  = transform.getInputPort(0);
    require(canConnectFxPort(port, column), "transform rejects native column");
    require(canConnectFxPort(light.getInputPort(0), column),
            "lighting rejects native column");
    port->setFx(column);
    auto initial = transform.get3DRenderGeometry(0, nullptr);
    require(initial && !initial->triangles.empty(),
            "native column geometry unavailable");
    set(transform, "rotationY", 60);
    auto rotated = transform.get3DRenderGeometry(0, nullptr);
    require(rotated && std::abs(rotated->bounds[2] - initial->bounds[2]) > 1,
            "Y rotation did not change model projection");
    set(transform, "rotationY", 0);
    set(transform, "rotationX", 60);
    rotated = transform.get3DRenderGeometry(0, nullptr);
    require(rotated && std::abs(rotated->bounds[3] - initial->bounds[3]) > 1,
            "X rotation did not change model projection");
    set(transform, "rotationX", 0);
    // Reject unsupported ordinary columns before touching the graph or undo.
    TXshSimpleLevelP drawing = new TXshSimpleLevel;
    drawing->setType(PLI_XSHLEVEL);
    require(xsheet->setCell(0, 1, TXshCell(drawing.getPointer(), TFrameId(1))),
            "expose 2D");
    auto *ordinary = xsheet->getColumn(1)->getFx();
    require(!canConnectFxPort(port, ordinary),
            "ordinary drawing accepted as 3D geometry");
    TXsheetHandle handle;
    handle.setXsheet(xsheet);
    TFxCommand::setParent(ordinary, &transform, 0, &handle);
    require(port->getFx() == column,
            "invalid connection replaced valid source");
    // Model -> Lighting and Model -> Transform -> Lighting both render pixels.
    TRenderSettings info;
    TRaster32P raster(128, 128);
    TTile tile(raster, TPointD(-64, -64));
    light.getInputPort(0)->setFx(column);
    light.doCompute(tile, 0, info);
    require(coverage(raster) > 0, "direct model lighting produced no pixels");
    light.getInputPort(0)->setFx(&transform);
    light.doCompute(tile, 0, info);
    require(coverage(raster) > 0,
            "transformed model lighting produced no pixels");
    set(light, "masterIntensity", 0);
    light.doCompute(tile, 0, info);
    bool hasBlack = false;
    for (int y = 0; y < 128; ++y)
      for (int x = 0; x < 128; ++x) {
        auto p = raster->pixels(y)[x];
        if (p.m && !p.r && !p.g && !p.b) hasBlack = true;
      }
    require(hasBlack, "lighting did not shade native model geometry");
    set(light, "masterIntensity", 100);
    auto *lightMode =
        dynamic_cast<TIntEnumParam *>(light.getParams()->getParam("lightMode"));
    require(lightMode && lightMode->getValue() == 0,
            "legacy lighting must default to directional");
    lightMode->setValue(1);
    set(light, "ambient", 0);
    set(light, "fillIntensity", 0);
    set(light, "rimIntensity", 0);
    set(light, "keyAzimuth", 0);
    set(light, "keyElevation", 0);
    set(light, "rigRadius", 100);
    set(light, "rigPositionZ", 100);
    const auto front =
        light.get3DRenderScene(0, nullptr, nullptr, nullptr, &info);
    set(light, "rigPositionZ", -200);
    const auto rear =
        light.get3DRenderScene(0, nullptr, nullptr, nullptr, &info);
    require(front && rear && !front->triangles.empty() &&
                front->triangles.size() == rear->triangles.size() &&
                front->triangles[0].color[0] > rear->triangles[0].color[0] &&
                front->bounds == rear->bounds,
            "moving the rig did not shade the native model independently");
    lightMode->setValue(0);
    // Immutable render snapshots, cloning and column transparency retain 3D.
    TRasterFxP snapshot = makeAMLevelRenderFx(xsheet, 0, 0);
    require(snapshot && canConnectFxPort(port, snapshot.getPointer()),
            "snapshot is not a 3D source");
    require(
        setAMLevelColorFilter(snapshot.getPointer(), TPixel32(0, 0, 0, 128)),
        "snapshot filter");
    TRasterFxP copy = dynamic_cast<TRasterFx *>(snapshot->clone());
    port->setFx(copy.getPointer());
    transform.doCompute(tile, 0, info);
    const double halfCoverage = coverage(raster);
    require(halfCoverage > 0, "filtered model is empty");
    require(setAMLevelColorFilter(copy.getPointer(), TPixel32::Black),
            "cloned snapshot filter");
    transform.doCompute(tile, 0, info);
    require(coverage(raster) > halfCoverage * 1.9,
            "model opacity was discarded");
    port->setFx(column);
    // Exercise FxBuilder, not just a direct typed-port connection.
    xsheet->getFxDag()->getInternalFxs()->addFx(&transform);
    xsheet->getFxDag()->getInternalFxs()->addFx(&light);
    TFxP tree        = buildSceneFx(&scene, 0, xsheet, lightOwner, BSFX_NO_TR);
    auto *renderRoot = dynamic_cast<TRasterFx *>(tree.getPointer());
    TRectD bounds;
    require(renderRoot && renderRoot->doGetBBox(0, bounds, info) &&
                !bounds.isEmpty(),
            "native model was lost while building the render tree");
    require(level->getAMLevel()->mesh() == original,
            "FX modified the authoritative preview mesh");
    // A mixed native/GLB group retains both source contracts for shared light.
    const auto glbPath = temp.filePath("model.glb");
    {
      const auto bytes = triangleGlb();
      QFile f(glbPath);
      require(f.open(QIODevice::WriteOnly) &&
                  f.write(reinterpret_cast<const char *>(bytes.data()),
                          bytes.size()) == qint64(bytes.size()),
              "write mixed-group GLB fixture");
    }
    TFxP glbOwner = new GlbModelFx;
    auto &glb     = *static_cast<GlbModelFx *>(glbOwner.getPointer());
    auto *file =
        dynamic_cast<TStringParam *>(glb.getParams()->getParam("modelFile"));
    require(file, "mixed-group GLB file parameter");
    file->setValue(glbPath.toStdWString());
    testMultipleModels(scene, &glb, temp);
    TFxP mergeOwner = new Merge3DFx;
    auto &merge     = *static_cast<Merge3DFx *>(mergeOwner.getPointer());
    dynamic_cast<TBoolParam *>(merge.getParams()->getParam("sharedDepth"))
        ->setValue(false);
    merge.getInputPort(0)->setFx(column);
    merge.getInputPort(1)->setFx(&glb);
    light.getInputPort(0)->setFx(&merge);
    set(light, "masterIntensity", 0);
    const auto darkGroup =
        light.get3DRenderScene(0, nullptr, nullptr, nullptr, &info);
    require(darkGroup && darkGroup->layers.size() == 2,
            "mixed native/GLB sources were not retained");
    for (const auto &layer : darkGroup->layers)
      require(
          layer.scene->triangles[0].color == std::array<float, 3>{{0, 0, 0}},
          "shared light failed to shade a mixed-group branch");
    set(light, "masterIntensity", 100);
    set(light, "ambient", 100);
    const auto litGroup =
        light.get3DRenderScene(0, nullptr, nullptr, nullptr, &info);
    for (const auto &layer : litGroup->layers)
      require(layer.scene->triangles[0].color[0] > 0,
              "shared light failed to illuminate a mixed-group branch");
    light.doCompute(tile, 0, info);
    require(coverage(raster) > 0, "mixed-group raster output is empty");
    light.getInputPort(0)->setFx(&transform);
    int canceled = 1;
    require(!transform.get3DRenderScene(0, &canceled),
            "cancellation not honored");
    require(!transform.get3DRenderScene(1, nullptr),
            "empty exposure rendered a stale model");
    {
      TFxP pointOwner = new PointLightFx;
      auto &point     = *static_cast<PointLightFx *>(pointOwner.getPointer());
      point.getInputPort(0)->setFx(column);
      set(point, "positionZ", 100);
      set(point, "falloffRadius", 100);
      const auto lit =
          point.get3DRenderScene(0, nullptr, nullptr, nullptr, &info);
      require(lit && lit->worldCenter && lit->projectTriangle &&
                  lit->placeWorldPoint,
              "native Point Light lost targeting/camera metadata");
      otglb::RenderTile request;
      request.width = request.height = 128;
      request.x = request.y = -64;
      const auto pixels     = otglb::renderTile(*lit, request);
      bool illuminated      = false;
      for (const auto &p : pixels) illuminated |= p.r > .01;
      require(illuminated, "Point Light did not illuminate native A:M model");
      auto *visible =
          dynamic_cast<TBoolParam *>(point.getParams()->getParam("visible"));
      visible->setValue(true);
      set(point, "visibleSize", 5);
      const auto drawn =
          point.get3DRenderScene(0, nullptr, nullptr, nullptr, &info);
      require(drawn->triangles.size() > lit->triangles.size(),
              "visible Point Light lost native camera geometry");
      point.getInputPort(1)->setFx(column);
      const TFxP built =
          buildSceneFx(&scene, 0, xsheet, pointOwner, BSFX_NO_TR);
      require(dynamic_cast<PointLightFx *>(built.getPointer()),
              "native Target expansion flattened Point Light");
    }
    testRenderModes(scene, level, temp.filePath("render-settings.xml"));
    std::cout << "A:M native FX connections, transforms, lighting, filters and "
                 "render tree passed\n";
    return 0;
  } catch (const TException &e) {
    std::cerr << QString::fromStdWString(e.getMessage()).toStdString() << '\n';
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
  }
  return 1;
}
