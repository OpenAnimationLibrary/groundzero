#include "automation.h"
#include "automation_drawing_common.h"
#include "automation_palette_types.h"

#include "tcolorstyles.h"
#include "tlevel.h"
#include "tlevel_io.h"
#include "tvectorimage.h"
#include "tpalette.h"
#include "toonz/toonzscene.h"
#include "toonz/txshsimplelevel.h"

#include <QDir>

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
TPaletteP throughFile(Context& context, TXshSimpleLevel* level) {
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

void rasterPalettesTakeSolidOnly(Context& context, Document& document) {
  const auto raster = fixture(context, document, "toonzRaster");
  auto request      = furRequest("Raster fur");
  refused(raster, "palette.create_style", request, "unsupported_style");
  const auto solid = raster.call("palette.create_style",
                                 {{"name", "Paint"}, {"color", kRed}});
  require(solid.value("native_tag") == 3, "A raster palette refused solid");
}

}  // namespace

void runAutomationPaletteTypesTests(Context& context) {
  auto& document = context.addDocument(std::make_unique<ToonzScene>());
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
  persistenceProfile(styles);
  rasterPalettesTakeSolidOnly(context, document);
  context.removeDocument(document.id);
}

}  // namespace GroundzeroAutomation
