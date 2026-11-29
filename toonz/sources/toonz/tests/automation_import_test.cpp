#include "automation_import.h"
#include "automation_kept_opaque.h"

#include "automation_drawing.h"
#include "automation_fx.h"
#include "automation_fx_profile.h"

#include "tdoubleparam.h"
#include "tfx.h"
#include "tpalette.h"
#include "tparamcontainer.h"
#include "tsimplecolorstyles.h"
#include "tvectorimage.h"
#include "toonz/levelproperties.h"
#include "toonz/toonzscene.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <typeinfo>

namespace GroundzeroAutomation {
namespace {

void require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

// Unadmitted styles become plain solid styles of their colour and name; an
// admitted style and the palette's pages are left alone.
void stylesBecomeSolid(Context&) {
  ToonzScene scene;
  TXshSimpleLevel* level =
      scene.createNewLevel(PLI_XSHLEVEL, L"Styled")->getSimpleLevel();
  TPalette* palette = level->getPalette();
  const int plain   = palette->addStyle(new TSolidColorStyle(TPixel32::Red));
  auto* linked      = new TSolidColorStyle(TPixel32::Green);
  linked->setGlobalName(L"-studio-linked");
  const int link   = palette->addStyle(linked);
  TColorStyle* special = TColorStyle::create(1150);
  special->setMainColor(TPixel32::Blue);
  special->setName(L"Pencil");
  const int line = palette->addStyle(special);
  auto* centerLine = new TCenterLineStrokeStyle(TPixel32::Blue, 0, 2.0);
  const int procedural = palette->addStyle(centerLine);
  for (int id : {plain, link, line, procedural})
    palette->getPage(0)->addStyle(id);
  const std::vector<int> replaced = admitImportStyles(palette, true);
  require(replaced == std::vector<int>({link, line}),
          "Only the linked and the unadmitted style are replaced");
  const TColorStyle& kept = *palette->getStyle(procedural);
  require(typeid(kept) == typeid(TCenterLineStrokeStyle),
          "A procedural style of the profile is kept");
  for (int id : replaced) {
    const TColorStyle* style = palette->getStyle(id);
    require(typeid(*style) == typeid(TSolidColorStyle) &&
                style->getGlobalName().empty(),
            "A replaced style is an unlinked solid style");
  }
  require(palette->getStyle(line)->getMainColor() == TPixel32::Blue &&
              palette->getStyle(line)->getName() == L"Pencil",
          "A replaced style keeps its main colour and name");
  require(palette->getStyle(plain)->getMainColor() == TPixel32::Red,
          "An admitted style is unchanged");
  QString detail;
  require(drawingProfileLimit(level, palette, detail).isEmpty(),
          "The admitted palette passes the profile");
  require(admitImportStyles(palette, true).empty(),
          "Admission is idempotent");
}

TXshSimpleLevel* vectorLevel(ToonzScene& scene, const std::wstring& name,
                             int drawings, int first = 1) {
  TXshSimpleLevel* level =
      scene.createNewLevel(PLI_XSHLEVEL, name)->getSimpleLevel();
  for (int index = 0; index < drawings; ++index) {
    TVectorImageP image = new TVectorImage;
    image->setPalette(level->getPalette());
    level->setFrame(TFrameId(first + index), image);
  }
  return level;
}

// Each per-level limit is named without decoding a drawing.
void levelLimitsAreNamed(Context&) {
  ToonzScene scene;
  QString detail;
  TXshSimpleLevel* fits = vectorLevel(scene, L"Fits", 2);
  require(drawingProfileLimit(fits, fits->getPalette(), detail).isEmpty(),
          "A level inside the profile has no limit");
  TXshSimpleLevel* many = vectorLevel(scene, L"Many", 4097);
  require(
      drawingProfileLimit(many, many->getPalette(), detail) == "drawing_limit",
      "4097 drawings pass the drawing limit");
  TXshSimpleLevel* farLevel = vectorLevel(scene, L"Far", 1, 70000);
  require(
      drawingProfileLimit(farLevel, farLevel->getPalette(), detail) == "format",
      "A vector drawing number past 65535 is a format limit");
  TXshSimpleLevel* wide =
      scene.createNewLevel(OVL_XSHLEVEL, L"Wide")->getSimpleLevel();
  wide->getProperties()->setImageRes(TDimension(9000, 1));
  require(drawingProfileLimit(wide, nullptr, detail) == "raster_size" &&
              detail.contains("9000"),
          "A raster wider than 8192 pixels is a raster size limit");
  std::unique_ptr<TPalette> referenced(fits->getPalette()->clone());
  referenced->setRefImgPath(TFilePath("reference.png"));
  require(
      drawingProfileLimit(fits, referenced.get(), detail) == "palette_limit",
      "A palette naming a reference image is a palette limit");
}

// Values outside the authoring ranges are moved to the nearest bound and the
// effect then passes its profile.
void valuesAreClamped(Context&) {
  TFxP fx     = makeAutomationEffect("STD_blurFx");
  auto* value = dynamic_cast<TDoubleParam*>(fx->getParams()->getParam("value"));
  require(value != nullptr, "The blur has a value parameter");
  value->setDefaultValue(300);
  QStringList violations;
  require(automationFxProfileViolations(fx.getPointer(), violations) &&
              violations.contains("value"),
          "A blur of 300 is outside its authoring range");
  clampAutomationFxValues(fx.getPointer());
  QStringList remaining;
  automationFxProfileViolations(fx.getPointer(), remaining);
  require(remaining.isEmpty(), "The clamped blur passes its profile");
  require(value->getDefaultValue() < 300 && value->getDefaultValue() > 0,
          "The value moved to its upper bound");
}

QString writeScene(const QTemporaryDir& directory, const char* name,
                   const QByteArray& body) {
  const QString path = QDir(directory.path()).filePath(name);
  QFile file(path);
  require(file.open(QIODevice::WriteOnly) &&
              file.write("<tnz version='71.1' framecount='1'>" + body +
                         "</tnz>") > 0,
          "Cannot write the scene");
  return path;
}

// A top-level tag the editor does not know is listed as kept in the scene
// with its size, the digest follows its content, and a tag a nested loader
// skipped is listed as kept in the source copy.
void unknownContentIsListedAsKept(Context&) {
  QTemporaryDir directory;
  require(directory.isValid(), "Cannot make a directory");
  ToonzScene plain;
  plain.loadTnzFile(TFilePath(
      writeScene(directory, "plain.tnz", "").toStdWString()));
  require(keptOpaqueSceneTags(plain).isEmpty() &&
              opaqueSceneDigest(plain).isEmpty() &&
              keptOpaqueNestedTags(plain, "source_copy").isEmpty(),
          "A scene without unknown content keeps nothing opaque");

  const auto load = [&directory](const char* name, const QByteArray& body) {
    auto scene = std::make_unique<ToonzScene>();
    scene->loadTnzFile(
        TFilePath(writeScene(directory, name, body).toStdWString()));
    return scene;
  };
  const auto first  = load("first.tnz", "<gzFutureData> kept </gzFutureData>");
  const auto second = load("second.tnz", "<gzFutureData> other </gzFutureData>");
  const QJsonArray items = keptOpaqueSceneTags(*first);
  require(items.size() == 1, "One unknown tag is listed");
  const QJsonObject item = items.first().toObject();
  require(item.value("kind").toString() == "scene_tag" &&
              item.value("name").toString() == "gzFutureData" &&
              item.value("kept_in").toString() == "scene" &&
              item.value("bytes").toInt() == 6,
          "The kept tag names itself, where it is kept and its size");
  const QString digest = opaqueSceneDigest(*first);
  require(digest.size() == 64 && digest != opaqueSceneDigest(*second) &&
              digest == opaqueSceneDigest(*load(
                            "again.tnz", "<gzFutureData> kept </gzFutureData>")),
          "The digest follows the kept content");

  const auto nested = load(
      "nested.tnz",
      "<xsheet><fxnodes><internal><fxnode><invertFx id='1'><params>"
      "<unknownParam>1</unknownParam></params></invertFx></fxnode></internal>"
      "</fxnodes></xsheet>");
  const QJsonArray skipped = keptOpaqueNestedTags(*nested, "source_copy");
  require(skipped.size() == 1 &&
              skipped.first().toObject().value("kind").toString() ==
                  "nested_tag" &&
              skipped.first().toObject().value("name").toString().endsWith(
                  "invertFx/params/unknownParam") &&
              skipped.first().toObject().value("kept_in").toString() ==
                  "source_copy" &&
              skipped.first().toObject().value("bytes").isNull(),
          "A skipped nested tag is listed by its path, kept in the copy");
}

// W7CL-52: every effect, column, level and scene tag the import removes from
// the editable scene is named as left in the source copy, whatever its loss
// kind; losses that keep their node are not, and a long list is cut at 512
// items with its true count.
void unadmittedNodesAreListed(Context&) {
  ImportPlan plan;
  const auto lose = [&plan](const char* kind, const char* effect,
                            const ImportItem& item) {
    ImportLoss& loss = plan.losses[kind];
    loss.effect      = effect;
    loss.items.push_back(item);
  };
  ImportItem program;
  program.fxId   = "fx_3";
  program.name   = "Program";
  program.detail = "Type externalProgramFx.";
  lose("fx_not_admitted", "dropped", program);
  ImportItem palette;
  palette.columnId = "column_2";
  palette.detail   = "Palette column.";
  lose("column_not_admitted", "emptied", palette);
  ImportItem sub;
  sub.levelId = "level_5";
  sub.name    = "Sub";
  lose("sub_xsheet", "emptied", sub);
  ImportItem missing;
  missing.levelId = "level_6";
  missing.name    = "Cel";
  lose("level_load_failed", "emptied", missing);
  ImportItem tag;
  tag.name = "gzHuge";
  lose("unrecognized_scene_tag", "dropped", tag);
  ImportItem deep;
  deep.levelId = "level_1";
  deep.name    = "Deep";
  lose("raster_depth_reduced", "converted", deep);
  lose("fx_value_out_of_range", "clamped", program);

  const QJsonObject left = leftInSourceCopy(plan);
  const QJsonArray items = left.value("items").toArray();
  require(left.value("count").toInt() == 5 && items.size() == 5 &&
              !left.value("truncated").toBool(),
          "Five removed nodes are listed and counted");
  const auto find = [&items](const QString& loss) {
    for (const QJsonValue& value : items)
      if (value.toObject().value("loss").toString() == loss)
        return value.toObject();
    return QJsonObject();
  };
  const QJsonObject effect = find("fx_not_admitted");
  require(effect.value("node").toString() == "effect" &&
              effect.value("id").toString() == "fx_3" &&
              effect.value("name").toString() == "Program" &&
              effect.value("detail").toString() == "Type externalProgramFx.",
          "An effect is named by its handle, name and type");
  const QJsonObject column = find("column_not_admitted");
  require(column.value("node").toString() == "column" &&
              column.value("id").toString() == "column_2" &&
              column.value("name").isNull() &&
              column.value("detail").toString() == "Palette column.",
          "A column has a handle and a detail but no name");
  require(find("sub_xsheet").value("node").toString() == "level" &&
              find("sub_xsheet").value("name").toString() == "Sub" &&
              find("level_load_failed").value("id").toString() == "level_6",
          "Levels are named by kind of loss");
  const QJsonObject data = find("unrecognized_scene_tag");
  require(data.value("node").toString() == "scene_tag" &&
              data.value("id").isNull() &&
              data.value("name").toString() == "gzHuge",
          "Scene data has a name and no handle");
  require(find("raster_depth_reduced").isEmpty() &&
              find("fx_value_out_of_range").isEmpty(),
          "A loss that keeps its node leaves nothing in the source copy");
  const QJsonObject recover = left.value("recover").toObject();
  require(
      recover.value("source_copy").toString() ==
              "provenance/source-scene.tnz" &&
          recover.value("open_in_editor").toString().contains("editor") &&
          recover.value("reimport").toString().contains("scene.import_plan"),
      "The record says where the source copy is and how to recover");

  require(leftInSourceCopy(ImportPlan()).value("count").toInt() == 0 &&
              leftInSourceCopy(ImportPlan()).value("items").toArray().isEmpty(),
          "A plan that removes no node lists none");
  ImportPlan crowd;
  for (int index = 0; index < 600; ++index) {
    ImportItem item;
    item.fxId = QString("fx_%1").arg(index);
    crowd.losses["fx_not_admitted"].items.push_back(item);
  }
  const QJsonObject cut = leftInSourceCopy(crowd);
  require(cut.value("count").toInt() == 600 &&
              cut.value("items").toArray().size() == 512 &&
              cut.value("truncated").toBool(),
          "A long list is cut at 512 items and keeps its true count");
}

}  // namespace

void runAutomationImportTests(Context& context) {
  const std::pair<const char*, std::function<void(Context&)>> cases[]{
      {"styles become solid", stylesBecomeSolid},
      {"level limits are named", levelLimitsAreNamed},
      {"values are clamped", valuesAreClamped},
      {"unknown content is listed as kept", unknownContentIsListedAsKept},
      {"unadmitted nodes are listed", unadmittedNodesAreListed}};
  for (const auto& test : cases) {
    test.second(context);
    std::cout << "automation-import-test: " << test.first << " PASS\n";
  }
}

}  // namespace GroundzeroAutomation
