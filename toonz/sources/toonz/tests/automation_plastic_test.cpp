#include "automation.h"
#include "automation_plastic.h"
#include "automation_runtime.h"

#include "ext/plasticskeleton.h"
#include "ext/plasticskeletondeformation.h"
#include "tmeshimage.h"
#include "trasterimage.h"
#include "toonz/stage.h"
#include "toonz/toonzscene.h"
#include "toonz/tstageobject.h"
#include "toonz/txsheet.h"
#include "toonz/txshcell.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshmeshcolumn.h"
#include "toonz/txshsimplelevel.h"

#include <QJsonObject>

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

}  // namespace

void runAutomationPlasticTests(Context& context) {
  plasticRenderIsCheckedOnTheApplicationThread(context);
  plasticRowsFollowTheNativeInsertion();
  std::cout << "automation-plastic-test: Plastic render check PASS\n";
}

}  // namespace GroundzeroAutomation
