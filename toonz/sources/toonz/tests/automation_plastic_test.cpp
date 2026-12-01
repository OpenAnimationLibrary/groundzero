#include "automation.h"
#include "automation_dispatch.h"
#include "automation_files.h"
#include "automation_plastic.h"
#include "automation_runtime.h"

#include "ext/plasticskeleton.h"
#include "ext/plasticskeletondeformation.h"
#include "tmeshimage.h"
#include "tstream.h"
#include "trasterimage.h"
#include "toonz/levelproperties.h"
#include "toonz/stage.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/txsheet.h"
#include "toonz/txshcell.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshmeshcolumn.h"
#include "toonz/txshsimplelevel.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>

#include <functional>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace GroundzeroAutomation {
namespace {

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

// PA-2 / P11: the worker renders a Plastic rig through its render path on
// the application thread, bent where keyed; off that thread nothing runs and
// nothing is cached.
void plasticRenderIsCheckedOnTheApplicationThread(Context& context) {
  if (context.runtimeState) context.runtimeState->plasticRender.reset();
  require(graphicsReport(context)
                  .value("plastic_render")
                  .toObject()
                  .value("status") == "not_run",
          "The Plastic render check reported a verdict before it ran");
  InWorkerGraphicsCheck off;
  std::thread([&off, &context] {
    off = ensurePlasticRenderCheck(context);
  }).join();
  require(off.status == "unavailable" && off.reason == "not_application_thread",
          "The Plastic render check ran off the application thread");
  require(!context.runtimeState || !context.runtimeState->plasticRender,
          "A refused off-thread Plastic check was cached");
  const InWorkerGraphicsCheck check = ensurePlasticRenderCheck(context);
  require(check.qualified() && check.reason.isEmpty(),
          "The worker did not render the Plastic check rig bent");
#ifdef _WIN32
  // The bend is solved by SuperLU through the BLAS. The prebuilt 2013
  // OpenBLAS's large-page allocator turned off every privilege of the
  // process, and the worker then could not normalize a final path and
  // refused every approved folder; the library is now built without large
  // pages (ci-scripts/install_openblas_windows.ps1), which also refuses one
  // that imports the token functions. This holds the process to it.
  require(processTraverseBypassEnabled(),
          "The Plastic render left the worker without "
          "SeChangeNotifyPrivilege");
#endif
  const QJsonObject report =
      graphicsReport(context).value("plastic_render").toObject();
  require(
      report.value("status") == "qualified" && report.value("reason").isNull(),
      "The graphics report does not carry the qualified Plastic check");
  require(ensurePlasticRenderCheck(context).elapsedMs == check.elapsedMs,
          "A cached Plastic verdict was not reused");
}

// A texture column under a mesh column with a deformation reaches the
// Plastic deformer only at rows with a mesh cell and only without a hook
// parent handle (scenefx.cpp addPlasticDeformerFx).
void plasticRowsFollowTheNativeInsertion() {
  ToonzScene scene;
  TXsheet* sheet = scene.getXsheet();
  auto* meshLevel =
      scene.createNewLevel(MESH_XSHLEVEL, L"Rows_mesh")->getSimpleLevel();
  meshLevel->setFrame(TFrameId(1), TMeshImageP(new TMeshImage));
  auto* texture =
      scene
          .createNewLevel(OVL_XSHLEVEL, L"Rows", TDimension(8, 8), Stage::inch)
          ->getSimpleLevel();
  TRasterImageP image(TRaster32P(8, 8));
  texture->setFrame(TFrameId(1), image);
  sheet->insertColumn(0, new TXshMeshColumn);
  for (int row = 0; row < 4; ++row) {
    if (row < 2) sheet->setCell(row, 0, TXshCell(meshLevel, TFrameId(1)));
    sheet->setCell(row, 1, TXshCell(texture, TFrameId(1)));
  }
  TStageObject* textureObject =
      sheet->getStageObject(TStageObjectId::ColumnId(1));
  textureObject->setParent(TStageObjectId::ColumnId(0));
  require(!automationRowsUsePlastic(scene, 0, 3),
          "A mesh column without a deformation counted as Plastic");
  PlasticSkeletonP skeleton(new PlasticSkeleton);
  skeleton->addVertex(PlasticSkeletonVertex(TPointD(0, 0)), -1);
  PlasticSkeletonDeformationP deformation(new PlasticSkeletonDeformation);
  deformation->attach(1, skeleton.getPointer());
  sheet->getStageObject(TStageObjectId::ColumnId(0))
      ->setPlasticSkeletonDeformation(deformation);
  require(automationRowsUsePlastic(scene, 0, 0) &&
              automationRowsUsePlastic(scene, 1, 3),
          "Rows with a mesh cell under a deformation did not count as Plastic");
  require(!automationRowsUsePlastic(scene, 2, 3),
          "Rows without a mesh cell counted as Plastic");
  textureObject->setParentHandle("H1");
  require(!automationRowsUsePlastic(scene, 0, 3),
          "A hook parent handle counted as Plastic, which never renders");
}

QString refusalReason(TStageObject& object) {
  try {
    validateAutomationPlasticObject(object);
  } catch (const Error& error) {
    return error.details.value("reason").toString();
  }
  return {};
}

PlasticSkeletonDeformationP twoVertexDeformation() {
  PlasticSkeletonP skeleton(new PlasticSkeleton);
  skeleton->addVertex(PlasticSkeletonVertex(TPointD(0, 0)), -1);
  const int tip = skeleton->addVertex(PlasticSkeletonVertex(TPointD(0, 9)), 0);
  skeleton->setVertexName(0, "Root");
  skeleton->setVertexName(tip, "Tip");
  PlasticSkeletonDeformationP deformation(new PlasticSkeletonDeformation);
  deformation->attach(1, skeleton.getPointer());
  return deformation;
}

// A deformation written and read back through the native stream, with
// `edit` applied to the text between (PA-6 checks what a load can make).
PlasticSkeletonDeformationP reloaded(
    Context& context, const PlasticSkeletonDeformationP& source,
    const std::function<void(QByteArray&)>& edit) {
  const QString path =
      QDir(context.scratchDirectory()).filePath("plastic-sd.txt");
  {
    TOStream out(TFilePath(path.toStdWString()));
    out.openChild("sd");
    out << static_cast<TPersist*>(source.getPointer());
    out.closeChild();
  }
  QFile file(path);
  require(file.open(QIODevice::ReadOnly), "Cannot read the saved deformation");
  QByteArray text = file.readAll();
  file.close();
  edit(text);
  require(file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
              file.write(text) == text.size(),
          "Cannot rewrite the saved deformation");
  file.close();
  PlasticSkeletonDeformationP result(new PlasticSkeletonDeformation);
  TIStream in(TFilePath(path.toStdWString()));
  // Scene files of this build carry version 1.21 or later, which selects the
  // current loader (plasticskeletondeformation.cpp).
  in.setVersion(VersionNumber(71, 0));
  std::string tag;
  in.matchTag(tag);
  TPersist* persist = nullptr;
  in >> persist;
  in.matchEndTag();
  result = dynamic_cast<PlasticSkeletonDeformation*>(persist);
  require(result.getPointer() != nullptr, "The saved deformation did not load");
  return result;
}

// PA-6: what a native load admits but the profile refuses, P11's open items
// (orphan vertex deformations after load) among them.
void plasticAdmissionRefusesWhatLoadKeeps(Context& context) {
  ToonzScene scene;
  TXsheet* sheet = scene.getXsheet();
  sheet->insertColumn(0, new TXshMeshColumn);
  TStageObject* rig = sheet->getStageObject(TStageObjectId::ColumnId(0));
  rig->setPlasticSkeletonDeformation(twoVertexDeformation());
  require(refusalReason(*rig).isEmpty(), "A plain two-vertex rig was refused");
  rig->getPlasticSkeletonDeformation()->skeletonIdsParam()->setDefaultValue(2);
  require(refusalReason(*rig) == "skeleton_id_value",
          "A Skeleton Id naming no skeleton was admitted");
  const PlasticSkeletonDeformationP orphaned =
      reloaded(context, twoVertexDeformation(), [](QByteArray& text) {
        const int first = text.indexOf("Tip");
        require(first >= 0, "The saved deformation lacks the vertex name");
        text.replace(first, 3, "Off");
      });
  rig->setPlasticSkeletonDeformation(orphaned);
  require(orphaned->vertexDeformation("Off") != nullptr,
          "The native load dropped the unmatched vertex deformation");
  require(refusalReason(*rig) == "orphan_vertex_deformation",
          "An orphan vertex deformation after load was admitted");
  rig->setPlasticSkeletonDeformation(
      reloaded(context, twoVertexDeformation(), [](QByteArray&) {}));
  require(refusalReason(*rig).isEmpty(),
          "A saved and reloaded rig was refused");
  TStageObject* peg = sheet->getStageObject(TStageObjectId::PegbarId(0));
  peg->setPlasticSkeletonDeformation(twoVertexDeformation());
  require(refusalReason(*peg) == "plastic_on_non_mesh_column",
          "A deformation on a pegbar was admitted");
}

// A mesh with its first vertex at x and the unit axes for the others.
TMeshImageP triangle(double x) {
  TTextureMeshP mesh(new TTextureMesh);
  mesh->addVertex(TTextureVertex(RigidPoint(x, 0)));
  mesh->addVertex(TTextureVertex(RigidPoint(1, 0)));
  mesh->addVertex(TTextureVertex(RigidPoint(0, 1)));
  mesh->addFace(0, 1, 2);
  TMeshImageP image(new TMeshImage);
  image->meshes().push_back(mesh);
  image->setDpi(120, 120);
  return image;
}

QJsonObject call(Dispatcher& dispatcher, const QString& method,
                 QJsonObject params) {
  static int sequence = 0;
  params.insert("operation_id", "plastic-test-" + QString::number(++sequence));
  return dispatcher.dispatch(
      {{"id", "plastic"}, {"method", method}, {"params", params}});
}

// A scene whose one mesh column shows a one-drawing mesh level, and the save
// of it; the document closes with the fixture, also when a check fails.
struct MeshScene final {
  Context& context;
  Dispatcher dispatcher;
  Document& document;
  TXshSimpleLevel* level = nullptr;

  explicit MeshScene(Context& owner)
      : context(owner), dispatcher(owner), document(open(owner, dispatcher)) {
    level = document.scene->createNewLevel(MESH_XSHLEVEL, L"Mesh")
                ->getSimpleLevel();
    level->getProperties()->setDpiPolicy(LevelProperties::DP_CustomDpi);
    level->getProperties()->setDpi(TPointD(120, 120));
    level->setFrame(TFrameId(1), triangle(0.5));
    TXsheet* sheet = document.scene->getXsheet();
    sheet->insertColumn(0, new TXshMeshColumn);
    sheet->setCell(0, 0, TXshCell(level, TFrameId(1)));
  }
  ~MeshScene() { context.removeDocument(document.id); }
  MeshScene(const MeshScene&)            = delete;
  MeshScene& operator=(const MeshScene&) = delete;

  QJsonObject save(const QString& directory) {
    return call(dispatcher, "scene.save_copy",
                {{"document_id", document.id},
                 {"expected_revision", document.revisionText()},
                 {"directory", directory}});
  }

private:
  static Document& open(Context& context, Dispatcher& dispatcher) {
    const QJsonObject created =
        call(dispatcher, "scene.create",
             {{"name", "Mesh digest"}, {"width_px", 32}, {"height_px", 32}});
    require(created.contains("result"), "The mesh test scene was not created");
    return context.document(
        created.value("result").toObject().value("document_id").toString());
  }
};

// PA-9: a package is verified by reopening it before it is published, and a
// reopened mesh is compared with the saved one by its digest. The native mesh
// file used to keep six digits of a coordinate, so a vertex with more was
// refused; it keeps every digit since W6D-4, so such a mesh is published and
// its digest holds after the reopen. A writer that went back to six digits
// would fail this save again.
void saveKeepsAMeshWithEveryDigitOfItsCoordinates(Context& context) {
  MeshScene scene(context);
  const QJsonObject kept = scene.save("mesh-kept");
  if (!kept.contains("result"))
    throw std::runtime_error(
        "A mesh the file keeps exactly was not saved: " +
        QJsonDocument(kept).toJson(QJsonDocument::Compact).toStdString());
  scene.level->setFrame(TFrameId(1), triangle(0.1234567891));
  const QJsonObject full = scene.save("mesh-full");
  if (!full.contains("result"))
    throw std::runtime_error(
        "A mesh with more than six digits was not saved: " +
        QJsonDocument(full).toJson(QJsonDocument::Compact).toStdString());
  require(QDir(full.value("result")
                   .toObject()
                   .value("package_directory")
                   .toString())
              .exists(),
          "A mesh with more than six digits was not published");
}

// PA-9, the check itself: with every digit kept no real mesh reopens
// different, so the test fault reopen:mesh moves a vertex of each reopened
// mesh and the save must be refused before anything is published. Without the
// digest comparison the moved mesh would be published.
void saveRefusesAMeshThatReopensChanged(Context& context) {
  MeshScene scene(context);
  struct Fault {
    Context& context;
    QString before;
    explicit Fault(Context& owner) : context(owner), before(owner.writeFault) {
      context.writeFault = "reopen:mesh";
    }
    ~Fault() { context.writeFault = before; }
  } fault(context);
  const QJsonObject refused = scene.save("mesh-changed");
  const QJsonObject error   = refused.value("error").toObject();
  require(error.value("code") == "invalid_package" &&
              error.value("message").toString().contains("reopened mesh") &&
              !QDir(context.workspace() + "/mesh-changed").exists(),
          "A mesh that reopened changed was published");
}

}  // namespace

void runAutomationPlasticTests(Context& context) {
  plasticRenderIsCheckedOnTheApplicationThread(context);
  plasticRowsFollowTheNativeInsertion();
  plasticAdmissionRefusesWhatLoadKeeps(context);
  saveKeepsAMeshWithEveryDigitOfItsCoordinates(context);
  saveRefusesAMeshThatReopensChanged(context);
  std::cout << "automation-plastic-test: Plastic render check PASS\n";
}

}  // namespace GroundzeroAutomation
