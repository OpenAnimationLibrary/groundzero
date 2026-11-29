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
#include "toonz/tstageobjecttree.h"
#include "toonz/txsheet.h"
#include "toonz/txshcell.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshlevelcolumn.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshmeshcolumn.h"
#include "toonz/txshsimplelevel.h"
#include "toutputproperties.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QImage>
#include <QCryptographicHash>
#include <QUuid>

#include <cmath>
#include <locale>
#include <set>
#include <sstream>
#include <tuple>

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
  // Lookups that never create a stage object: reads must leave none behind.
  TStageObjectTree* tree = sheet->getStageObjectTree();
  TStageObject* object =
      tree->getStageObject(TStageObjectId::ColumnId(column), false);
  if (!object) return false;
  const TStageObjectId parent = object->getParent();
  if (!parent.isColumn() || object->getParentHandle().rfind("H", 0) == 0)
    return false;
  TStageObject* rig = tree->getStageObject(parent, false);
  if (!rig || !rig->getPlasticSkeletonDeformation()) return false;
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
    TXshLevelColumn* cells = sheet->getColumn(column)->getLevelColumn();
    for (int row = first; row <= last; ++row) {
      if (columnUsesPlastic(sheet, column, row)) return true;
      TXshChildLevel* child =
          cells ? cells->getCell(row).getChildLevel() : nullptr;
      if (child && sheetHoldsPlastic(child->getXsheet(), seen)) return true;
    }
  }
  return false;
}

// ---------------------------------------------------------------------------
// Mesh level admission (PA-6) and digests.

constexpr int kMaxMeshDrawings = 4096;
constexpr int kMaxMeshes       = 64;
constexpr int kMaxMeshVertices = 4096;
constexpr int kMaxMeshFaces    = 8192;

[[noreturn]] void refuseMesh(TXshSimpleLevel* level, const TFrameId& fid,
                             const QString& reason) {
  throw Error("unsupported_level",
              "A mesh drawing is outside the profile: " + reason + ".",
              {{"reason", reason},
               {"level", QString::fromStdWString(level->getName())},
               {"drawing", QString::fromStdString(fid.expand())}});
}

void validateMeshPart(TXshSimpleLevel* level, const TFrameId& fid,
                      const TTextureMesh& mesh) {
  const int vertices = mesh.verticesCount();
  if (vertices < 3 || vertices > kMaxMeshVertices || mesh.facesCount() < 1 ||
      mesh.facesCount() > kMaxMeshFaces)
    refuseMesh(level, fid, "mesh_size");
  for (int index = 0; index < vertices; ++index) {
    const RigidPoint& point = mesh.vertex(index).P();
    if (!std::isfinite(point.x) || !std::isfinite(point.y))
      refuseMesh(level, fid, "non_finite_vertex");
    if (point.rigidity != 1.0 && point.rigidity != 1e4)
      refuseMesh(level, fid, "rigidity_value");
  }
  for (int face = 0; face < mesh.facesCount(); ++face) {
    int a = -1, b = -1, c = -1;
    mesh.faceVertices(face, a, b, c);
    for (int vertex : {a, b, c})
      if (vertex < 0 || vertex >= vertices)
        refuseMesh(level, fid, "face_index");
  }
}

QString canonicalDouble(double value) {
  return QString::number(value, 'g', 17);
}

// ---------------------------------------------------------------------------
// Scene admission of mesh columns (PA-6).

[[noreturn]] void refuseRig(const QString& code, const QString& reason,
                            const QString& message) {
  throw Error(code, message, {{"reason", reason}});
}

void validateMeshColumnCells(TXsheet* sheet, int column) {
  TXshColumn* found = sheet->getColumn(column);
  // Only level and mesh columns hold drawings (a sound column's getCell
  // allocates).
  if (!found || found->isEmpty() ||
      (!found->getLevelColumn() && !found->getMeshColumn()))
    return;
  const bool meshColumn = found->getMeshColumn() != nullptr;
  int first = 0, last = -1;
  found->getRange(first, last);
  for (int row = first; row <= last; ++row) {
    const TXshSimpleLevel* level =
        found->getCellColumn()->getCell(row).getSimpleLevel();
    if (!level) continue;
    if ((level->getType() == MESH_XSHLEVEL) != meshColumn)
      refuseRig("unsupported_column", "mesh_cells",
                "Mesh drawings are exposed only in mesh columns, and mesh "
                "columns expose only mesh drawings.");
  }
}

void validateDeformedColumn(TXsheet* sheet, int column) {
  TStageObjectTree* tree = sheet->getStageObjectTree();
  TStageObject* object =
      tree->getStageObject(TStageObjectId::ColumnId(column), false);
  if (!object || !object->getPlasticSkeletonDeformation()) return;
  if (!sheet->getColumn(column)->getMeshColumn())
    refuseRig("unsupported_target", "plastic_on_non_mesh_column",
              "Plastic deformations sit on mesh columns.");
  if (object->isCycleEnabled())
    refuseRig("unsupported_target", "plastic_cycle",
              "A Plastic-deformed column keeps its cycle option off: hook "
              "handles on it would read another time than its row.");
  for (int child = 0; child < sheet->getColumnCount(); ++child) {
    if (!sheet->getColumn(child) || !sheet->getColumn(child)->getLevelColumn())
      continue;
    TStageObject* texture =
        tree->getStageObject(TStageObjectId::ColumnId(child), false);
    // A child hanging from a skeleton vertex (H0:<name>) is not a texture.
    const std::string& handle = texture ? texture->getParentHandle() : "";
    if (texture && texture->getParent() == object->getId() &&
        handle.rfind("H", 0) == 0 &&
        !TStageObject::isSkeletonVertexHandle(handle))
      refuseRig("unsupported_target", "hook_parent_handle",
                "A texture column of a Plastic rig has a hook parent handle, "
                "so Plastic never deforms it.");
  }
}

void validatePlasticSheet(TXsheet* sheet, std::set<TXsheet*>& seen) {
  if (!seen.insert(sheet).second) return;
  for (int column = 0; column < sheet->getColumnCount(); ++column) {
    if (!sheet->getColumn(column)) continue;
    validateMeshColumnCells(sheet, column);
    validateDeformedColumn(sheet, column);
    TXshLevelColumn* cells = sheet->getColumn(column)->getLevelColumn();
    int first = 0, last = -1;
    if (cells && !cells->isEmpty()) cells->getRange(first, last);
    for (int row = first; cells && row <= last; ++row)
      if (TXshChildLevel* child = cells->getCell(row).getChildLevel())
        validatePlasticSheet(child->getXsheet(), seen);
  }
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

double automationStoredDouble(double value) {
  if (std::fabs(value) < 1e-8) return 0;
  std::ostringstream text;
  text.imbue(std::locale::classic());
  text << value;
  return std::stod(text.str());
}

double automationPlasticInches(double native) {
  return std::round(native / Stage::inch * 1e6) / 1e6;
}

void validateAutomationMeshLevel(TXshSimpleLevel* level) {
  const std::vector<TFrameId> fids = level->getFids();
  if (int(fids.size()) > kMaxMeshDrawings)
    throw Error("resource_limit",
                "Persistence admits at most 4096 drawings per level");
  for (const TFrameId& fid : fids) {
    const TMeshImageP image = level->getFrame(fid, false);
    if (!image) refuseMesh(level, fid, "not_a_mesh_image");
    double dpiX = 0, dpiY = 0;
    image->getDpi(dpiX, dpiY);
    if (!(dpiX > 0) || !(dpiY > 0) || !std::isfinite(dpiX) ||
        !std::isfinite(dpiY))
      refuseMesh(level, fid, "dpi");
    const int meshes = int(image->meshes().size());
    if (meshes < 1 || meshes > kMaxMeshes) refuseMesh(level, fid, "mesh_count");
    for (const auto& mesh : image->meshes())
      validateMeshPart(level, fid, *mesh);
  }
}

QString automationMeshDigest(const TImageP& image) {
  const TMeshImageP mesh = image;
  if (!mesh)
    throw Error("unsupported_type", "Only mesh drawings have a mesh digest.");
  double dpiX = 0, dpiY = 0;
  mesh->getDpi(dpiX, dpiY);
  QStringList record{"mesh_v1", canonicalDouble(dpiX), canonicalDouble(dpiY)};
  for (const auto& part : mesh->meshes()) {
    record << "mesh" << QString::number(part->verticesCount());
    for (int index = 0; index < part->verticesCount(); ++index) {
      const RigidPoint& point = part->vertex(index).P();
      record << canonicalDouble(point.x) << canonicalDouble(point.y)
             << canonicalDouble(point.rigidity);
    }
    record << "faces" << QString::number(part->facesCount());
    for (int face = 0; face < part->facesCount(); ++face) {
      int a = 0, b = 0, c = 0;
      part->faceVertices(face, a, b, c);
      // The writer stores faces by edges; the loader may start a triangle
      // at another corner, so each starts at its smallest index.
      while (a > b || a > c) std::tie(a, b, c) = std::make_tuple(b, c, a);
      record << QString::number(a) << QString::number(b) << QString::number(c);
    }
  }
  return QString::fromLatin1(
      QCryptographicHash::hash(record.join(' ').toUtf8(),
                               QCryptographicHash::Sha256)
          .toHex());
}

qint64 automationMeshBytes(const TImageP& image) {
  const TMeshImageP mesh = image;
  qint64 bytes           = 0;
  for (const auto& part : mesh->meshes())
    bytes +=
        qint64(part->verticesCount()) * 24 + qint64(part->facesCount()) * 12;
  return bytes;
}

void validateAutomationPlastic(ToonzScene& scene) {
  std::set<TXsheet*> seen;
  validatePlasticSheet(scene.getXsheet(), seen);
}

QJsonArray plasticOperations() {
  QJsonArray catalog;
  addPlasticMeshTools(catalog);
  addPlasticSkeletonTools(catalog);
  return catalog;
}

QJsonValue executePlastic(Context& context, const QString& method,
                          const QJsonObject& params) {
  return executePlasticSkeleton(context, method, params);
}

bool automationRowsUsePlastic(ToonzScene& scene, int start, int end) {
  TXsheet* sheet = scene.getXsheet();
  std::set<TXsheet*> seen{sheet};
  for (int column = 0; column < sheet->getColumnCount(); ++column) {
    if (!sheet->getColumn(column)) continue;
    TXshLevelColumn* cells = sheet->getColumn(column)->getLevelColumn();
    for (int row = start; row <= end; ++row) {
      if (columnUsesPlastic(sheet, column, row)) return true;
      TXshChildLevel* child =
          cells ? cells->getCell(row).getChildLevel() : nullptr;
      if (child && sheetHoldsPlastic(child->getXsheet(), seen)) return true;
    }
  }
  return false;
}

}  // namespace GroundzeroAutomation
