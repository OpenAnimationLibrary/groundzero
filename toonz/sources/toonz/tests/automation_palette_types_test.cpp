#include "automation.h"
#include "automation_drawing_analysis.h"
#include "automation_jobs.h"
#include "automation_drawing_common.h"
#include "automation_palette_types.h"

#include "tcolorstyles.h"
#include "tlevel.h"
#include "tlevel_io.h"
#include "tvectorimage.h"
#include "tpalette.h"
#include "toonz/toonzscene.h"
#include "toonz/txshsimplelevel.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QImage>
#include <QTemporaryDir>

#include <algorithm>
#include <functional>
#include <memory>
#include <set>
#include <stdexcept>
#include <vector>

namespace GroundzeroAutomation {
namespace {

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

void require(bool condition, const QString& message) {
  if (!condition) throw std::runtime_error(qPrintable(message));
}

void rejects(const QString& code, const std::function<void()>& operation) {
  try {
    operation();
  } catch (const Error& error) {
    require(error.code == code, qPrintable("Wrong error " + error.code +
                                           " for " + code + ": " +
                                           error.message));
    return;
  }
  throw std::runtime_error("Operation unexpectedly succeeded");
}

QJsonObject types(Context& context, const QJsonObject& params = {}) {
  return executePaletteTypes(context, "palette.style_types", params).toObject();
}

QJsonObject allTypes(Context& context, const QString& palette = "any") {
  QJsonObject all{{"profile", "styles-v1"}};
  QJsonArray records;
  int offset = 0;
  for (;;) {
    const auto page =
        types(context, {{"offset", offset}, {"limit", 128}, {"palette", palette}});
    for (const auto& record : page.value("types").toArray())
      records.append(record);
    all.insert("total", page.value("total"));
    all.insert("unregistered_tags_seen", page.value("unregistered_tags_seen"));
    if (page.value("next_offset").isNull()) break;
    offset = page.value("next_offset").toInt();
  }
  all.insert("types", records);
  return all;
}

QJsonObject recordFor(const QJsonObject& catalog, const QString& kind) {
  for (const auto& value : catalog.value("types").toArray())
    if (value.toObject().value("kind") == kind) return value.toObject();
  throw std::runtime_error(qPrintable("No catalog record of kind " + kind));
}

// Every class the registry holds is described once, from its own prototype:
// the record equals what the style itself reports (DRW-09 #1).
void catalogMatchesFactory(Context& context) {
  std::vector<int> tags;
  TColorStyle::getAllTags(tags);
  const auto catalog = allTypes(context);
  const int unlisted = catalog.value("unregistered_tags_seen").toArray().size();
  require(catalog.value("types").toArray().size() + unlisted ==
              int(tags.size()),
          "The catalog omits a registered style class");
  std::set<int> seen;
  for (const auto& value : catalog.value("types").toArray()) {
    const auto record = value.toObject();
    const int tag     = record.value("tag").toInt();
    require(seen.insert(tag).second, "A style class is listed twice");
    std::unique_ptr<TColorStyle> prototype(TColorStyle::create(tag));
    const auto params = record.value("params").toArray();
    require(params.size() == prototype->getParamCount(),
            "A record's parameter count differs from its class");
    require(record.value("color_params").toArray().size() ==
                prototype->getColorParamCount(),
            "A record's color count differs from its class");
    require(record.value("region").toBool() == prototype->isRegionStyle() &&
                record.value("stroke").toBool() == prototype->isStrokeStyle() &&
                record.value("raster").toBool() == prototype->isRasterStyle(),
            "A record's use flags differ from its class");
    for (int index = 0; index < params.size(); ++index) {
      const auto param = params[index].toObject();
      const QString native = prototype->getParamNames(index).isEmpty()
                                 ? QString("parameter_%1").arg(index)
                                 : prototype->getParamNames(index);
      require(param.value("index").toInt() == index &&
                  param.value("native_name").toString() == native,
              QString("Parameter %1 of %2 is named %3, not the native %4")
                  .arg(index)
                  .arg(record.value("kind").toString(),
                       param.value("native_name").toString(),
                       native));
      const bool file =
          prototype->getParamType(index) == TColorStyle::FILEPATH;
      require(param.value("writable").toBool() == !file,
              "Only a file path parameter may be read-only");
    }
    const bool refused = record.value("admission") == "refused";
    require(refused == !record.value("refusal").isNull(),
            "A refusal reason and an admission disagree");
  }
}

void refusalsAreListedByName(Context& context) {
  const auto catalog = allTypes(context);
  const struct {
    const char* kind;
    const char* reason;
  } refused[] = {{"raster_pattern", "library_resource"},
                 {"vector_pattern", "library_resource"},
                 {"vector_brush", "reserved_brush_resources"},
                 {"mypaint", "reserved_brush_resources"},
                 {"airbrush_raster", "not_offered_by_editor"},
                 {"cleanup_color", "cleanup_palette_only"}};
  for (const auto& expected : refused) {
    const auto row = [&]() -> QJsonObject {
      for (const auto& value : catalog.value("types").toArray())
        if (value.toObject().value("kind") == expected.kind)
          return value.toObject();
      return {};
    }();
    if (row.isEmpty()) continue;  // not registered in this process
    require(row.value("admission") == "refused" &&
                row.value("refusal") == expected.reason,
            "A refused class is not refused by its named reason");
  }
  const auto solid = recordFor(catalog, "solid");
  require(solid.value("admission") == "admitted" &&
              solid.value("tag").toInt() == 3 &&
              solid.value("color_params").toArray().size() == 1,
          "The solid class is not admitted with one color");
}

void paging(Context& context) {
  const auto all = allTypes(context);
  const int total = all.value("total").toInt();
  const auto first = types(context, {{"offset", 0}, {"limit", 3}});
  require(first.value("types").toArray().size() == 3 &&
              first.value("next_offset").toInt() == 3 &&
              first.value("total").toInt() == total,
          "A page of three types has the wrong shape");
  const auto last = types(context, {{"offset", total - 1}, {"limit", 128}});
  require(last.value("types").toArray().size() == 1 &&
              last.value("next_offset").isNull(),
          "The last page has a next offset");
  const auto beyond = types(context, {{"offset", total + 5}, {"limit", 8}});
  require(beyond.value("types").toArray().isEmpty() &&
              beyond.value("next_offset").isNull(),
          "A page past the end is not empty");
  const auto raster = allTypes(context, "toonz_raster");
  for (const auto& value : raster.value("types").toArray())
    require(value.toObject().value("palettes").toArray().contains("toonz_raster"),
            "The Toonz raster filter returned another palette's class");
  require(raster.value("total").toInt() < total,
          "The Toonz raster filter removed nothing");
  rejects("method_not_found",
          [&] { executePaletteTypes(context, "palette.nothing", {}); });
}

QJsonObject makeLevel(Context& context, Document& document, const QString& format) {
  return executeScene(context, "level.create",
                      {{"document_id", document.id},
                       {"name", QString("Style types %1 %2").arg(format).arg(document.levels.size())},
                       {"format", format}})
      .toObject();
}

// palette.inspect reports the class of every style it lists, and the
// parameters of a non-solid style read from the style itself.
void inspectReportsTypes(Context& context, Document& document) {
  const auto level = makeLevel(context, document, "vector");
  auto* native =
      document.level(level.value("level_id").toString())->getSimpleLevel();
  TPalette* palette = native->getPalette();
  std::unique_ptr<TColorStyle> centerline(TColorStyle::create(2));
  centerline->setName(L"Centerline");
  const int id = palette->addStyle(centerline.release());
  palette->getPage(0)->addStyle(id);
  const auto result =
      executeDrawing(context, "palette.inspect",
                     {{"document_id", document.id},
                      {"level_id", level.value("level_id")},
                      {"offset", 0},
                      {"limit", 128}})
          .toObject();
  const auto styles = result.value("styles").toArray();
  require(styles.size() == palette->getStyleCount(),
          "palette.inspect lists the wrong number of styles");
  const auto transparent = styles[0].toObject();
  require(transparent.value("kind") == "solid" &&
              transparent.value("paged").toBool() &&
              !transparent.value("removed").toBool() &&
              transparent.value("type").toObject().value("tag") == 3 &&
              transparent.value("colors").toArray().size() == 1 &&
              transparent.value("texture").isNull(),
          "A solid style's type fields are wrong");
  const auto special = styles[id].toObject();
  require(special.value("kind") == "centerline" &&
              special.value("type").toObject().value("admission") ==
                  "admitted" &&
              special.value("editable") == false,
          "A centerline style is not reported with its kind");
  const auto params = special.value("params").toArray();
  require(params.size() == palette->getStyle(id)->getParamCount(),
          "A style's parameters are not all reported");
  for (const auto& value : params)
    require(!value.toObject().value("native_name").toString().isEmpty() &&
                !value.toObject().value("value").isNull(),
            "A style parameter has no name or value");
  std::unique_ptr<TColorStyle> loose(TColorStyle::create(3));
  const int unpaged = palette->addStyle(loose.release());
  const auto afterwards =
      executeDrawing(context, "palette.inspect",
                     {{"document_id", document.id},
                      {"level_id", level.value("level_id")},
                      {"offset", unpaged},
                      {"limit", 1}})
          .toObject();
  const auto removed = afterwards.value("styles").toArray()[0].toObject();
  require(!removed.value("paged").toBool() && removed.value("removed").toBool(),
          "An unpaged style is not reported as removed");
}


const QJsonObject kRed{{"r", 200}, {"g", 30}, {"b", 40}, {"a", 255}};
const QJsonObject kBlue{{"r", 20}, {"g", 40}, {"b", 220}, {"a", 200}};

QJsonObject entry(int index, const QString& name, const QJsonValue& value) {
  return {{"index", index}, {"native_name", name}, {"value", value}};
}

struct Fixture {
  Context& context;
  Document& document;
  QJsonObject level;

  QJsonObject target(const QJsonObject& more = {}) const {
    QJsonObject result{{"document_id", document.id},
                       {"level_id", level.value("level_id")}};
    for (auto it = more.begin(); it != more.end(); ++it)
      result.insert(it.key(), it.value());
    return result;
  }

  TXshSimpleLevel* native() const {
    return document.level(level.value("level_id").toString())
        ->getSimpleLevel();
  }

  QJsonObject call(const QString& method, const QJsonObject& more) const {
    if (method == "palette.create_style")
      return executeDrawing(context, method, target(more)).toObject();
    return executePaletteTypes(context, method, target(more)).toObject();
  }

  QJsonObject inspect(int id) const {
    return executeDrawing(context, "palette.inspect",
                          target({{"offset", id}, {"limit", 1}}))
        .toObject()
        .value("styles")
        .toArray()[0]
        .toObject();
  }

  QString digest() const { return PaletteTypes::paletteDigest(native()->getPalette()); }
};

Fixture fixture(Context& context, Document& document, const QString& format) {
  return {context, document, makeLevel(context, document, format)};
}

QJsonObject furRequest(const QString& name) {
  return {{"name", name},
          {"color", kRed},
          {"kind", "fur"},
          {"params", QJsonArray{entry(0, "Angle", 33.123456789)}},
          {"colors", QJsonArray()}};
}

// A refused request leaves the palette, the revision marker and the level as
// they were.
void refused(const Fixture& f, const QString& method, const QJsonObject& more,
             const QString& code, const QString& reason = QString()) {
  const QString before = f.digest();
  f.context.resetMutationStarted();
  try {
    f.call(method, more);
  } catch (const Error& error) {
    require(error.code == code,
            qPrintable(method + " refused with " + error.code + ", not " +
                       code + ": " + error.message));
    if (!reason.isEmpty())
      require(error.details.value("reason").toString() == reason,
              qPrintable(method + " reason " +
                         error.details.value("reason").toString() + ", not " +
                         reason));
    require(!f.context.mutationStarted() && f.digest() == before,
            "A refused style request changed the palette");
    return;
  }
  throw std::runtime_error(qPrintable(method + " unexpectedly succeeded"));
}

PaletteTypes::Kind const& kind(const QString& name) {
  const auto* row = PaletteTypes::kindOfName(name);
  require(row != nullptr, "Unknown kind in the test");
  return *row;
}

// The palette as the native PLI writer and reader give it back.
TPaletteP throughFile(Context& context, TXshSimpleLevel* level,
                      ToonzScene* scene = nullptr) {
  const PaletteTypes::SceneScope scope(scene);
  const TFilePath path(QDir(context.workspace())
                           .filePath("style-types.pli")
                           .toStdWString());
  {
    TLevelWriterP writer(path);
    writer->setPalette(level->getPalette());
    TVectorImageP image(new TVectorImage());
    image->setPalette(level->getPalette());
    writer->getFrameWriter(TFrameId(1))->save(image);
  }
  TLevelReaderP reader(path);
  return reader->loadInfo()->getPalette();
}

void proceduralCreateAndPersist(const Fixture& f) {
  f.context.resetMutationStarted();
  const auto created = f.call("palette.create_style", furRequest("Fur"));
  require(f.context.mutationStarted() && created.value("native_tag") == 103,
          "A procedural style was not created");
  const int id    = created.value("style_id").toInt();
  const auto info = f.inspect(id);
  require(info.value("kind") == "fur" && info.value("paged").toBool(),
          "The created style has the wrong kind");
  const auto angle = info.value("params").toArray()[0].toObject();
  require(angle.value("native_name") == "Angle" &&
              angle.value("value").toDouble() != 33.123456789 &&
              std::abs(angle.value("value").toDouble() - 33.123456789) < 1e-4,
          "A parameter is not stored as the native format keeps it");
  require(info.value("colors").toArray()[0].toObject() == kRed,
          "The color field is not the first color");
  const auto reopened = throughFile(f.context, f.native());
  require(PaletteTypes::paletteRecord(reopened.getPointer()) ==
              PaletteTypes::paletteRecord(f.native()->getPalette()),
          "The palette differs after the native file round trip");
  DrawingCommon::validatePaletteProfile(f.native()->getPalette(), 65535);
  const auto second = f.call("palette.create_style", furRequest("Fur 2"));
  require(second.value("style_id").toInt() == id + 1,
          "A second style did not take the next id");
}

void createRefusals(const Fixture& f) {
  auto request = furRequest("Bad");
  request.insert("kind", "mypaint");
  refused(f, "palette.create_style", request, "unsupported_style");
  request.insert("kind", "linear_gradient");
  refused(f, "palette.create_style", request, "unsupported_style");
  request.insert("kind", "texture");
  refused(f, "palette.create_style", request, "unsupported_style");
  request = furRequest("Bad");
  request.insert("params", QJsonArray{entry(0, "Angle", 1000)});
  refused(f, "palette.create_style", request, "invalid_params", "out_of_range");
  request = furRequest("Bad");
  request.insert("colors", QJsonArray{QJsonObject{{"index", 0}, {"color", kBlue}}});
  refused(f, "palette.create_style", request, "invalid_params");
  request = furRequest("Bad");
  request.insert("page_index", 5);
  refused(f, "palette.create_style", request, "invalid_params");
  request = furRequest("Bad");
  request.remove("kind");
  refused(f, "palette.create_style", request, "invalid_params");
}

// DRW-09 F3: one bad entry refuses the whole batch and nothing is clamped.
void wrongParamsRefuseTheBatch(const Fixture& f) {
  const QJsonObject target{{"kind", "static"}};
  const auto base = QJsonObject{{"style_id", 2}, {"target", target},
                                {"colors", QJsonArray()}};
  const auto call = [&](const QJsonArray& params, const QString& reason) {
    auto request = base;
    request.insert("params", params);
    refused(f, "palette.style.set_params", request, "invalid_params", reason);
  };
  const auto good = entry(1, "Size", 0.25);
  call({good, entry(0, "Angle", "ninety")}, "wrong_type");
  call({good, entry(0, "Angle", 181)}, "out_of_range");
  call({good, entry(0, "Angle", -0.5)}, "out_of_range");
  call({good, entry(0, "Wrong name", 10)}, "param_name_mismatch");
  call({good, entry(9, "Size", 1)}, "index_out_of_range");
  call({good, entry(1, "Size", 0.5)}, "duplicate_index");
  call({good, entry(0, "Angle", true)}, "wrong_type");
  auto colors = base;
  colors.insert("params", QJsonArray{good});
  colors.insert("colors",
                QJsonArray{QJsonObject{{"index", 3}, {"color", kBlue}}});
  refused(f, "palette.style.set_params", colors, "invalid_params",
          "index_out_of_range");
  require(f.inspect(2).value("params").toArray()[1].toObject().value("value") ==
              1,
          "A refused batch changed the first style");
}

void setParamsEdits(const Fixture& f) {
  const QJsonObject target{{"kind", "static"}};
  QJsonObject request{{"style_id", 2},
                      {"target", target},
                      {"params", QJsonArray{entry(1, "Size", 0.5)}},
                      {"colors", QJsonArray{QJsonObject{{"index", 0}, {"color", kBlue}}}}};
  f.context.resetMutationStarted();
  const auto done = f.call("palette.style.set_params", request);
  require(done.value("changed").toBool() && f.context.mutationStarted(),
          "A parameter edit did not change the palette");
  require(done.value("kind") == "fur" &&
              done.value("palette_digest").toString() == f.digest(),
          "The edit result does not describe the palette");
  const auto info = f.inspect(2);
  require(info.value("params").toArray()[1].toObject().value("value") == 0.5 &&
              info.value("colors").toArray()[0].toObject() == kBlue &&
              info.value("name") == "Fur",
          "The edit did not keep the name or set the values");
  f.context.resetMutationStarted();
  const auto again = f.call("palette.style.set_params", request);
  require(!again.value("changed").toBool() && !f.context.mutationStarted(),
          "An exact repeat changed the palette");
  request.insert("style_id", 1);
  refused(f, "palette.style.set_params", request, "unsupported_style");
  request.insert("style_id", 0);
  refused(f, "palette.style.set_params", request, "invalid_params");
}

TPalette::StyleAnimation animationOf(TPalette* palette, int id) {
  TPalette::StyleAnimation keys;
  for (const int frame : {0, 12}) {
    TPalette::StyleKey key;
    key.style = TColorStyleP(palette->getStyle(id)->clone());
    keys.emplace(frame, key);
  }
  return keys;
}

// A key is edited at its frame; a static edit of an animated style and a type
// replacement that would drop its keys need what they say.
void animatedStyles(const Fixture& f) {
  TPalette* palette = f.native()->getPalette();
  palette->replaceStyleAnimation(2, animationOf(palette, 2),
                                 *palette->getStyle(2));
  const QJsonObject staticTarget{{"kind", "static"}};
  const QJsonObject keyed{{"kind", "key"}, {"frame", 12}};
  const QJsonArray size{entry(1, "Size", 0.75)};
  refused(f, "palette.style.set_params",
          {{"style_id", 2}, {"target", staticTarget}, {"params", size},
           {"colors", QJsonArray()}},
          "invalid_params");
  refused(f, "palette.style.set_params",
          {{"style_id", 2}, {"target", QJsonObject{{"kind", "key"}, {"frame", 5}}},
           {"params", size}, {"colors", QJsonArray()}},
          "missing_key");
  f.call("palette.style.set_params",
         {{"style_id", 2}, {"target", keyed}, {"params", size},
          {"colors", QJsonArray()}});
  palette = f.native()->getPalette();
  require(palette->getStyleAnimation(2).size() == 2,
          "A key edit lost a key");
  const QJsonObject replace{{"style_id", 2},        {"kind", "spray"},
                            {"params", QJsonArray()}, {"colors", QJsonArray()}};
  auto dry = replace;
  dry.insert("dry_run", true);
  f.context.resetMutationStarted();
  const auto plan = f.call("palette.style.replace_type", dry);
  require(!f.context.mutationStarted() &&
              plan.value("losses").toArray() == QJsonArray{"discarded_keys"} &&
              plan.value("discarded_keys").toArray() == QJsonArray({0, 12}) &&
              plan.value("previous_kind") == "fur" &&
              plan.value("kind") == "spray",
          "The dry run did not plan the discarded keys");
  auto commit = replace;
  commit.insert("dry_run", false);
  refused(f, "palette.style.replace_type", commit, "losses_not_accepted");
  commit.insert("plan_digest", plan.value("plan_digest"));
  commit.insert("accept_losses", QJsonArray{"discarded_keys"});
  auto stale = commit;
  stale.insert("plan_digest", "sha256:" + QString(64, '0'));
  refused(f, "palette.style.replace_type", stale, "plan_changed");
  f.call("palette.style.replace_type", commit);
  palette = f.native()->getPalette();
  require(palette->getStyleAnimation(2).empty() &&
              palette->getStyle(2)->getTagId() == kind("spray").tag,
          "The accepted replacement kept keys or the old class");
}

// DRW-09 #2: a recolor keeps the class; a type replacement keeps the id, name,
// page and main color and changes the class.
void recolorIsNotTypeReplacement(const Fixture& f) {
  const auto created = f.call("palette.create_style", furRequest("Moving"));
  const int id       = created.value("style_id").toInt();
  const QJsonObject replace{{"style_id", id},
                            {"kind", "rope"},
                            {"params", QJsonArray()},
                            {"colors", QJsonArray()},
                            {"dry_run", false}};
  const auto done = f.call("palette.style.replace_type", replace);
  const auto info = f.inspect(id);
  require(done.value("changed").toBool() && info.value("kind") == "rope" &&
              info.value("name") == "Moving" &&
              info.value("colors").toArray()[0].toObject() == kRed &&
              done.value("page_index") == 0,
          "A type replacement lost the id, name, page or main color");
  auto same = replace;
  same.insert("kind", "rope");
  refused(f, "palette.style.replace_type", same, "invalid_params");
  auto gradient = replace;
  gradient.insert("kind", "radial_gradient");
  refused(f, "palette.style.replace_type", gradient, "unsupported_style");
  auto solid = replace;
  solid.insert("kind", "solid");
  f.call("palette.style.replace_type", solid);
  require(f.inspect(id).value("kind") == "solid", "A style did not become solid");
  refused(f, "palette.style.set_params",
          {{"style_id", id}, {"target", QJsonObject{{"kind", "static"}}},
           {"params", QJsonArray()}, {"colors", QJsonArray()}},
          "unsupported_style", "solid");
}

void linkedAndLocked(const Fixture& f) {
  const int id = f.call("palette.create_style", furRequest("Linked"))
                     .value("style_id")
                     .toInt();
  TPalette* palette = f.native()->getPalette();
  palette->getStyle(id)->setGlobalName(L"-studio");
  const QJsonObject edit{{"style_id", id},
                         {"target", QJsonObject{{"kind", "static"}}},
                         {"params", QJsonArray{entry(1, "Size", 0.5)}},
                         {"colors", QJsonArray()}};
  refused(f, "palette.style.set_params", edit, "unsupported_style", "linked");
  palette->getStyle(id)->setGlobalName(L"");
  palette->setIsLocked(true);
  refused(f, "palette.style.set_params", edit, "locked");
  refused(f, "palette.create_style", furRequest("Locked"), "locked");
  palette->setIsLocked(false);
}

void persistenceProfile(const Fixture& f) {
  TPalette* palette = f.native()->getPalette();
  DrawingCommon::validatePaletteProfile(palette, 65535);
  std::unique_ptr<TColorStyle> special(TColorStyle::create(1150));
  const int id = palette->addStyle(special.release());
  palette->getPage(0)->addStyle(id);
  try {
    DrawingCommon::validatePaletteProfile(palette, 65535);
    throw std::runtime_error("A refused class passed the persistence profile");
  } catch (const Error& error) {
    require(error.code == "unsupported_style" &&
                error.details.value("reason") == "not_offered_by_editor",
            "The refused class was not named");
  }
  palette->getPage(0)->removeStyle(palette->getPage(0)->search(id));
}

QString writePng(Context& context, const QString& name, QRgb seed,
                 int size = 24) {
  QImage image(size, size, QImage::Format_ARGB32);
  for (int y = 0; y < size; ++y)
    for (int x = 0; x < size; ++x)
      image.setPixel(x, y, qRgba(qRed(seed) + x, qGreen(seed) + y, 40, 255));
  const QString path = QDir(context.workspace()).filePath(name);
  require(image.save(path, "PNG"), "Cannot write the test texture");
  return path;
}

QJsonObject textureRequest(const QString& path) {
  return {{"name", "Texture"}, {"page_index", 0}, {"path", path},
          {"color", kRed},     {"params", QJsonArray()}};
}

QByteArray fileBytes(const QString& path) {
  QFile file(path);
  require(file.open(QIODevice::ReadOnly), "Cannot read a test file");
  return file.readAll();
}

void textureCreation(const Fixture& f) {
  const QString path = writePng(f.context, "texture-a.png", qRgb(10, 20, 0));
  f.context.resetMutationStarted();
  const auto created = f.call("palette.texture_style.create", textureRequest(path));
  require(f.context.mutationStarted() && created.value("kind") == "texture",
          "A texture style was not created");
  const auto texture = created.value("texture").toObject();
  const QString hash = QCryptographicHash::hash(fileBytes(path), QCryptographicHash::Sha256).toHex();
  require(texture.value("file_sha256") == "sha256:" + hash &&
              texture.value("width") == 24 &&
              texture.value("coded_path") ==
                  "$scenefolder/assets/textures/" + hash + ".png",
          "The texture is not pinned by its hash");
  const auto info = f.inspect(created.value("style_id").toInt());
  require(info.value("texture").toObject().value("file_sha256") ==
              texture.value("file_sha256"),
          "palette.inspect does not report the texture file");
  const QString staged = QString::fromStdWString(
      f.document.scene
          ->decodeFilePath(TFilePath(texture.value("coded_path")
                                         .toString()
                                         .toStdWString()))
          .getWideString());
  require(fileBytes(staged) == fileBytes(path),
          "The document's copy differs from the input");
  const auto again = f.call("palette.texture_style.create", textureRequest(path));
  require(again.value("style_id").toInt() == created.value("style_id").toInt() + 1,
          "The same file did not give a second style");
  const auto edit = f.call(
      "palette.style.set_params",
      {{"style_id", created.value("style_id")},
       {"target", QJsonObject{{"kind", "static"}}},
       {"params", QJsonArray{entry(2, "Scale", 2.5), entry(1, "Position", "FIXED")}},
       {"colors", QJsonArray()}});
  require(edit.value("changed").toBool(), "A texture parameter was not set");
  refused(f, "palette.style.set_params",
          {{"style_id", created.value("style_id")},
           {"target", QJsonObject{{"kind", "static"}}},
           {"params", QJsonArray{entry(7, "Load From File", "x.png")}},
           {"colors", QJsonArray()}},
          "invalid_params", "file_param_reserved");
  const auto reopened = throughFile(f.context, f.native(), f.document.scene.get());
  const auto after  = PaletteTypes::paletteRecord(reopened.getPointer());
  const auto before = PaletteTypes::paletteRecord(f.native()->getPalette());
  const auto styles = before.value("styles").toArray();
  for (int index = 0; index < styles.size(); ++index)
    require(after.value("styles").toArray()[index] == styles[index],
            qPrintable(QString("Texture style %1 differs after the native "
                               "file round trip: %2 became %3")
                           .arg(index)
                           .arg(QString::fromUtf8(QJsonDocument(styles[index].toObject()).toJson(QJsonDocument::Compact)),
                                QString::fromUtf8(QJsonDocument(after.value("styles").toArray()[index].toObject()).toJson(QJsonDocument::Compact)))));
  require(after == before,
          "A texture palette differs after the native file round trip");
  DrawingCommon::validatePaletteProfile(f.native()->getPalette(), 65535);
}

void textureRefusals(const Fixture& f) {
  const QString good = writePng(f.context, "texture-b.png", qRgb(90, 20, 0));
  for (const QString& format : {"bmp", "jpg", "tif", "gif"}) {
    const QString path = QDir(f.context.workspace()).filePath("texture." + format);
    QFile file(path);
    require(file.open(QIODevice::WriteOnly) && file.write("BM") == 2,
            "Cannot write a refused format");
    file.close();
    auto request = textureRequest(path);
    refused(f, "palette.texture_style.create", request, "unsupported_format");
  }
  const QString fake = QDir(f.context.workspace()).filePath("fake.png");
  QFile text(fake);
  require(text.open(QIODevice::WriteOnly) && text.write("not a png at all, really") > 0,
          "Cannot write a fake PNG");
  text.close();
  refused(f, "palette.texture_style.create", textureRequest(fake),
          "unsupported_format");
  QByteArray deep = fileBytes(good);
  deep[24] = 16;
  const QString deepPath = QDir(f.context.workspace()).filePath("deep.png");
  QFile deepFile(deepPath);
  require(deepFile.open(QIODevice::WriteOnly) && deepFile.write(deep) == deep.size(),
          "Cannot write a deep PNG");
  deepFile.close();
  refused(f, "palette.texture_style.create", textureRequest(deepPath),
          "unsupported_precision");
  QByteArray wide = fileBytes(good);
  wide[18] = 0x20;  // 8192 pixels wide
  const QString widePath = QDir(f.context.workspace()).filePath("wide.png");
  QFile wideFile(widePath);
  require(wideFile.open(QIODevice::WriteOnly) && wideFile.write(wide) == wide.size(),
          "Cannot write a wide PNG");
  wideFile.close();
  refused(f, "palette.texture_style.create", textureRequest(widePath),
          "resource_limit");
  auto request = textureRequest(good);
  request.insert("params", QJsonArray{entry(7, "Load From File", "x.png")});
  refused(f, "palette.texture_style.create", request, "invalid_params",
          "file_param_reserved");
  request = textureRequest("/nonexistent/texture.png");
  refused(f, "palette.texture_style.create", request, "path_denied");
}

void texturePackageFiles(const Fixture& f) {
  QTemporaryDir directory;
  require(directory.isValid(), "No temporary folder");
  PaletteTypes::writeTextureFiles(*f.document.scene, directory.path());
  const auto files = QDir(directory.filePath("assets/textures")).entryList(QDir::Files);
  require(files.size() == 1,
          "The package did not receive each distinct texture once");
  PaletteTypes::requireTextureFiles(*f.document.scene);
  const auto coded = f.inspect(f.native()->getPalette()->getStyleCount() - 1);
  require(coded.value("kind") == "texture", "The last style is not the texture");
  QFile staged(QDir(f.context.workspace()).filePath("assets/textures/" + files.front()));
  require(staged.exists(), "The staged texture is missing");
  require(staged.open(QIODevice::WriteOnly | QIODevice::Append) &&
              staged.write("x") == 1,
          "Cannot change the staged texture");
  staged.close();
  try {
    PaletteTypes::requireTextureFiles(*f.document.scene);
    throw std::runtime_error("A changed texture file passed the reopen check");
  } catch (const Error& error) {
    require(error.code == "invalid_package" &&
                error.details.value("section") == "textures",
            "A changed texture was not refused by name");
  }
  try {
    PaletteTypes::writeTextureFiles(*f.document.scene, directory.filePath("again"));
    throw std::runtime_error("A changed texture file was saved");
  } catch (const Error& error) {
    require(error.code == "package_write_failed",
            "A changed texture was not refused at save");
  }
}

void rasterPalettesTakeSolidOnly(Context& context, Document& document) {
  const auto raster = fixture(context, document, "toonzRaster");
  auto request      = furRequest("Raster fur");
  refused(raster, "palette.create_style", request, "unsupported_style");
  const auto solid = raster.call("palette.create_style",
                                 {{"name", "Paint"}, {"color", kRed}});
  require(solid.value("native_tag") == 3, "A raster palette refused solid");
  const QString path = writePng(context, "raster-texture.png", qRgb(1, 2, 3));
  refused(raster, "palette.texture_style.create", textureRequest(path),
          "unsupported_style", "palette_kind");
}



std::vector<QString>& usageJobs() {
  static std::vector<QString> ids;
  return ids;
}

// A finished style_usage job over the whole level, as drawing.analysis.submit
// makes it.
QString usageJob(const Fixture& f, const QJsonObject& more = {},
                 bool finish = true) {
  QJsonObject request{{"document_id", f.document.id},
                      {"expected_revision", f.document.revisionText()},
                      {"operation_id", "native-usage"},
                      {"level_id", f.level.value("level_id")},
                      {"check", "style_usage"}};
  for (auto it = more.begin(); it != more.end(); ++it)
    request.insert(it.key(), it.value());
  const auto job = startDrawingAnalysisUnscheduled(f.context, f.document,
                                                   request, AnalysisBudget());
  const QString id = job.value("job_id").toString();
  usageJobs().push_back(id);
  while (finish && stepDrawingAnalysis(f.context, id)) {
  }
  return id;
}

// Each job of a test is released when the test ends: a worker keeps at most 32
// analysis jobs and admits one active job at a time.
void releaseUsageJobs(Context& context) {
  for (const QString& id : usageJobs()) {
    const auto job = jobRegistry(context).require(id);
    if (!job->terminal()) {
      job->cancel();
      while (stepDrawingAnalysis(context, id)) {
      }
    }
    executeJobs(context, "job.discard", {{"job_id", id}});
  }
  usageJobs().clear();
}

QJsonObject remapRequest(const QString& job, const QJsonArray& sources,
                         const QJsonValue& target, bool remove,
                         bool dryRun = false) {
  return {{"style_ids", sources},
          {"to_style_id", target},
          {"remove_sources", remove},
          {"usage_job_id", job},
          {"dry_run", dryRun}};
}

QJsonObject remapCall(const Fixture& f, const QJsonObject& request) {
  return executePaletteTypes(f.context, "palette.style.remap", f.target(request))
      .toObject();
}

constexpr int kSquare[][2] = {{-1, -1}, {0, -1}, {1, -1}, {1, 0}, {1, 1},
                              {0, 1},   {-1, 1}, {-1, 0}, {-1, -1}};

// Two painted squares (styles 3 and 4) bounded by strokes of style 2, and an
// open stroke of style 5.
void drawRemapFixture(const Fixture& f) {
  for (const auto& name : {"Ink", "Paint", "Other", "Open"})
    f.call("palette.create_style",
           {{"name", name}, {"color", kRed}});
  const QJsonObject drawing{{"number", 1}, {"suffix", ""}};
  executeDrawing(f.context, "drawing.create",
                 f.target({{"drawing_id", drawing}, {"format", "vector"}}));
  QJsonArray edits;
  for (const int center : {-30, 30}) {
    QJsonArray points;
    for (const auto& corner : kSquare)
      points.append(QJsonObject{{"x", center + 10 * corner[0]},
                                {"y", 10 * corner[1]},
                                {"thickness", 0.6}});
    edits.append(QJsonObject{{"action", "add"},
                             {"style_id", 2},
                             {"closed", true},
                             {"points", points}});
  }
  edits.append(QJsonObject{
      {"action", "add"},
      {"style_id", 5},
      {"points", QJsonArray{QJsonObject{{"x", -5}, {"y", 30}, {"thickness", 1}},
                            QJsonObject{{"x", 0}, {"y", 35}, {"thickness", 1}},
                            QJsonObject{{"x", 5}, {"y", 30}, {"thickness", 1}}}}});
  const QJsonObject space{{"coordinate_space", "drawing_native"},
                          {"sharing", "all_exposures"}};
  QJsonObject edit = f.target({{"drawing_id", drawing}, {"edits", edits}});
  for (auto it = space.begin(); it != space.end(); ++it)
    edit.insert(it.key(), it.value());
  executeDrawing(f.context, "vector.edit", edit);
  int style = 3;
  for (const int center : {-30, 30}) {
    QJsonObject fill = f.target({{"drawing_id", drawing},
                                 {"x", center},
                                 {"y", 0},
                                 {"style_id", style++}});
    for (auto it = space.begin(); it != space.end(); ++it)
      fill.insert(it.key(), it.value());
    executeDrawing(f.context, "vector.fill", fill);
  }
}

QJsonObject usageOf(const Fixture& f, int style) {
  const auto id    = usageJob(f, {{"style_ids", QJsonArray{style}}});
  const auto result = jobRegistry(f.context).require(id)->result(
      f.context, {{"offset", 0}, {"limit", 64}}).toObject();
  QJsonObject total{{"strokes", 0}, {"regions", 0}};
  for (const auto& row : result.value("rows").toArray()) {
    if (row.toObject().value("row_kind") != "style_usage") continue;
    total.insert("strokes", total.value("strokes").toInt() +
                                row.toObject().value("strokes").toInt());
    total.insert("regions", total.value("regions").toInt() +
                                row.toObject().value("regions").toInt());
  }
  return total;
}

void remapRefusals(const Fixture& f) {
  const QString job = usageJob(f);
  const auto refuse = [&](const QJsonObject& request, const QString& code,
                          const QString& reason) {
    refused(f, "palette.style.remap", request, code, reason);
  };
  refuse(remapRequest(job, {0}, 2, false), "invalid_params", "reserved_style");
  refuse(remapRequest(job, {3}, 1, false), "invalid_params", "reserved_style");
  refuse(remapRequest(job, {3, 3}, 2, false), "invalid_params", "duplicate_style");
  refuse(remapRequest(job, {3}, 3, false), "invalid_params", "target_is_source");
  refuse(remapRequest(job, {3, 40}, 2, false), "invalid_params",
         "index_out_of_range");
  refuse(remapRequest(job, {3}, QJsonValue(), false), "in_use", QString());
  refuse(remapRequest("no-such-job", {3}, 2, false), "unknown_job", QString());
  const QString running = usageJob(f, {}, false);
  refuse(remapRequest(running, {3}, 2, false), "stale_analysis", "incomplete");
  jobRegistry(f.context).require(running)->cancel();
  while (stepDrawingAnalysis(f.context, running)) {
  }
  refuse(remapRequest(usageJob(f, {{"drawing_ids", QJsonArray{QJsonObject{
                                       {"number", 1}, {"suffix", ""}}}}}),
                      {3}, 2, false),
         "stale_analysis", "drawings");
  refuse(remapRequest(usageJob(f, {{"style_ids", QJsonArray{4}}}), {3}, 2,
                      false),
         "stale_analysis", "styles");
  const QString old = job;
  f.document.revision += 1;
  refuse(remapRequest(old, {3}, 2, false), "stale_analysis", "revision");
  f.document.revision -= 1;
  f.native()->getPalette()->getStyle(4)->setGlobalName(L"-studio");
  refuse(remapRequest(job, {4}, 2, false), "unsupported_style", "linked");
  f.native()->getPalette()->getStyle(4)->setGlobalName(L"");
  f.native()->getPalette()->setIsLocked(true);
  refuse(remapRequest(job, {3}, 2, false), "locked", QString());
  f.native()->getPalette()->setIsLocked(false);
  std::unique_ptr<TColorStyle> centerline(TColorStyle::create(2));
  const int stroke = f.native()->getPalette()->addStyle(centerline.release());
  f.native()->getPalette()->getPage(0)->addStyle(stroke);
  refuse(remapRequest(usageJob(f), {3}, stroke, false), "unsupported_style",
         "incompatible_use");
}

void remapAndRemove(const Fixture& f) {
  const int painted3 = usageOf(f, 3).value("regions").toInt();
  const int painted4 = usageOf(f, 4).value("regions").toInt();
  require(painted3 == 1 && painted4 == 1,
          "The fixture does not paint one region with each style");
  const int strokes = TVectorImageP(f.native()->getFrame(TFrameId(1), false))
                          ->getStrokeCount();
  const QString job = usageJob(f);
  auto dry          = remapRequest(job, {3}, 4, false, true);
  f.context.resetMutationStarted();
  const auto plan = remapCall(f, dry);
  require(!f.context.mutationStarted() && plan.value("dry_run").toBool() &&
              plan.value("affected_total") == 1 &&
              plan.value("usage_complete").toBool() &&
              plan.value("scope") == "whole_level" &&
              plan.value("losses").toArray().isEmpty(),
          "The dry run did not plan a merge of one region");
  auto commit = remapRequest(job, {3}, 4, false);
  const auto done = remapCall(f, commit);
  require(done.value("changed").toBool() && usageOf(f, 3).value("regions") == 0 &&
              usageOf(f, 4).value("regions") == painted3 + painted4,
          "The merge did not move the region to the target style");
  require(TVectorImageP(f.native()->getFrame(TFrameId(1), false))
                  ->getStrokeCount() == strokes,
          "A merge changed the strokes");
  require(f.native()->getPalette()->getStylePage(3) != nullptr,
          "A remap without removal unpaged its source");
  f.document.revision += 1;
  const QString fresh = usageJob(f);
  auto remove         = remapRequest(fresh, {3}, QJsonValue(), true);
  refused(f, "palette.style.remap", remove, "losses_not_accepted");
  const auto preview = remapCall(f, remapRequest(fresh, {3}, QJsonValue(), true, true));
  require(preview.value("losses").toArray() == QJsonArray{"removed_style"} &&
              preview.value("removed_style_ids").toArray() == QJsonArray{3},
          "Removal did not plan the removed style");
  remove.insert("plan_digest", preview.value("plan_digest"));
  remove.insert("accept_losses", QJsonArray{"removed_style"});
  const int count = f.native()->getPalette()->getStyleCount();
  remapCall(f, remove);
  TPalette* palette = f.native()->getPalette();
  require(palette->getStyleCount() == count && palette->getStylePage(3) == nullptr &&
              PaletteTypes::isTombstone(*palette->getStyle(3)),
          "A removed style is not an unpaged tombstone in its own slot");
  require(f.inspect(3).value("removed").toBool() &&
              f.inspect(3).value("kind") == "solid",
          "palette.inspect does not report the tombstone");
  DrawingCommon::validatePaletteProfile(palette, 65535);
  PaletteTypes::requireTombstonesUnused(*f.native());
  const auto reopened = throughFile(f.context, f.native());
  const auto after  = PaletteTypes::paletteRecord(reopened.getPointer());
  const auto before = PaletteTypes::paletteRecord(palette);
  require(after == before,
          qPrintable(QString("A tombstone does not survive the native file "
                             "round trip: %1 became %2")
                         .arg(QString::fromUtf8(QJsonDocument(before.value("styles").toArray()).toJson(QJsonDocument::Compact)).left(120),
                              QString::fromUtf8(QJsonDocument(after).toJson(QJsonDocument::Compact)))
                         .left(1900)));
  const int next = f.call("palette.create_style", {{"name", "Next"}, {"color", kRed}})
                       .value("style_id")
                       .toInt();
  require(next == count, "A new style reused a removed slot");
}

}  // namespace

void runAutomationPaletteTypesTests(Context& context) {
  auto scene = std::make_unique<ToonzScene>();
  scene->setScenePath(TFilePath(
      QDir(context.workspace()).filePath("style-types.tnz").toStdWString()));
  auto& document = context.addDocument(std::move(scene));
  catalogMatchesFactory(context);
  refusalsAreListedByName(context);
  paging(context);
  inspectReportsTypes(context, document);
  const auto styles = fixture(context, document, "vector");
  proceduralCreateAndPersist(styles);
  createRefusals(styles);
  wrongParamsRefuseTheBatch(styles);
  setParamsEdits(styles);
  animatedStyles(styles);
  recolorIsNotTypeReplacement(styles);
  linkedAndLocked(styles);
  persistenceProfile(fixture(context, document, "vector"));
  rasterPalettesTakeSolidOnly(context, document);
  textureCreation(styles);
  textureRefusals(styles);
  texturePackageFiles(styles);
  const auto remapping = fixture(context, document, "vector");
  drawRemapFixture(remapping);
  remapRefusals(remapping);
  remapAndRemove(remapping);
  releaseUsageJobs(context);
  context.removeDocument(document.id);
}

}  // namespace GroundzeroAutomation
