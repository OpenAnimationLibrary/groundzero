#include "automation.h"
#include "automation_dispatch.h"
#include "automation_color_model.h"
#include "automation_palette_links.h"

#include "tcolorstyles.h"
#include "tpalette.h"
#include "tsimplecolorstyles.h"
#include "tstream.h"
#include "tsystem.h"
#include "tundo.h"
#include "toonz/toonzscene.h"
#include "toonz/txshlevel.h"
#include "toonz/txshsimplelevel.h"

#include <QDir>
#include <QImage>
#include <QJsonDocument>
#include <QTemporaryDir>

#include <memory>
#include <stdexcept>

namespace GroundzeroAutomation {
namespace {

void require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

class Session final {
public:
  explicit Session(Context& context)
      : m_context(context), m_dispatcher(context) {}

  QJsonObject write(const QString& method, QJsonObject params) {
    params.insert("operation_id", QString("links-%1").arg(++m_operations));
    if (!m_document.isEmpty()) {
      params.insert("document_id", m_document);
      params.insert("expected_revision", m_revision);
    }
    const QJsonObject response = m_dispatcher.dispatch(
        {{"id", "links-test"}, {"method", method}, {"params", params}});
    if (!response.contains("result"))
      throw std::runtime_error(
          QJsonDocument(response).toJson(QJsonDocument::Compact).toStdString());
    const QJsonObject result = response.value("result").toObject();
    if (result.contains("revision"))
      m_revision = result.value("revision").toString();
    return result;
  }

  QString failure(const QString& method, QJsonObject params) {
    params.insert("operation_id", QString("links-%1").arg(++m_operations));
    params.insert("document_id", m_document);
    params.insert("expected_revision", m_revision);
    return m_dispatcher
        .dispatch(
            {{"id", "links-test"}, {"method", method}, {"params", params}})
        .value("error")
        .toObject()
        .value("code")
        .toString();
  }

  void open(const QString& document, const QString& revision) {
    m_document = document;
    m_revision = revision;
  }

  QString revision() const { return m_revision; }
  Context& context() { return m_context; }

private:
  Context& m_context;
  Dispatcher m_dispatcher;
  QString m_document, m_revision;
  int m_operations = 0;
};

TPalette* levelPalette(Context& context, const QString& document,
                       const QString& level) {
  return context.document(document)
      .level(level)
      ->getSimpleLevel()
      ->getPalette();
}

void checkLockedPalette(Session& session, const QString& document,
                        const QString& level) {
  TPalette* palette = levelPalette(session.context(), document, level);
  palette->getStyle(1)->setGlobalName(L"-pal_1-1");
  palette->getStyle(1)->setOriginalName(L"Ink");
  palette->setIsLocked(true);
  const QString before = session.revision();
  const QJsonObject colors{
      {"level_id", level},
      {"colors", QJsonArray{QJsonObject{
                     {"style_id", 1},
                     {"color", QJsonObject{{"r", 1}, {"g", 2}, {"b", 3}}}}}}};
  require(session.failure("palette.reference_colors.apply", colors) == "locked",
          "A locked palette refuses reference colors");
  require(session.failure("palette.link.set", {{"level_id", level},
                                               {"style_ids", QJsonArray{1}},
                                               {"state", "on"}}) == "locked",
          "A locked palette refuses link changes");
  require(session.revision() == before, "Refusals keep the revision");
  palette->setIsLocked(false);
}

void checkLinkSet(Session& session, const QString& level) {
  const QJsonObject on = session.write(
      "palette.link.set",
      {{"level_id", level}, {"style_ids", QJsonArray{1}}, {"state", "on"}});
  require(on.value("changed").toBool(), "Switching a link on changes it");
  const QJsonObject again = session.write(
      "palette.link.set",
      {{"level_id", level}, {"style_ids", QJsonArray{1}}, {"state", "on"}});
  require(!again.value("changed").toBool() &&
              again.value("effects").toObject().value("document").isNull(),
          "Switching an on link on again changes nothing");
  require(session.failure("palette.link.set", {{"level_id", level},
                                               {"style_ids", QJsonArray{1, 1}},
                                               {"state", "off"}}) ==
              "invalid_params",
          "Duplicate style ids are refused");
}

void checkAnimatedLink(Session& session, const QString& document,
                       const QString& level) {
  TPalette* palette = levelPalette(session.context(), document, level);
  const int id      = palette->addStyle(new TSolidColorStyle(TPixel32::Red));
  palette->getPage(0)->addStyle(id);
  palette->getStyle(id)->setGlobalName(L"-pal_1-2");
  palette->getStyle(id)->setOriginalName(L"Red");
  palette->setKeyframe(id, 0);
  require(session.failure("palette.link.set", {{"level_id", level},
                                               {"style_ids", QJsonArray{id}},
                                               {"state", "on"}}) ==
              "unsupported_style",
          "An animated style cannot be linked on");
  require(session.failure(
              "palette.reference_colors.apply",
              {{"level_id", level},
               {"colors",
                QJsonArray{QJsonObject{
                    {"style_id", 1},
                    {"color", QJsonObject{{"r", 1}, {"g", 2}, {"b", 3}}}}}}}) ==
              "unsupported_palette",
          "An animated palette refuses reference colors");
}

bool admitted(const std::wstring& global, const std::wstring& original,
              bool edited) {
  TSolidColorStyle style;
  style.setName(L"Ink");
  style.setGlobalName(global);
  style.setOriginalName(original);
  style.setIsEditedFlag(edited);
  try {
    validateStyleLinkProfile(style);
    return true;
  } catch (const Error&) {
    return false;
  }
}

void checkProfile() {
  require(admitted(L"", L"", false), "Unlinked styles stay admitted");
  require(admitted(L"+pal_1-4095", L"Sky Blue é", true),
          "A linked, edited style is admitted");
  require(!admitted(L"+pal_1", L"Sky", false), "A link needs a style index");
  require(!admitted(L"*pal_1-1", L"Sky", false), "A link needs + or -");
  require(!admitted(L"-pal_1-1", L"@Sky", false),
          "An original name cannot begin with @");
  require(!admitted(L"", L"Sky", false), "An original name needs a link");
  require(!admitted(L"-pal_1-1", L"", true), "The edited flag needs a name");
}

// Probe P-2: link names with spaces, Unicode, digits and a leading _ survive
// the native palette stream.
void checkNameRoundTrip() {
  const std::vector<std::wstring> originals{L"Sky Blue é", L"紙 Ω", L"_1",
                                            L"123",        L"a@b",  L"x|y"};
  TPaletteP palette(new TPalette);
  for (const std::wstring& original : originals) {
    const int id = palette->addStyle(new TSolidColorStyle(TPixel32::Blue));
    palette->getPage(0)->addStyle(id);
    palette->getStyle(id)->setName(original);
    palette->getStyle(id)->setGlobalName(L"+pal_1-" + std::to_wstring(id));
    palette->getStyle(id)->setOriginalName(original);
    palette->getStyle(id)->setIsEditedFlag(id % 2 == 0);
  }
  QTemporaryDir directory;
  const TFilePath path(directory.filePath("names.tpl").toStdWString());
  {
    TOStream stream(path);
    palette->saveData(stream);
  }
  TPaletteP loaded(new TPalette);
  {
    TIStream stream(path);
    loaded->loadData(stream);
  }
  require(loaded->getStyleCount() == palette->getStyleCount(),
          "The palette stream keeps every style");
  for (int id = 2; id < palette->getStyleCount(); ++id) {
    const TColorStyle* before = palette->getStyle(id);
    const TColorStyle* after  = loaded->getStyle(id);
    require(after->getName() == before->getName() &&
                after->getGlobalName() == before->getGlobalName() &&
                after->getOriginalName() == before->getOriginalName() &&
                after->getIsEditedFlag() == before->getIsEditedFlag(),
            "Link names round-trip through the native palette stream");
  }
}

bool modelAdmitted(const QString& path) {
  TPaletteP palette(new TPalette);
  palette->setRefImgPath(TFilePath(path.toStdWString()));
  return colorModelAdmitted(*palette);
}

void checkColorModelProfile() {
  const QString hash = QString(64, 'a');
  require(modelAdmitted(""), "No colour model is admitted");
  require(modelAdmitted("/private/x/color-models/" + hash + ".png"),
          "A worker-private copy is admitted");
  require(modelAdmitted("$scenefolder/assets/level-3-color-model.png"),
          "A package asset is admitted");
  require(!modelAdmitted("/Users/someone/model.png"),
          "Another absolute path is refused");
  require(!modelAdmitted("$scenefolder/../model.png"),
          "Another package path is refused");
}

// AM-LP-S5-1: a native colour model command runs on a private handle and
// leaves nothing in the worker's undo history.
void checkPrivateHistory(Session& session, const QString& level) {
  const QString image =
      QDir(session.context().workspace()).filePath("color-model-test.png");
  QImage pixels(4, 4, QImage::Format_ARGB32);
  pixels.fill(QColor(10, 200, 30));
  require(pixels.save(image, "PNG"), "The test writes a PNG");
  const int before = TUndoManager::manager()->getHistoryCount();
  const QJsonObject set =
      session.write("palette.color_model.set", {{"level_id", level},
                                                {"image_path", image},
                                                {"behavior", "add_colors"},
                                                {"pick", "every_color"}});
  require(set.value("changed").toBool(), "The colour model is attached");
  session.write("palette.color_model.remove", {{"level_id", level}});
  require(TUndoManager::manager()->getHistoryCount() == before,
          "Colour model commands leave no worker undo steps");
}

// M15: a new level takes the palette the project keeps for its type, as the
// editor's own new level does, and the palette carries the level's name. A
// project palette for vector levels does not touch a Toonz raster level.
void checkProjectDefaultPalette(Session& session, const QString& document) {
  ToonzScene* scene      = session.context().document(document).scene.get();
  const TFilePath folder = scene->decodeFilePath(TFilePath("+palettes"));
  TSystem::mkDir(folder);
  const TFilePath file = folder + "Toonz_Vector_Palette.tpl";
  TPaletteP project(new TPalette());
  const int skin =
      project->addStyle(new TSolidColorStyle(TPixel32(200, 150, 120)));
  project->getPage(0)->addStyle(skin);
  project->getStyle(skin)->setName(L"Skin");
  {
    TOStream os(file);
    os << project.getPointer();
  }
  const QString vector =
      session.write("level.create", {{"name", "Painted"}, {"format", "vector"}})
          .value("level_id")
          .toString();
  const QString raster = session
                             .write("level.create", {{"name", "Painted raster"},
                                                     {"format", "toonzRaster"}})
                             .value("level_id")
                             .toString();
  TSystem::deleteFile(file);
  TPalette* drawn = levelPalette(session.context(), document, vector);
  require(
      drawn->getStyleCount() == 3 && drawn->getStyle(2)->getName() == L"Skin",
      "A new vector level did not take the project's default palette");
  require(drawn->getPaletteName() == L"Painted",
          "A new level's palette is not named after the level");
  require(
      levelPalette(session.context(), document, raster)->getStyleCount() == 2,
      "A vector project palette reached a Toonz raster level");
}

}  // namespace

void runAutomationPaletteLinksTests(Context& context) {
  checkColorModelProfile();
  checkProfile();
  checkNameRoundTrip();
  Session session(context);
  const QJsonObject scene = session.write("scene.create", {{"name", "Links"},
                                                           {"width_px", 32},
                                                           {"height_px", 32},
                                                           {"width_in", 1},
                                                           {"height_in", 1},
                                                           {"frame_rate", 24}});
  const QString document  = scene.value("document_id").toString();
  session.open(document, scene.value("revision").toString());
  const QString level =
      session
          .write("level.create", {{"name", "Ink"}, {"format", "toonzRaster"}})
          .value("level_id")
          .toString();
  checkLockedPalette(session, document, level);
  checkLinkSet(session, level);
  const QString vector =
      session.write("level.create", {{"name", "Model"}, {"format", "vector"}})
          .value("level_id")
          .toString();
  checkPrivateHistory(session, vector);
  checkAnimatedLink(session, document, level);
  checkProjectDefaultPalette(session, document);
  context.removeDocument(document);
}

}  // namespace GroundzeroAutomation
