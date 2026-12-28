// Native integration regression; synthetic fixtures, no A:M host or graphics
// context.
#include "amfixture.h"
#include "amaction.h"
#include "ambones.h"
#include "ext/plasticskeletondeformation.h"
#include "../../glb/tests/glbfixture.h"
#include "toonz/txshglblevel.h"
#include "toonz/txshamlevel.h"
#include "toonz/amlevelrender.h"
#include "toonz/toonzscene.h"
#include "toonz/levelset.h"
#include "toonz/sceneresources.h"
#include "toonz/txsheet.h"
#include "toonz/txshcell.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshsimplelevel.h"
#include "toonz/txshleveltypes.h"
#include "toonz/tstageobject.h"
#include "toonz/stage.h"
#include "toonz/stageplayer.h"
#include "trasterimage.h"
#include "toonz/stagevisitor.h"
#include "toonz/onionskinmask.h"
#include "toonz/tcolumnfx.h"
#include "toonz/vectoraction.h"
#include "tregion.h"
#include "tstroke.h"
#include "tfiletype.h"
#include "toutputproperties.h"
#include "toonz/sceneproperties.h"
#include "toonzqt/gutil.h"
#include "tstream.h"
#include "tdoublekeyframe.h"
#include "tdoubleparam.h"
#include "ttile.h"
#include "traster.h"
#include "trenderer.h"
#include "tthread.h"
#include <QGuiApplication>
#include <QUrl>
#include <QTemporaryDir>
#include <QFile>
#include <QDir>
#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>
namespace {
void check(bool result, const char *message) {
  if (!result) throw std::runtime_error(message);
}
void nearlyEqual(double a, double b,
                 const char *message = "coordinate/parameter mismatch") {
  check(std::abs(a - b) < 1e-7, message);
}

// Row zero contains two A:M instances, an overlay drawing and a GLB model.
void checkModelDrawOrder(ToonzScene &scene) {
  struct Recorder final : Stage::Visitor {
    using Stage::Visitor::Visitor;
    std::vector<int> order;
    void onImage(const Stage::Player &player) override {
      check(player.m_column == 2, "model unexpectedly visited as a 2D image");
      order.push_back(player.m_column);
    }
    void onRasterImage(TRasterImage *, const Stage::Player &player) override {
      onImage(player);
    }
    void enableMask() override {}
    void disableMask() override {}
    void beginMask() override {}
    void endMask() override {}
  };
  ImagePainter::VisualSettings settings;
  Recorder recorder(settings);
  OnionSkinMask onion;
  onion.setShiftTraceStatus(OnionSkinMask::DISABLED);
  Stage::VisitArgs args;
  args.m_scene = &scene;
  args.m_xsh   = scene.getXsheet();
  args.m_col   = 2;
  args.m_osm   = &onion;
  auto matches = [&](const std::vector<int> &expected) {
    recorder.order.clear();
    Stage::visit(recorder, args);
    return recorder.order == expected;
  };
  check(matches({2}), "ordinary stage visit changed without model drawers");
  for (int col : {0, 1, 3})
    args.m_columnDrawers[col] = [&, col] { recorder.order.push_back(col); };
  check(matches({0, 1, 2, 3}),
        "models did not bracket the drawing exactly once");

  auto *model = args.m_xsh->getStageObject(TStageObjectId::ColumnId(1));
  model->getParam(TStageObject::T_SO)->setValue(0, 1);
  check(matches({0, 2, 3, 1}), "model ignored stacking order");
  model->getParam(TStageObject::T_Z)->setValue(0, -1);
  check(matches({1, 0, 2, 3}),
        "model depth did not take priority over stacking order");
  model->getParam(TStageObject::T_Z)->deleteKeyframe(0);
  model->getParam(TStageObject::T_SO)->deleteKeyframe(0);

  auto *glb = args.m_xsh->getColumn(3);
  glb->setCamstandVisible(false);
  check(matches({0, 1, 2}), "hidden model still drew over the drawing");
  glb->setCamstandVisible(true);
}

void checkPaletteOpacity(const QTemporaryDir &temp) {
  const auto path = temp.filePath("canopy.mdl");
  auto writeModel = [&](int transparency) {
    auto data = QByteArray::fromStdString(amtest::source);
    data.replace("Name=Red", "Name=Glass - canopy\nTransparency=" +
                                 QByteArray::number(transparency));
    QFile file(path);
    check(file.open(QIODevice::WriteOnly) && file.write(data) == data.size(),
          "write canopy fixture");
  };
  writeModel(78);
  ToonzScene scene;
  scene.setScenePath(TFilePath(temp.filePath("canopy.tnz")));
  auto *loaded = scene.loadLevel(TFilePath(path));
  auto *level  = loaded ? loaded->getAMLevel() : nullptr;
  check(level && level->sourceStyleColors().at(2).m == 56 &&
            level->getPalette()->getStyle(2)->getMainColor().m == 56,
        "78 percent transparency did not initialize palette alpha 56");
  const auto original = level->renderMesh();
  nearlyEqual(original->triangles.front().opacity, .22);
  auto *style = level->getPalette()->getStyle(2);
  style->setMainColor(TPixel32(255, 0, 0, 0));
  check(level->updatePaletteColors() &&
            level->renderMesh()->triangles.front().opacity == 0,
        "zero alpha left the canopy visible");
  style->setMainColor(level->sourceStyleColors().at(2));
  check(level->updatePaletteColors() && level->renderMesh() == original,
        "reset did not restore the original surface");

  // Save two alpha keys with identical RGB, then sample in reverse order.
  auto *palette = level->getPalette();
  palette->setKeyframe(2, 0);
  style->setMainColor(TPixel32::Red);
  palette->setKeyframe(2, 10);
  check(level->updatePaletteColors(), "opacity keys ignored");
  const TFilePath saved(temp.filePath("opacity-keys.tnz"));
  {
    TOStream out(saved);
    out << level;
  }
  TPersist *persist = nullptr;
  {
    TIStream in(saved);
    in >> persist;
  }
  std::unique_ptr<TPersist> owner(persist);
  auto *reopened = dynamic_cast<TXshAMLevel *>(persist);
  check(reopened, "could not reopen canopy level");
  reopened->setScene(&scene);
  writeModel(0);
  reopened->load();
  check(reopened->sourceStyleColors().at(2).m == 255 &&
            reopened->getPalette()->getKeyframeCount(2) == 2,
        "reloading the source discarded alpha keys");
  const auto opaque = reopened->renderMesh(10);
  const auto tween  = reopened->renderMesh(5);
  const auto glass  = reopened->renderMesh(0);
  nearlyEqual(glass->triangles.front().opacity, 56.0 / 255);
  nearlyEqual(opaque->triangles.front().opacity, 1);
  check(std::abs(tween->triangles.front().opacity - 155.5 / 255) < 1.0 / 255,
        "interpolated alpha lost on a held model");
}
void checkNativeBones(const QTemporaryDir &temp) {
  const QString path = temp.filePath("bone-model.mdl");
  {
    QFile file(path);
    const auto source = amtest::rigidBoneSource();
    check(file.open(QIODevice::WriteOnly) &&
              file.write(source.data(), qint64(source.size())) ==
                  qint64(source.size()),
          "write rigid bone fixture");
  }
  ToonzScene scene;
  scene.setScenePath(TFilePath(temp.filePath("bone-scene.tnz")));
  auto *sheet  = scene.getTopXsheet();
  auto *loaded = scene.loadLevel(TFilePath(path));
  auto *level  = loaded ? loaded->getAMLevel() : nullptr;
  check(level && level->editableModel() &&
            level->editableModel()->bones.size() == 2,
        "native level lost its imported rig");
  const TXshCell cell(level, TFrameId(1));
  for (int row : {0, 5, 10}) {
    check(sheet->setCell(row, 0, cell), "expose bone animation");
    check(sheet->setCell(row, 1, cell), "expose independent model instance");
  }

  auto animation = std::make_shared<otam::BoneAnimation>();
  auto &keys     = animation->tracks[level->editableModel()->bones[1].path];
  keys[0]        = {};
  otam::rotateBone(keys[10], 2, std::acos(-1.0) / 2);
  auto *column = sheet->getColumn(0)->getLevelColumn();
  column->setAMBones({TXshLevelP(level), animation});
  const auto rest  = prepareNativeModelGeometry(sheet, 0, 0, false);
  const auto mid   = prepareNativeModelGeometry(sheet, 0, 5, false);
  const auto posed = prepareNativeModelGeometry(sheet, 0, 10, false);
  const auto other = prepareNativeModelGeometry(sheet, 1, 10, false);
  const auto editing =
      prepareNativeModelGeometry(sheet, 0, 10, false, false, false);
  check(rest && mid && posed && other && editing,
        "native bone render snapshot missing");
  const auto curve = [](const otam::Mesh &mesh) -> const otam::InkCurve & {
    return mesh.splines.front().curves.front();
  };
  check(
      curve(*rest).points != curve(*mid).points &&
          curve(*mid).points != curve(*posed).points &&
          curve(*rest).points == curve(*other).points &&
          curve(*rest).points == curve(*editing).points,
      "bone animation leaked between instances or skipped spline deformation");

  const auto finalPose = prepareAMLevelGeometry(sheet, 0, 10, false);
  check(finalPose && curve(*finalPose).points == curve(*posed).points &&
            finalPose->triangles.front().vertices ==
                posed->triangles.front().vertices,
        "native bones differ between Viewer and render geometry");
  TRasterFxP restFx(makeNativeModelRenderFx(sheet, 0, 0, false));
  TRasterFxP posedFx(makeNativeModelRenderFx(sheet, 0, 10, false));
  check(restFx->getAlias(0, TRenderSettings()) !=
            posedFx->getAlias(10, TRenderSettings()),
        "native bone motion reused the rest render cache identity");

  const auto savedPath = scene.getScenePath();
  scene.save(savedPath, nullptr, false);
  ToonzScene restored;
  restored.loadTnzFile(savedPath);
  auto *reopened      = restored.getTopXsheet();
  auto *reopenedLevel = reopened->getCell(0, 0).m_level->getAMLevel();
  check(reopenedLevel, "native bone level did not reopen");
  reopenedLevel->load();
  auto reopenedRig = reopened->getColumn(0)->getLevelColumn()->getAMBones();
  check(reopenedRig.level.getPointer() == reopenedLevel &&
            reopenedRig.animation &&
            reopenedRig.animation->tracks.begin()->second.size() == 2,
        "scene did not round-trip per-column bone keys");
  const auto reopenedMesh = prepareNativeModelGeometry(reopened, 0, 10, false);
  check(reopenedMesh && curve(*reopenedMesh).points == curve(*posed).points &&
            !reopened->getColumn(1)->getLevelColumn()->getAMBones().animation,
        "native bone pose or instance isolation was lost on reopen");
}

void checkVectorAction(const QTemporaryDir &temp) {
  ToonzScene scene;
  auto *sheet = scene.getTopXsheet();
  scene.getProperties()->getOutputProperties()->setFrameRate(24);
  TXshSimpleLevelP level = new TXshSimpleLevel(L"Vector Action Drawing");
  level->setScene(&scene);
  level->setType(PLI_XSHLEVEL);
  level->setPath(TFilePath(temp.filePath("drawing.pli")));
  level->setPalette(new TPalette);

  TVectorImageP source(new TVectorImage);
  source->setPalette(level->getPalette());
  auto *stroke = new TStroke({{0, 0, 1},
                              {5, 0, 1},
                              {10, 0, 1},
                              {10, 5, 1},
                              {10, 10, 1},
                              {5, 10, 1},
                              {0, 10, 1},
                              {0, 5, 1},
                              {0, 0, 1}});
  stroke->setSelfLoop();
  source->addStroke(stroke, false);
  source->findRegions();
  source->fill(TPointD(5, 5), 1);
  const TFrameId fid(1), otherFid(2);
  level->setFrame(fid, source);
  level->setFrame(otherFid, source->clone());

  const TXshCell cell(level.getPointer(), fid);
  for (int row : {0, 1, 13, 25})
    check(sheet->setCell(row, 0, cell), "expose Action drawing");
  check(sheet->setCell(13, 1, cell), "expose shared source in another column");
  check(sheet->setCell(26, 0, TXshCell(level.getPointer(), otherFid)),
        "expose another drawing in the same column");

  auto action = VectorAction::forDrawing(source);
  VectorAction::Offsets offsets;
  for (int i = 0; i < 8; ++i) offsets[{0, i}] = TPointD(40, 20);
  action.setKeys(1, offsets);
  auto decoded =
      std::make_shared<const VectorAction>(VectorAction::read(action.write()));
  check(decoded->matches(source) && decoded->channels == action.channels,
        "vector Action file round-trip lost topology or keys");
  bool rejected = false;
  try {
    VectorAction::read(QByteArray("<ACTIONFILE>"));
  } catch (const TException &) {
    rejected = true;
  }
  check(rejected, "the vector Action reader accepted an A:M Action");

  auto *column = sheet->getColumn(0)->getLevelColumn();
  const TFilePath file(temp.filePath("drawing.vact"));
  column->setVectorAction({level.getPointer(), fid, file, 1, decoded});
  check(column->vectorActionPose(cell, source, 0) == TImageP(source),
        "vector Action changed the pose before its start");
  const TVectorImageP halfway(column->vectorActionPose(cell, source, 13));
  const auto *posedStroke = halfway->getStroke(0);
  check(halfway != source && posedStroke->isSelfLoop() &&
            posedStroke->getControlPoint(0) == TThickPoint(20, 10, 1) &&
            posedStroke->getControlPoint(8) == TThickPoint(20, 10, 1) &&
            source->getStroke(0)->getControlPoint(0) == TThickPoint(0, 0, 1),
        "vector interpolation modified the source, opened the loop or lost "
        "thickness");
  const auto *region = halfway->getRegion(TPointD(25, 15));
  check(region && region->getStyle() == 1, "vector Action lost the fill");
  check(!column->getVectorAction().matches(sheet->getCell(26, 0)),
        "vector Action applied to another drawing of the same level");

  Stage::Player player;
  player.m_sl     = level.getPointer();
  player.m_xsh    = sheet;
  player.m_fid    = fid;
  player.m_column = 0;
  player.m_frame  = 13;
  check(player.image()->getBBox() == halfway->getBBox(),
        "Viewer and vector Action pose disagreed");
  player.m_column = 1;
  check(player.image() == TImageP(source),
        "vector Action leaked to another column");

  auto *fx = column->getLevelColumnFx();
  TRectD bbox;
  check(fx->doGetBBox(13, bbox, TRenderSettings()) &&
            bbox == halfway->getBBox() &&
            fx->getAlias(13, TRenderSettings()) !=
                fx->getAlias(25, TRenderSettings()),
        "vector Action pose was clipped or shared a render cache entry");
  TXshColumnP cloned(column->clone());
  check(cloned->getLevelColumn()->getVectorAction().action == decoded,
        "cloned vector column lost its Action");

  const TFilePath scenePath(temp.filePath("vector-action-sheet.xml"));
  {
    TOStream out(scenePath);
    out << sheet;
  }
  TPersist *persist = nullptr;
  {
    TIStream in(scenePath);
    in >> persist;
  }
  const std::unique_ptr<TPersist> owner(persist);
  auto *restored = dynamic_cast<TXsheet *>(persist);
  check(restored, "vector Action sheet failed to reopen");
  const auto reopened =
      restored->getColumn(0)->getLevelColumn()->getVectorAction();
  check(reopened.matches(restored->getCell(1, 0)) && reopened.path == file &&
            reopened.startRow == 1 &&
            reopened.action->channels == action.channels,
        "vector Action scene snapshot did not restore its drawing, keys or "
        "timing");
}

void checkCurveTransfer() {
  TDoubleParam source(10.0), target(3.0);
  source.enableCycle(true);
  TDoubleKeyframe first(1, 20), last(11, 40);
  first.m_type = last.m_type = TDoubleKeyframe::Linear;
  source.setKeyframe(first);
  source.setKeyframe(last);
  target.setName("Destination");
  target.setValueRange(-50, 50);

  target.copyCurve(source);
  check(target.getName() == "Destination" && target.getDefaultValue() == 3.0 &&
            target.isCycleEnabled() && target.getKeyframeCount() == 2,
        "curve transfer changed destination identity or lost curve data");
  double min, max, step;
  check(target.getValueRange(min, max, step) && min == -50 && max == 50,
        "curve transfer replaced the destination value range");
  nearlyEqual(target.getValue(6), 30);
  source.deleteKeyframe(1);
  check(target.isKeyframe(1), "curve transfer shared mutable keys");
}

void checkPaletteKeyEdits(TPalette *source) {
  TPaletteP palette(source->clone());
  constexpr int style = 2;
  auto keys           = palette->getStyleAnimation(style);
  check(keys.count(0) && keys.count(14), "fixture palette lacks its keys");
  palette->setFrame(7);
  const auto visible = palette->getStyle(style)->getMainColor();
  auto sampled       = palette->sampleStyle(style, 14);
  check(sampled->getMainColor() == keys.at(14).style->getMainColor() &&
            palette->getStyle(style)->getMainColor() == visible &&
            palette->getFrame() == 7,
        "reading an exact palette key changed the live palette");

  auto retimed = keys;
  auto moved   = retimed.extract(14);
  moved.key()  = 7;
  // Keep the key's interpolation and leave the original style untouched.
  auto &keyStyle = moved.mapped().style;
  keyStyle       = TColorStyleP(keyStyle->clone());
  auto color     = keyStyle->getMainColor();
  color.m        = 128;
  keyStyle->setMainColor(color);
  retimed.insert(std::move(moved));
  palette->replaceStyleAnimation(style, retimed, *sampled);
  check(palette->isKeyframe(style, 7) && !palette->isKeyframe(style, 14) &&
            palette->getStyle(style)->getMainColor() == color &&
            palette->getFrame() == 7,
        "retime and alpha edit did not refresh the current palette frame");
  palette->replaceStyleAnimation(style, keys, *sampled);
  check(palette->isKeyframe(style, 14) && !palette->isKeyframe(style, 7) &&
            palette->getStyle(style)->getMainColor() == visible,
        "restoring the palette snapshots did not restore the earlier blend");
}

QByteArray readFile(const QString &path) {
  QFile f(path);
  check(f.open(QIODevice::ReadOnly), "read fixture");
  return f.readAll();
}
// TRasterFx::compute requires a renderer installed on the calling thread,
// including its resource-cache and frame lifetime. Match the swatch renderer.
class NativeRenderSession {
  TRenderer m_renderer;
  unsigned long m_id;
  double m_frame;

public:
  explicit NativeRenderSession(double frame = 0)
      : m_renderer(1), m_id(TRenderer::buildRenderId()), m_frame(frame) {
    m_renderer.enablePrecomputing(false);
    m_renderer.install(m_id);
    m_renderer.declareRenderStart(m_id);
    m_renderer.declareFrameStart(m_frame);
  }
  ~NativeRenderSession() {
    m_renderer.declareFrameEnd(m_frame);
    m_renderer.declareRenderEnd(m_id);
    m_renderer.uninstall();
  }
  NativeRenderSession(const NativeRenderSession &)            = delete;
  NativeRenderSession &operator=(const NativeRenderSession &) = delete;
};
}  // namespace
int main(int argc, char **argv) {
  QGuiApplication app(argc, argv);
  TThread::init();
  TRenderer::initialize();
  try {
    QTemporaryDir temp;
    check(temp.isValid(), "temporary directory");
    checkPaletteOpacity(temp);
    checkNativeBones(temp);
    const QString source =
        temp.path() + QString::fromUtf8("/model-\xc3\xa9.001.MDL");
    {
      QFile f(source);
      check(f.open(QIODevice::WriteOnly), "write fixture");
      check(f.write(amtest::source.data(), qint64(amtest::source.size())) ==
                qint64(amtest::source.size()),
            "write complete fixture");
    }
    check(TFileType::getInfo(TFilePath(source)) == TFileType::AM_MODEL_LEVEL,
          "MDL is not a native model resource");
    check(!TFileType::isViewable(TFileType::getInfo(TFilePath(source))),
          "model incorrectly routed to an image reader");
    check(TFilePath(source).getLevelNameW() ==
              TFilePath(source).withoutParentDir().getWideString(),
          "numbered model filename collapsed into an image sequence");
    const QList<QUrl> modelDrop{QUrl::fromLocalFile(source)};
    check(isResource(source) && acceptResourceDrop(modelDrop) &&
              acceptResourceOrFolderDrop(modelDrop),
          "native model rejected by drag-and-drop resource checks");
    const QList<QUrl> mixedDrop{
        QUrl::fromLocalFile(source),
        QUrl::fromLocalFile(temp.path() + "/scene.tnz")};
    check(acceptResourceDrop(mixedDrop), "mixed resource drop rejected");
    check(!acceptResourceDrop({QUrl::fromLocalFile(temp.path() + "/bad.xyz")}),
          "unsupported file accepted as a model resource");
    ToonzScene scene;
    scene.setScenePath(TFilePath(temp.path() + "/scene.tnz"));
    TXshLevel *loaded = scene.loadLevel(TFilePath(source));
    check(loaded, "scene loader did not recognize the model");
    auto *level = loaded->getAMLevel();
    check(level && !level->getSimpleLevel(),
          "model masquerades as an image level");
    check(level->getType() == AM_XSHLEVEL && level->getFrameCount() == 1,
          "model level type/exposure");
    check(level->document() && level->document()->source == amtest::source,
          "source not retained");
    check(scene.decodeFilePath(level->getPath()) == TFilePath(source),
          "scene loader changed the physical model path");
    auto *palette = level->getPalette();
    check(palette->getStyleCount() == 3 &&
              palette->getStyle(2)->getName() == L"Red" &&
              palette->getStyle(2)->getMainColor() == TPixel32::Red,
          "A:M group did not initialize a named surface style");
    const auto originalMesh = level->mesh();
    palette->getStyle(2)->setMainColor(TPixel32::Blue);
    check(
        level->updatePaletteColors() &&
            level->renderMesh()->triangles[0].color == otam::Color{{0, 0, 1}} &&
            level->mesh() == originalMesh &&
            originalMesh->triangles[0].color == otam::Color{{1, 0, 0}},
        "palette edit did not produce an independent colored snapshot");
    const int castCount   = scene.getLevelSet()->getLevelCount();
    const QString invalid = temp.path() + "/invalid.mdl";
    {
      QFile f(invalid);
      check(f.open(QIODevice::WriteOnly), "write invalid fixture");
      f.write("not an Animation:Master model");
    }
    for (const auto &path : {invalid, temp.path() + "/missing.mdl"}) {
      bool failed = false;
      try {
        scene.loadLevel(TFilePath(path));
      } catch (const TException &) {
        failed = true;
      }
      check(failed, "invalid or missing model load did not report an error");
      check(scene.getLevelSet()->getLevelCount() == castCount,
            "failed model load left a phantom Scene Cast resource");
    }
    {
      auto mixed = QByteArray::fromStdString(amtest::source);
      mixed.replace("262145 1 3 2 . .", "262145 1 3 2 . 0 0 1.02");
      QFile original(temp.filePath("mixed.MDL"));
      check(original.open(QIODevice::WriteOnly) &&
                original.write(mixed) == mixed.size(),
            "write mixed tangent fixture");
      original.close();

      bool offered = false;
      QFile repaired(temp.filePath("mixed_repaired.mdl"));
      try {
        scene.loadLevel(TFilePath(original.fileName()));
      } catch (const AMModelRepairNeeded &e) {
        offered = true;
        check(e.repair.count == 1 && e.repair.firstPoint == 3 &&
                  scene.getLevelSet()->getLevelCount() == castCount,
              "repairable model was added to the cast or misdiagnosed");
        check(original.open(QIODevice::ReadOnly) && original.readAll() == mixed,
              "checking the model changed the original source");
        const auto size = qint64(e.repair.source.size());
        check(repaired.open(QIODevice::WriteOnly) &&
                  repaired.write(e.repair.source.data(), size) == size,
              "write repaired fixture");
        repaired.close();
      }
      check(offered, "scene loader did not expose the repair proposal");
      ToonzScene repairScene;
      repairScene.setScenePath(scene.getScenePath());
      auto *copy = repairScene.loadLevel(TFilePath(repaired.fileName()));
      check(copy && copy->getAMLevel() && copy->getAMLevel()->mesh() &&
                repairScene.decodeFilePath(copy->getPath()) ==
                    TFilePath(repaired.fileName()),
            "repaired copy did not load as a separate model source");
    }
    auto sourceMesh = level->mesh();
    auto *xsheet    = scene.getXsheet();
    check(xsheet->setCell(0, 0, TXshCell(level, TFrameId(1))), "expose model");
    check(xsheet->setCell(0, 1, TXshCell(level, TFrameId(1))),
          "expose second model instance");
    auto *first  = xsheet->getStageObject(TStageObjectId::ColumnId(0));
    auto *second = xsheet->getStageObject(TStageObjectId::ColumnId(1));
    check(first->isAMTransformEnabled() && second->isAMTransformEnabled(),
          "model capability not enabled");
    first->getParam(TStageObject::T_RotationX)->setValue(0, 90);
    first->getParam(TStageObject::T_RotationX)->setValue(10, 180);
    first->getParam(TStageObject::T_ScaleZ)->setValue(0, 2);
    first->setKeyframeWithoutUndo(0);
    check(first->isFullKeyframe(0), "AM global key omitted a channel");
    check(first->getParam(TStageObject::T_CenterZ)->isKeyframe(0),
          "pivot missing from global key");
    nearlyEqual(second->getParam(TStageObject::T_RotationX)->getValue(0), 0);
    const auto a = prepareAMLevelGeometry(xsheet, 0, 0, false);
    const auto b = prepareAMLevelGeometry(xsheet, 1, 0, false);
    check(a && b && a->triangles.size() == b->triangles.size(),
          "native viewer geometry missing");
    const double units  = Stage::inch / 2.54;
    const auto original = sourceMesh->triangles[0].vertices[0];
    const auto rotated  = a->triangles[0].vertices[0];
    nearlyEqual(rotated[0], original[0] * units);
    nearlyEqual(rotated[1], 0);
    nearlyEqual(rotated[2], original[1] * units);
    check(level->mesh() == sourceMesh,
          "instance animation modified shared geometry");
    const auto savedKey = first->getKeyframe(0);
    first->removeKeyframeWithoutUndo(0);
    check(!first->getParam(TStageObject::T_RotationX)->isKeyframe(0),
          "key deletion omitted Rx");
    first->setKeyframeWithoutUndo(0, savedKey);
    nearlyEqual(first->getParam(TStageObject::T_RotationX)->getValue(0), 90);
    // Existing 2D levels retain their planar behavior and global key contents.
    TXshSimpleLevelP drawing = new TXshSimpleLevel;
    drawing->setType(PLI_XSHLEVEL);
    check(xsheet->setCell(0, 2, TXshCell(drawing.getPointer(), TFrameId(1))),
          "expose drawing");
    check(!xsheet->setCell(1, 2, TXshCell(level, TFrameId(1))),
          "mixed 2D/model column accepted");
    auto *legacy = xsheet->getStageObject(TStageObjectId::ColumnId(2));
    check(!legacy->isAMTransformEnabled(),
          "ordinary drawing gained spatial transforms");
    const TPointD old = legacy->getPlacement(0) * TPointD(1, 2);
    legacy->getParam(TStageObject::T_RotationX)->setValue(0, 67);
    const TPointD unchanged = legacy->getPlacement(0) * TPointD(1, 2);
    nearlyEqual(old.x, unchanged.x);
    nearlyEqual(old.y, unchanged.y);
    legacy->getParam(TStageObject::T_RotationX)->deleteKeyframe(0);
    legacy->setKeyframeWithoutUndo(0);
    check(!legacy->getParam(TStageObject::T_RotationX)->isKeyframe(0),
          "ordinary global key added AM channels");
    const auto glbPath = temp.filePath("model.001.GLB");
    {
      QFile file(glbPath);
      const auto bytes = triangleGlb();
      check(file.open(QIODevice::WriteOnly), "write GLB fixture");
      check(file.write(reinterpret_cast<const char *>(bytes.data()),
                       qint64(bytes.size())) == qint64(bytes.size()),
            "write complete GLB fixture");
    }
    check(
        TFileType::getInfo(TFilePath(glbPath)) == TFileType::GLB_MODEL_LEVEL &&
            isResource(glbPath),
        "GLB is not recognized as a native resource");
    auto *loadedGlb = scene.loadLevel(TFilePath(glbPath));
    auto *glb       = loadedGlb ? loadedGlb->getGlbLevel() : nullptr;
    check(glb && glb->asset() && glb->getType() == GLB_XSHLEVEL &&
              !glb->getAMLevel() && !glb->getSimpleLevel() &&
              glb->getFrameCount() == 1,
          "GLB did not load as a distinct native level");
    check(
        xsheet->setCell(0, 3, TXshCell(glb, TFrameId(1))) &&
            !xsheet->setCell(1, 3, TXshCell(level, TFrameId(1))) &&
            !xsheet->setCell(1, 3, TXshCell(drawing.getPointer(), TFrameId(1))),
        "GLB column exposure or type isolation failed");
    auto *glbObject = xsheet->getStageObject(TStageObjectId::ColumnId(3));
    check(glbObject->is3DTransformEnabled(), "GLB spatial channels missing");
    checkModelDrawOrder(scene);
    const auto glbBase = prepareNativeModelGeometry(xsheet, 3, 0, false);
    check(glbBase && !glbBase->triangles.empty() &&
              !prepareAMLevelGeometry(xsheet, 3, 0, false),
          "GLB render geometry failed or was classified as A:M");
    const auto glbSource = nativeModelSource(xsheet, 3, 0, true, true);
    check(glbSource.glb == glb->geometry() && !glbSource.am,
          "Viewer copied the GLB into a new mesh before checking for reuse");
    glbObject->getParam(TStageObject::T_RotationY)->setValue(0, 35);
    glbObject->setKeyframeWithoutUndo(0);
    const auto glbMoved = prepareNativeModelGeometry(xsheet, 3, 0, false);
    check(nativeModelSource(xsheet, 3, 0, true, true).placement !=
              glbSource.placement,
          "Viewer did not notice a same-frame GLB rotation");
    check(glbMoved &&
              glbMoved->triangles[0].vertices != glbBase->triangles[0].vertices,
          "GLB stage rotation did not reach render geometry");
    const auto editable = level->editableModel();
    check(bool(editable), "model has no editable snapshot");
    const auto &head     = editable->points[1];
    const auto &attached = editable->points[2];
    const auto revision  = level->revision();
    const TXshAMLevel::PointGroups selectionGroups{
        {L"Face \u03b1", {head.id, editable->points[0].id}}};
    const auto groupMesh = level->mesh();
    check(level->setPointGroups(selectionGroups, revision) &&
              level->pointGroups() == selectionGroups &&
              level->mesh() == groupMesh,
          "point groups changed geometry or lost membership");
    check(
        !level->setPointGroups(selectionGroups, "wrong source") &&
            !level->setPointGroups({{L"Bad", {attached.id}}}, revision) &&
            !level->setPointGroups({{L"Bad", {head.id, head.id}}}, revision) &&
            !level->setPointGroups({{L"Bad", {-1}}}, revision) &&
            level->pointGroups() == selectionGroups,
        "invalid point group update was not atomic");
    check(level->setPointGroups({}, revision) && level->pointGroups().empty() &&
              level->setPointGroups(selectionGroups, revision),
          "point group snapshot restoration failed");
    const TXshAMLevel::PointValue before{head.position, head.bias};
    auto moved        = before;
    moved.position[2] = 0.1234567891234567;
    const TXshAMLevel::PointValue shaped{attached.position,
                                         {{0, 0, 1, 15, 25, 2}}};
    const auto &otherHead = editable->points[0];
    const TXshAMLevel::PointValue otherBefore{otherHead.position,
                                              otherHead.bias};
    auto otherMoved        = otherBefore;
    otherMoved.position[2] = moved.position[2];
    auto invalidAttached   = shaped;
    invalidAttached.position[0] += 1;
    const TXshAMLevel::PointValues moves{{head.id, moved},
                                         {otherHead.id, otherMoved}};
    check(
        !level->setControlPoints(moves, "different source") &&
            !level->setControlPoints({{head.id, moved}, {head.id, before}},
                                     revision) &&
            !level->setControlPoints({{head.id, moved}, {-1, otherMoved}},
                                     revision) &&
            !level->setControlPoints(
                {{head.id, moved}, {attached.id, invalidAttached}}, revision) &&
            level->editableModel() == editable && level->mesh() == sourceMesh,
        "a rejected point batch changed the published model or mesh");
    check(level->setControlPoints(moves, revision),
          "batch movement of two position owners failed");
    const auto batchModel = level->editableModel();
    const auto batchMesh  = level->mesh();
    check(batchModel->points[0].position == otherMoved.position &&
              batchModel->points[1].position == moved.position &&
              batchMesh != sourceMesh &&
              level->renderMesh()->triangles[0].color == otam::Color{{0, 0, 1}},
          "point batch did not publish both moves with the model palette");
    check(!level->setControlPoints(moves, revision) &&
              level->editableModel() == batchModel &&
              level->mesh() == batchMesh,
          "point batch rebuilt the model or mesh on a no-op");
    check(level->setControlPoints(
              {{head.id, before}, {otherHead.id, otherBefore}}, revision) &&
              level->editableModel()->points[0].position ==
                  otherBefore.position &&
              level->editableModel()->points[1].position == before.position,
          "restoring both points in a batch failed");
    check(!level->setControlPoint(head.id, moved, "different source"),
          "point edit accepted the wrong source revision");
    check(level->setControlPoint(head.id, moved, revision) &&
              level->setControlPoint(attached.id, shaped, revision),
          "point move or occurrence bias was rejected");
    check(
        level->mesh() != sourceMesh &&
            level->renderMesh()->triangles[0].color == otam::Color{{0, 0, 1}} &&
            level->document()->models.front().points[1].position ==
                before.position,
        "point edit lost the palette or mutated the immutable source");
    check(level->setControlPoint(head.id, before, revision) &&
              level->editableModel()->points[1].position == before.position &&
              level->setControlPoint(head.id, moved, revision),
          "restoring and replaying a point move did not rebuild the mesh");

    // An action belongs to an instance column, while its offsets compose
    // with the shared, edited model. Fractional renders use scene time.
    scene.getProperties()->getOutputProperties()->setFrameRate(20);
    constexpr int actionColumn = 4;
    for (int row = 0; row <= 25; ++row)
      check(xsheet->setCell(row, actionColumn, TXshCell(level, TFrameId(1))),
            "hold action model exposure");
    auto *animatedColumn = xsheet->getColumn(actionColumn)->getLevelColumn();
    auto action          = std::make_shared<otam::Action>();
    action->defaultModel = "Regression";
    otam::setPositionKey(*action, *level->editableModel(), head.id, 0,
                         {{0, 0, 0}});
    otam::setPositionKey(*action, *level->editableModel(), head.id, 1,
                         {{2, 0, 0}});
    const TFilePath actPath(temp.filePath("missing-action.act"));
    const AMActionBinding binding{TXshLevelP(level), actPath, 1, action};
    animatedColumn->setAMAction(binding);
    const double sample   = 13.5;
    const auto actionPose = amModelAt(xsheet, actionColumn, sample);
    check(actionPose && actionPose != level->editableModel(),
          "action pose did not evaluate");
    nearlyEqual(actionPose->points[1].position[0],
                moved.position[0] + (sample - 1) * 2 / 20);
    nearlyEqual(actionPose->points[1].position[2], moved.position[2]);
    check(amModelAt(xsheet, actionColumn, 0) == level->editableModel() &&
              amModelAt(xsheet, 1, 0) == level->editableModel() &&
              !amModelAt(xsheet, actionColumn, 26),
          "action leaked before its start, to another instance, or to an empty "
          "cell");
    const auto actionMesh =
        prepareNativeModelGeometry(xsheet, actionColumn, sample, false);
    check(
        actionMesh && actionMesh->triangles[0].color == otam::Color{{0, 0, 1}},
        "action mesh lost the model palette");
    const TRasterFxP startFx(
        makeNativeModelRenderFx(xsheet, actionColumn, 1, false));
    const TRasterFxP sampleFx(
        makeNativeModelRenderFx(xsheet, actionColumn, sample, false));
    check(startFx->getAlias(1, TRenderSettings()) !=
              sampleFx->getAlias(sample, TRenderSettings()),
          "different action poses share a render cache identity");
    auto editedAction = std::make_shared<otam::Action>(*action);
    otam::setPositionKey(*editedAction, *level->editableModel(), head.id, 1,
                         {{4, 0, 0}});
    auto editedBinding   = binding;
    editedBinding.action = editedAction;
    animatedColumn->setAMAction(editedBinding);
    const auto editedPose = amModelAt(xsheet, actionColumn, sample);
    check(editedPose && editedPose != actionPose,
          "same-frame key edit did not refresh the evaluated pose");
    nearlyEqual(editedPose->points[1].position[0],
                moved.position[0] + (sample - 1) * 4 / 20);
    nearlyEqual(actionPose->points[1].position[0],
                moved.position[0] + (sample - 1) * 2 / 20);
    animatedColumn->setAMAction(binding);
    const TXshColumnP duplicate(animatedColumn->clone());
    auto *duplicateLevelColumn = duplicate->getLevelColumn();
    check(duplicateLevelColumn->getAMAction().action == action,
          "column clone lost the action");
    duplicateLevelColumn->setAMAction({});
    check(animatedColumn->getAMAction().action == action,
          "detaching a cloned action changed the original column");
    const TXshAMLevelP differentLevel(new TXshAMLevel(L"Other model"));
    auto wrongBinding  = binding;
    wrongBinding.level = differentLevel.getPointer();
    animatedColumn->setAMAction(wrongBinding);
    check(amModelAt(xsheet, actionColumn, sample) == level->editableModel(),
          "action was applied to an unbound model level");
    auto incompatible = std::make_shared<otam::Action>(*action);
    incompatible->channels.at(head.id).reference = 99999;
    auto staleBinding                            = binding;
    staleBinding.action                          = incompatible;
    animatedColumn->setAMAction(staleBinding);
    check(amModelAt(xsheet, actionColumn, sample) == level->editableModel() &&
              prepareNativeModelGeometry(xsheet, actionColumn, sample, false)
                      ->warnings.back()
                      .find("A:M action skipped") != std::string::npos,
          "incompatible action did not safely restore the base pose");
    animatedColumn->setAMAction(binding);

    // The A:M column hosts an ordinary Plastic skeleton. Its Action offsets
    // are evaluated first and the resulting native splines and patches are
    // posed.
    auto *rigObject =
        xsheet->getStageObject(TStageObjectId::ColumnId(actionColumn));
    const auto beforeRig =
        prepareNativeModelGeometry(xsheet, actionColumn, sample, false);
    const PlasticSkeletonP skeleton(new PlasticSkeleton);
    const int root = skeleton->addVertex(PlasticSkeletonVertex(TPointD()), -1);
    const int bone =
        skeleton->addVertex(PlasticSkeletonVertex(TPointD(100, 0)), root);
    const PlasticSkeletonDeformationP rig(new PlasticSkeletonDeformation);
    rig->attach(1, skeleton.getPointer());
    rig->skeletonIdsParam()->setDefaultValue(1);
    const auto angle = rig->vertexDeformation(1, bone)->m_params[SkVD::ANGLE];
    angle->setKeyframe(TDoubleKeyframe(0, 0));
    angle->setKeyframe(TDoubleKeyframe(sample, 60));
    rigObject->setPlasticSkeletonDeformation(rig);
    const auto rigged =
        prepareNativeModelGeometry(xsheet, actionColumn, sample, false);
    const auto rigRest =
        prepareNativeModelGeometry(xsheet, actionColumn, sample, false, false);
    check(rigged && rigRest &&
              rigged->triangles.front().vertices !=
                  beforeRig->triangles.front().vertices &&
              rigged->triangles.front().color ==
                  beforeRig->triangles.front().color &&
              rigged->splines.front().curves.front().points !=
                  beforeRig->splines.front().curves.front().points &&
              rigRest->triangles.front().vertices ==
                  beforeRig->triangles.front().vertices &&
              amModelAt(xsheet, actionColumn, sample)->points[1].position ==
                  actionPose->points[1].position,
          "Plastic did not pose native geometry without altering the Action");
    TRasterFxP riggedFx(
        makeNativeModelRenderFx(xsheet, actionColumn, sample, false));
    check(riggedFx->getAlias(sample, TRenderSettings()) !=
              sampleFx->getAlias(sample, TRenderSettings()),
          "Plastic pose shared the unrigged render cache identity");

    // The scene header supplies the version used by the Plastic rig reader.
    const TFilePath serialized = scene.getScenePath();
    scene.save(serialized, nullptr, false);
    ToonzScene restoredScene;
    restoredScene.loadTnzFile(serialized);
    auto *restored      = restoredScene.getXsheet();
    auto *restoredLevel = restored->getCell(0, 0).m_level->getAMLevel();
    check(restoredLevel, "native level persistence registration failed");
    check(restored->getCell(0, 1).m_level.getPointer() == restoredLevel,
          "shared level identity lost");
    restoredLevel->load();
    check(restoredLevel->pointGroups() == selectionGroups,
          "scene lost named point selection groups");
    check(restoredLevel->getPalette()->getStyle(2)->getName() == L"Red" &&
              restoredLevel->renderMesh()->triangles[0].color ==
                  otam::Color{{0, 0, 1}},
          "A:M palette override was lost on reopen");
    const auto reopened = restoredLevel->editableModel();
    check(reopened && reopened->points[1].position == moved.position &&
              reopened->points[2].bias == shaped.bias,
          "control point edits lost precision or were omitted on reopen");
    const auto reopenedAction =
        restored->getColumn(actionColumn)->getLevelColumn()->getAMAction();
    const auto reopenedPose = amModelAt(restored, actionColumn, sample);
    check(
        reopenedAction.level.getPointer() == restoredLevel &&
            reopenedAction.path == actPath && reopenedAction.startRow == 1 &&
            reopenedPose &&
            reopenedPose->points[1].position == actionPose->points[1].position,
        "action attachment or working copy was lost on scene reopen");
    const auto reopenedRig =
        prepareNativeModelGeometry(restored, actionColumn, sample, false);
    check(reopenedRig && reopenedRig->triangles.front().vertices ==
                             rigged->triangles.front().vertices,
          "native Plastic pose was lost on reopen");
    check(!restored->getStageObject(TStageObjectId::ColumnId(actionColumn))
               ->getPlasticSkeletonDeformation()
               ->isSpatial(),
          "a saved planar rig was unexpectedly upgraded on load");

    // Upgrade the same rig and verify that its existing planar pose survives
    // before adding depth or twist.
    rig->enableSpatial();
    const auto upgraded =
        prepareNativeModelGeometry(xsheet, actionColumn, sample, false);
    for (int corner = 0; corner < 3; ++corner)
      for (int axis = 0; axis < 3; ++axis)
        nearlyEqual(upgraded->triangles.front().vertices[corner][axis],
                    rigged->triangles.front().vertices[corner][axis]);

    PlasticSkeletonVertex tip(TPointD(200, 0));
    tip.m_depth            = 50;
    const int child        = skeleton->addVertex(tip, bone);
    const auto rootDeform  = rig->vertexDeformation(1, root);
    const auto jointDeform = rig->vertexDeformation(1, bone);
    const auto set = [&](SkVD *vertex, SkVD::Params channel, double value) {
      vertex->m_params[channel]->setKeyframe(TDoubleKeyframe(0, 0));
      vertex->m_params[channel]->setKeyframe(TDoubleKeyframe(sample, value));
    };
    set(rootDeform, SkVD::ROOT_X, 10);
    set(rootDeform, SkVD::ROOT_Z, 30);
    set(jointDeform, SkVD::ANGLE, 0);
    // Preserve the earlier length when the stretch edit adds a later key.
    set(jointDeform, SkVD::DISTANCE, 0);
    set(jointDeform, SkVD::ELEVATION, 90);
    set(jointDeform, SkVD::TWIST, 90);

    PlasticSkeleton pose;
    rig->storeSpatialSkeleton(1, sample, pose);
    const auto childPosition = pose.vertex(child).position3D();
    nearlyEqual(childPosition.x, 10);
    nearlyEqual(childPosition.y, -50);
    nearlyEqual(childPosition.z, 230);
    rig->storeSpatialSkeleton(1, sample / 2, pose);
    nearlyEqual(pose.vertex(root).m_depth, 15);
    rig->updateSpatialPosition(1, sample + 1, bone, {10, 150, 30}, true);
    rig->storeSpatialSkeleton(1, sample + 1, pose);
    nearlyEqual(pose.vertex(bone).P().y, 100);
    nearlyEqual(pose.vertex(bone).m_depth, 30);
    rig->updateSpatialPosition(1, sample + 2, bone, {30, 40, 80}, false);
    rig->storeSpatialSkeleton(1, sample + 2, pose);
    nearlyEqual(pose.vertex(bone).P().x, 30);
    nearlyEqual(pose.vertex(bone).P().y, 40);
    nearlyEqual(pose.vertex(bone).m_depth, 80);

    const auto spatial =
        prepareNativeModelGeometry(xsheet, actionColumn, sample, false);
    check(spatial->splines.front().curves.front().points !=
              beforeRig->splines.front().curves.front().points,
          "spatial Plastic failed to pose the native spline render path");
    scene.save(serialized, nullptr, false);
    ToonzScene spatialScene;
    spatialScene.loadTnzFile(serialized);
    auto *spatialSheet = spatialScene.getXsheet();
    spatialSheet->getCell(0, actionColumn).m_level->getAMLevel()->load();
    const auto reloaded =
        spatialSheet->getStageObject(TStageObjectId::ColumnId(actionColumn))
            ->getPlasticSkeletonDeformation();
    check(reloaded->isSpatial() &&
              reloaded->skeleton(1)->vertex(child).m_depth == 50,
          "spatial rig or rest depth was lost on scene reopen");
    reloaded->storeSpatialSkeleton(1, sample, pose);
    const auto reopenedChild = pose.vertex(child).position3D();
    nearlyEqual(reopenedChild.x, childPosition.x, "reopened child X changed");
    nearlyEqual(reopenedChild.y, childPosition.y, "reopened child Y changed");
    nearlyEqual(reopenedChild.z, childPosition.z, "reopened child Z changed");
    reloaded->storeSpatialSkeleton(1, sample + 2, pose);
    // The scene stream rounds non-integral keys to six significant digits.
    check(tdistance2(pose.vertex(bone).position3D(), T3DPointD(30, 40, 80)) <
              1e-7,
          "the later stretch pose changed on scene reopen");
    const auto reopenedSpatial =
        prepareNativeModelGeometry(spatialSheet, actionColumn, sample, false);
    check(bool(reopenedSpatial), "reopened spatial rig has no render geometry");
    for (int corner = 0; corner < 3; ++corner)
      for (int axis = 0; axis < 3; ++axis)
        nearlyEqual(reopenedSpatial->triangles.front().vertices[corner][axis],
                    spatial->triangles.front().vertices[corner][axis],
                    "reopened spatial rig changed rendered geometry");

    rigObject->setPlasticSkeletonDeformation(PlasticSkeletonDeformationP());
    check(
        prepareAMLevelGeometry(restored, 0, 0, false)->triangles[0].vertices ==
            prepareAMLevelGeometry(xsheet, 0, 0, false)->triangles[0].vertices,
        "reopened point edits produced different placed geometry");
    auto renamed = amtest::source;
    renamed.replace(renamed.find("Name=Red"), 8, "Name=Coat");
    {
      QFile file(source);
      check(file.open(QIODevice::WriteOnly), "write renamed group fixture");
      check(file.write(renamed.data(), qint64(renamed.size())) ==
                qint64(renamed.size()),
            "write complete renamed fixture");
    }
    restoredLevel->load();
    check(restoredLevel->pointGroups().empty(),
          "stale point groups rebound to a changed source");
    check(!restoredLevel->editableModel() && restoredLevel->mesh(),
          "edits were applied to an externally modified source");
    check(restoredLevel->getPalette()->getStyle(2)->getName() == L"Coat" &&
              restoredLevel->renderMesh()->triangles[0].color ==
                  otam::Color{{0, 0, 1}},
          "refresh did not update group name or preserve color edit");
    restoredLevel->getPalette()->getStyle(2)->setMainColor(
        restoredLevel->sourceStyleColors().at(2));
    check(restoredLevel->updatePaletteColors() &&
              restoredLevel->renderMesh()->triangles[0].color ==
                  otam::Color{{1, 0, 0}},
          "source color was not restored");
    {
      QFile file(source);
      check(file.open(QIODevice::WriteOnly), "restore original fixture");
      check(file.write(amtest::source.data(), qint64(amtest::source.size())) ==
                qint64(amtest::source.size()),
            "restore complete original fixture");
    }
    auto *restoredObject =
        restored->getStageObject(TStageObjectId::ColumnId(0));
    check(restoredObject->isAMTransformEnabled(),
          "spatial capability lost on reopen");
    nearlyEqual(
        restoredObject->getParam(TStageObject::T_RotationX)->getValue(0), 90);
    nearlyEqual(
        restoredObject->getParam(TStageObject::T_RotationX)->getValue(10), 180);
    check(!restored->getStageObject(TStageObjectId::ColumnId(2))
               ->isAMTransformEnabled(),
          "2D level changed on reopen");
    auto *restoredGlb = restored->getCell(0, 3).m_level->getGlbLevel();
    check(restoredGlb && !restoredGlb->getAMLevel(), "GLB type lost on reopen");
    restoredGlb->load();
    check(bool(restoredGlb->asset()), "GLB source did not reload");
    nearlyEqual(restored->getStageObject(TStageObjectId::ColumnId(3))
                    ->getParam(TStageObject::T_RotationY)
                    ->getValue(0),
                35);
    // The same evaluated mesh drives the final raster adapter (opaque static
    // subset).
    auto projected = prepareAMLevelGeometry(xsheet, 1, 0, true);
    TRasterFxP fx(makeAMLevelRenderFx(projected));
    TRaster32P raster(128, 128);
    TTile tile(raster, TPointD(-64, -64));
    TRenderSettings settings;
    {
      NativeRenderSession renderSession;
      fx->compute(tile, 0, settings);
    }
    check(raster->pixels(64)[64] == TPixel32::Blue,
          "model final-render adapter did not use the palette color");
    TRasterFxP glbFx(makeNativeModelRenderFx(xsheet, 3, 0, false));
    raster->clear();
    {
      NativeRenderSession renderSession;
      glbFx->compute(tile, 0, settings);
    }
    check(raster->pixels(64)[64].m > 0, "GLB render snapshot did not draw");
    // Hold drawing 1 while palette style 2 changes on Xsheet rows.
    const TPixel32 orange(255, 154, 31, 255);
    for (const auto &[row, color] : {std::pair<int, TPixel32>{0, TPixel32::Red},
                                     {14, orange},
                                     {35, TPixel32::Red}}) {
      palette->getStyle(2)->setMainColor(color);
      palette->setKeyframe(2, row);
    }
    checkCurveTransfer();
    checkPaletteKeyEdits(palette);
    palette->setFrame(14);
    check(level->updatePaletteColors(),
          "palette keys did not refresh the model");
    for (int row = 1; row <= 35; ++row)
      check(xsheet->setCell(row, 1, TXshCell(level, TFrameId(1))),
            "hold native model exposure");

    const auto orangeGeometry =
        prepareNativeModelGeometry(xsheet, 1, 14, false);
    const auto orangeActionGeometry =
        prepareNativeModelGeometry(xsheet, actionColumn, 14, false);
    const auto redGeometry   = prepareNativeModelGeometry(xsheet, 1, 0, false);
    const auto tweenGeometry = prepareNativeModelGeometry(xsheet, 1, 7, false);
    const auto endGeometry   = prepareNativeModelGeometry(xsheet, 1, 35, false);
    palette->setFrame(7);
    const auto tween = palette->getStyle(2)->getMainColor();
    check(orangeGeometry->triangles[0].color ==
                  otam::Color{{1, orange.g / 255.f, orange.b / 255.f}} &&
              orangeActionGeometry->triangles[0].color ==
                  orangeGeometry->triangles[0].color &&
              redGeometry->triangles[0].color == otam::Color{{1, 0, 0}} &&
              tweenGeometry->triangles[0].color ==
                  otam::Color{{1, tween.g / 255.f, tween.b / 255.f}} &&
              endGeometry->triangles[0].color == otam::Color{{1, 0, 0}},
          "held model did not use the keyed and interpolated palette colors");

    TRasterFxP orangeFx(makeNativeModelRenderFx(xsheet, 1, 14, false));
    TRasterFxP redFx(makeNativeModelRenderFx(xsheet, 1, 0, false));
    check(orangeFx->getAlias(14, settings) != redFx->getAlias(0, settings),
          "keyed palette colors share a render cache identity");
    check(palette->getFrame() == 7 &&
              palette->getStyle(2)->getMainColor() == tween,
          "out-of-order render requests changed the editable palette");
    raster->clear();
    settings.m_flatRender = true;
    {
      NativeRenderSession renderSession(14);
      orangeFx->compute(tile, 14, settings);
    }
    check(raster->pixels(64)[64] == orange,
          "final render lost the keyed A:M palette color");

    const TFilePath animatedPath(temp.path() + "/animated-palette.tnz");
    {
      TOStream out(animatedPath);
      out << level;
    }
    TPersist *animated = nullptr;
    {
      TIStream in(animatedPath);
      in >> animated;
    }
    std::unique_ptr<TPersist> animatedOwner(animated);
    auto *animatedLevel = dynamic_cast<TXshAMLevel *>(animated);
    check(animatedLevel, "animated A:M level did not reopen");
    animatedLevel->setScene(&scene);
    animatedLevel->load();
    check(animatedLevel->getPalette()->getKeyframeCount(2) == 3 &&
              animatedLevel->renderMesh(14)->triangles[0].color ==
                  orangeGeometry->triangles[0].color,
          "A:M palette keys were lost on reopen");

    level->save();
    check(readFile(source).toStdString() == amtest::source,
          "source rewritten by save");
    restoredLevel->load();
    check(restoredLevel->editableModel() &&
              restoredLevel->editableModel()->points[1].position ==
                  moved.position,
          "restoring the source did not recover suspended edits");
    check(restoredLevel->pointGroups() == selectionGroups,
          "restoring source did not recover point groups");
    const auto meshBeforeSaveAs = level->mesh();
    // Preserve physical references and loaded snapshots during Save As.
    level->setPath(
        TFilePath("$scenefolder") + TFilePath(source).withoutParentDir(), true);
    const auto originalPath = scene.decodeFilePath(level->getPath());
    {
      SceneResources resources(&scene, nullptr);
      QDir().mkpath(temp.path() + "/other");
      scene.setScenePath(TFilePath(temp.path() + "/other/new.tnz"));
      resources.updatePaths();
      resources.commit();
    }
    check(scene.decodeFilePath(level->getPath()) == originalPath,
          "Save As changed physical source");
    check(level->mesh() == meshBeforeSaveAs,
          "path recoding discarded cached mesh");
    // Failed reload must not silently retain the last valid displayed model.
    level->setPath(TFilePath(temp.path() + "/absent.mdl"));
    try {
      level->load();
    } catch (...) {
    }
    check(!level->mesh() && !level->error().empty(),
          "missing model appears successfully loaded");
    checkVectorAction(temp);
    std::cout << "A:M native level, exposure, per-instance transforms, keys, "
                 "persistence, 2D isolation, raster and Save As passed\n";
    return 0;
  } catch (const TException &e) {
    std::wcerr << e.getMessage() << '\n';
    return 1;
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
