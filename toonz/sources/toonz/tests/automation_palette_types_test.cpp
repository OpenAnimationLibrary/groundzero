#include "automation.h"
#include "automation_palette_types.h"

#include "tcolorstyles.h"
#include "tpalette.h"
#include "toonz/toonzscene.h"
#include "toonz/txshsimplelevel.h"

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
                       {"name", "Style types " + format},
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

}  // namespace

void runAutomationPaletteTypesTests(Context& context) {
  auto& document = context.addDocument(std::make_unique<ToonzScene>());
  catalogMatchesFactory(context);
  refusalsAreListedByName(context);
  paging(context);
  inspectReportsTypes(context, document);
  context.removeDocument(document.id);
}

}  // namespace GroundzeroAutomation
