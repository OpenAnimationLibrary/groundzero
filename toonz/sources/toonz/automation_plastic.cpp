#include "automation.h"
#include "automation_plastic.h"

#include "ext/meshbuilder.h"
#include "ext/meshutils.h"
#include "ext/plasticskeleton.h"
#include "ext/plasticskeletondeformation.h"
#include "tdoubleparam.h"
#include "tmeshimage.h"
#include "trasterimage.h"
#include "trenderer.h"
#include "toonz/levelproperties.h"
#include "toonz/movierenderer.h"
#include "toonz/scenefx.h"
#include "toonz/sceneproperties.h"
#include "toonz/stage.h"
#include "toonz/tcamera.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/txsheet.h"
#include "toonz/txshcell.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshmeshcolumn.h"
#include "toonz/txshsimplelevel.h"
#include "toutputproperties.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QImage>
#include <QUuid>

#include <set>

namespace GroundzeroAutomation {
namespace {

// ---------------------------------------------------------------------------
// The Plastic render check (PA-2).

constexpr int kCheckSide        = 64;
constexpr int kCheckTextureSide = 32;
constexpr qint64 kCheckDeadline = 20000;

struct CheckListener final : public MovieRenderer::Listener {
  bool finished = false;
  int failed    = 0;
  bool onFrameCompleted(int) override { return true; }
  bool onFrameFailed(int, TException&) override { return ++failed, true; }
  void onSequenceCompleted(const TFilePath&) override {}
  void onSequenceFinished(const TFilePath&, MovieRenderer::CompletionStatus,
                          const std::wstring&) override {
    finished = true;
  }
};

// An 8 by 24 red bar centred in a 32 by 32 transparent raster.
TRaster32P checkTexture() {
  TRaster32P raster(kCheckTextureSide, kCheckTextureSide);
  raster->fill(TPixel32::Transparent);
  for (int y = 4; y < 28; ++y)
    for (int x = 12; x < 20; ++x) raster->pixels(y)[x] = TPixel32::Red;
  return raster;
}

void buildCheckScene(ToonzScene& scene) {
  TCamera* camera = scene.getCurrentCamera();
  camera->setRes(TDimension(kCheckSide, kCheckSide));
  camera->setSize(
      TDimensionD(kCheckSide / Stage::inch, kCheckSide / Stage::inch));
  TXsheet* sheet = scene.getXsheet();
  auto* texture =
      scene
          .createNewLevel(OVL_XSHLEVEL, L"Texture",
                          TDimension(kCheckTextureSide, kCheckTextureSide),
                          Stage::inch)
          ->getSimpleLevel();
  const TRaster32P raster = checkTexture();
  TRasterImageP image(raster);
  image->setDpi(Stage::inch, Stage::inch);
  texture->setFrame(TFrameId(1), image);
  MeshBuilderOptions options;
  options.m_margin                 = 2;
  options.m_targetEdgeLength       = 6;
  options.m_targetMaxVerticesCount = 1000;
  options.m_transparentColor       = TPixel64::Transparent;
  TMeshImageP mesh                 = buildMesh(raster, options);
  transform(mesh, TTranslation(-kCheckTextureSide / 2, -kCheckTextureSide / 2));
  mesh->setDpi(Stage::inch, Stage::inch);
  auto* meshLevel =
      scene.createNewLevel(MESH_XSHLEVEL, L"Texture_mesh")->getSimpleLevel();
  meshLevel->getProperties()->setDpiPolicy(LevelProperties::DP_ImageDpi);
  meshLevel->getProperties()->setDpi(TPointD(Stage::inch, Stage::inch));
  meshLevel->setFrame(TFrameId(1), mesh);
  sheet->insertColumn(0, new TXshMeshColumn);
  for (int row = 0; row < 2; ++row) {
    sheet->setCell(row, 0, TXshCell(meshLevel, TFrameId(1)));
    sheet->setCell(row, 1, TXshCell(texture, TFrameId(1)));
  }
  sheet->getStageObject(TStageObjectId::ColumnId(1))
      ->setParent(TStageObjectId::ColumnId(0));
  PlasticSkeletonP skeleton(new PlasticSkeleton);
  skeleton->addVertex(PlasticSkeletonVertex(TPointD(0, -10)), -1);
  skeleton->addVertex(PlasticSkeletonVertex(TPointD(0, 10)), 0);
  PlasticSkeletonDeformationP deformation(new PlasticSkeletonDeformation);
  deformation->attach(1, skeleton.getPointer());
  sheet->getStageObject(TStageObjectId::ColumnId(0))
      ->setPlasticSkeletonDeformation(deformation);
  SkVD* vertex = deformation->vertexDeformation(1, 1);
  TDoubleKeyframe rest(0, 0), bent(1, 60);
  rest.m_isKeyframe = bent.m_isKeyframe = true;
  vertex->m_params[SkVD::ANGLE]->setKeyframe(rest);
  vertex->m_params[SkVD::ANGLE]->setKeyframe(bent);
}

// Renders both rows of the check scene into folder; false on a failed frame
// or a render that does not finish in time.
bool renderCheckScene(ToonzScene& scene, const QString& folder) {
  TRenderSettings settings;
  settings.m_bpp         = 32;
  settings.m_maxTileSize = TOutputProperties::SmallVal;
  scene.getProperties()->getOutputProperties()->setRenderSettings(settings);
  MovieRenderer renderer(
      &scene, TFilePath((folder + "/check..png").toStdWString()), 1, false);
  renderer.setRenderSettings(settings);
  renderer.setDpi(Stage::inch, Stage::inch);
  renderer.enablePrecomputing(false);
  CheckListener listener;
  renderer.addListener(&listener);
  for (int row = 0; row < 2; ++row) {
    TFxPair pair;
    pair.m_frameA = buildSceneFx(&scene, row, 1, false);
    renderer.addFrame(row, pair);
  }
  renderer.start();
  QElapsedTimer clock;
  clock.start();
  while (!listener.finished && clock.elapsed() < kCheckDeadline)
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
  return listener.finished && listener.failed == 0;
}

// The opaque box (alpha above half) and the count of covered pixels.
struct Coverage final {
  QRect box;
  int covered = 0;
};

Coverage coverage(const QImage& image) {
  Coverage result;
  for (int y = 0; y < image.height(); ++y)
    for (int x = 0; x < image.width(); ++x) {
      const int alpha = qAlpha(image.pixel(x, y));
      if (alpha > 0) ++result.covered;
      if (alpha > 128) result.box |= QRect(x, y, 1, 1);
    }
  return result;
}

QString compareCheckFrames(const QString& folder) {
  const QImage rest(folder + "/check.0001.png"),
      bent(folder + "/check.0002.png");
  if (rest.size() != QSize(kCheckSide, kCheckSide) ||
      bent.size() != rest.size())
    return "render_failed";
  const Coverage atRest = coverage(rest), deformed = coverage(bent);
  if (atRest.covered == 0 || deformed.covered == 0) return "cleared_tile";
  // The bar rests at its texture place: 8 by 24 pixels at the frame centre
  // (image rows run top down).
  if (atRest.box != QRect(28, 20, 8, 24)) return "undeformed";
  if (rest == bent) return "undeformed";
  return {};
}

// ---------------------------------------------------------------------------
// Which rows reach a PlasticDeformerFx.

bool columnUsesPlastic(TXsheet* sheet, int column, int row) {
  TStageObject* object =
      sheet->getStageObject(TStageObjectId::ColumnId(column));
  const TStageObjectId parent = object->getParent();
  if (!parent.isColumn() || object->getParentHandle().rfind("H", 0) == 0)
    return false;
  if (!sheet->getStageObject(parent)->getPlasticSkeletonDeformation())
    return false;
  const TXshSimpleLevel* level =
      sheet->getCell(row, parent.getIndex()).getSimpleLevel();
  return level && level->getType() == MESH_XSHLEVEL;
}

bool sheetHoldsPlastic(TXsheet* sheet, std::set<TXsheet*>& seen) {
  if (!seen.insert(sheet).second) return false;
  for (int column = 0; column < sheet->getColumnCount(); ++column) {
    int first = 0, last = -1;
    if (!sheet->getColumn(column)) continue;
    sheet->getCellRange(column, first, last);
    for (int row = first; row <= last; ++row) {
      if (columnUsesPlastic(sheet, column, row)) return true;
      const TXshCell cell = sheet->getCell(row, column);
      if (TXshChildLevel* child = cell.getChildLevel())
        if (sheetHoldsPlastic(child->getXsheet(), seen)) return true;
    }
  }
  return false;
}

}  // namespace

QString runPlasticRenderCheck(Context& context) {
  const QString folder =
      QDir(context.scratchDirectory())
          .filePath("plastic-check-" +
                    QUuid::createUuid().toString(QUuid::Id128));
  if (!QDir().mkpath(folder)) return "render_failed";
  QString reason;
  try {
    ToonzScene scene;
    buildCheckScene(scene);
    reason = renderCheckScene(scene, folder) ? compareCheckFrames(folder)
                                             : QString("render_failed");
  } catch (const TException&) {
    reason = "render_failed";
  }
  QDir(folder).removeRecursively();
  return reason;
}

bool automationRowsUsePlastic(ToonzScene& scene, int start, int end) {
  TXsheet* sheet = scene.getXsheet();
  std::set<TXsheet*> seen{sheet};
  for (int column = 0; column < sheet->getColumnCount(); ++column) {
    if (!sheet->getColumn(column)) continue;
    for (int row = start; row <= end; ++row) {
      if (columnUsesPlastic(sheet, column, row)) return true;
      if (TXshChildLevel* child = sheet->getCell(row, column).getChildLevel())
        if (sheetHoldsPlastic(child->getXsheet(), seen)) return true;
    }
  }
  return false;
}

}  // namespace GroundzeroAutomation
