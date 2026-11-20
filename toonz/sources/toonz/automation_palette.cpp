#include "automation_drawing_common.h"
#include "automation_color_model.h"
#include "automation_palette_links.h"
#include "automation_palette_types.h"
#include "automation_gradient.h"
#include "automation_style_keys.h"

#include "tcolorstyles.h"
#include "tpalette.h"
#include "tsimplecolorstyles.h"
#include "toonz/toonzscene.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <algorithm>
#include <memory>
#include <set>
#include <typeinfo>
#include <vector>

namespace GroundzeroAutomation {
namespace DrawingCommon {

QJsonObject styleJson(TPalette* palette, int id);

namespace {

TPixel32 styleColor(const QJsonObject& params) {
  if (!params.value("color").isObject())
    invalid("color must be an RGBA8 object");
  const auto value = params.value("color").toObject();
  keys(value, {"r", "g", "b", "a"});
  return color(value, false);
}

}  // namespace

QJsonObject styleJson(TPalette* palette, int id) {
  auto* style = palette->getStyle(id);
  QJsonArray keyframes;
  QJsonArray animation;
  const auto keys = palette->getStyleAnimation(id);
  if (keys.size() > 4096)
    throw Error("resource_limit", "Style inspection exceeds 4096 keyframes");
  for (const auto& entry : keys) {
    keyframes.append(entry.first);
    QJsonObject key{
        {"frame", entry.first},
        {"value", StyleKeys::styleValue(*entry.second.style)},
        {"timing", StyleKeys::timingName(entry.second.interpolation.timing)},
        {"color_space",
         StyleKeys::spaceName(entry.second.interpolation.space)}};
    if (entry.second.style->hasMainColor())
      key.insert("color", colorJson(entry.second.style->getMainColor()));
    animation.append(key);
  }
  QJsonObject result{
      {"style_id", id},
      {"name", QString::fromStdWString(style->getName())},
      {"native_tag", style->getTagId()},
      {"keyframes", keyframes},
      {"animation", animation},
      {"animated", !keys.empty()},
      {"static_value",
       keys.empty() ? QJsonValue(StyleKeys::styleValue(*style)) : QJsonValue()},
      {"editable", typeid(*style) == typeid(TSolidColorStyle)}};
  if (style->hasMainColor())
    result.insert("color", colorJson(style->getMainColor()));
  return result;
}

namespace {

QJsonObject inspectPalette(Context&, Document& document,
                           const QJsonObject& params) {
  auto* palette    = paletteFor(simpleLevel(document, params));
  const int offset = integerParam(params, "offset", 0, kMaxStyles, 0);
  const int limit  = integerParam(params, "limit", 1, 128, 32);
  const int total  = palette->getStyleCount();
  const int end    = std::min(offset + limit, total);
  QJsonArray styles;
  for (int id = offset; id < end; ++id) {
    auto style = styleJson(palette, id);
    const auto types = PaletteTypes::inspectFields(palette, id, document.scene.get());
    for (auto it = types.begin(); it != types.end(); ++it)
      style.insert(it.key(), it.value());
    styles.append(style);
  }
  return {{"styles", styles},
          {"total", total},
          {"next_offset", end < total ? QJsonValue(end) : QJsonValue()},
          {"locked", palette->isLocked()},
          {"color_space", "rgba8_straight_native"},
          {"frame_base", 0},
          {"sharing", "whole_level"}};
}

QString styleName(const QJsonObject& params) {
  const QString name = requiredString(params, "name");
  if (name.size() > 128 || name.startsWith('|') || name.contains(QChar::Null))
    invalid(
        "Style names must have at most 128 characters, contain no NUL, and "
        "not begin with the native studio-palette marker |");
  return name;
}

QJsonObject createStyle(Context& context, Document& document,
                        const QJsonObject& params) {
  auto* level        = simpleLevel(document, params);
  auto* palette      = paletteFor(level, true);
  const auto rgba    = styleColor(params);
  const QString name = styleName(params);
  if (params.value("kind").toString("solid") != "solid")
    return PaletteTypes::createProcedural(context, document, params, name,
                                          rgba);
  if (params.contains("params") || params.contains("colors"))
    invalid("A solid style takes color only; name a kind to set parameters");
  if (palette->getStyleCount() >= kMaxStyles)
    throw Error("resource_limit", "Palette already contains 4096 styles");
  requireAssetGrowth(*document.scene, AutomationStyleBytes);
  std::unique_ptr<TColorStyle> style(new TSolidColorStyle(rgba));
  style->setName(name.toStdWString());
  const int pageIndex =
      palette->getPageCount() && params.contains("page_index")
          ? integer(params, "page_index", 0, palette->getPageCount() - 1)
          : 0;
  context.markMutationStarted();
  const int id = palette->addStyle(style.release());
  auto* page   = palette->getPageCount() ? palette->getPage(pageIndex)
                                         : palette->addPage(L"Colors");
  page->addStyle(id);
  palette->setDirtyFlag(true);
  level->setDirtyFlag(true);
  return styleJson(palette, id);
}

// The editor refreshes an on (+) linked style from its studio palette when it
// loads the level, which would discard the edit (library-palettes slice 2).
void requireUnlinkedEdit(const TColorStyle& style, int id) {
  const std::wstring global = style.getGlobalName();
  if (!global.empty() && global[0] == L'+')
    throw Error("unsupported_style",
                "The style is linked to a studio palette; switch the link off "
                "with palette.link.set before editing its color",
                {{"style_id", id}, {"link", "on"}});
}

TColorStyle* solidEditableStyle(TPalette* palette, int id) {
  if (id == 0) invalid("The transparent style at index zero cannot be changed");
  auto* style = palette->getStyle(id);
  if (typeid(*style) != typeid(TSolidColorStyle))
    throw Error("unsupported_style",
                "Only native solid color styles can be edited");
  return style;
}

// A style rename and clone admit: solid, or a linear or radial gradient
// (drawing-tools G2).
TColorStyle* copyableStyle(TPalette* palette, int id) {
  if (id == 0) invalid("The transparent style at index zero cannot be changed");
  auto* style = palette->getStyle(id);
  if (typeid(*style) != typeid(TSolidColorStyle) &&
      !Gradients::isGradient(*style))
    throw Error("unsupported_style",
                "Only solid and gradient styles can be renamed or cloned");
  return style;
}

bool sameStyleColor(TPalette* palette, int id, const QJsonObject& params,
                    const TPixel32& color, int maximumFrame) {
  const auto keys = palette->getStyleAnimation(id);
  if (!params.contains("keyframe"))
    return keys.empty() && palette->getStyle(id)->getMainColor() == color;
  const int frame = integer(params, "keyframe", 0, maximumFrame);
  const auto key  = keys.find(frame);
  if (key == keys.end()) return false;
  const auto* style = key->second.style.getPointer();
  return typeid(*style) == typeid(TSolidColorStyle) &&
         style->getMainColor() == color;
}

void requirePaletteKeyGrowth(ToonzScene& scene, TPalette* palette, int id,
                             const QJsonObject& params, int maximumFrame) {
  if (!params.contains("keyframe")) return;
  const int frame = integer(params, "keyframe", 0, maximumFrame);
  if (!palette->isKeyframe(id, frame))
    requireAssetGrowth(scene, AutomationStyleBytes);
}

QJsonObject updateStyle(Context& context, Document& document,
                        const QJsonObject& params) {
  auto* level     = simpleLevel(document, params);
  auto* palette   = paletteFor(level, true);
  const int id    = styleId(params, palette);
  auto* style     = solidEditableStyle(palette, id);
  const auto rgba = styleColor(params);
  requireUnlinkedEdit(*style, id);
  const int maximumFrame =
      level->getType() == PLI_XSHLEVEL ? kMaxVectorFrame : 999999;
  requirePaletteKeyGrowth(*document.scene, palette, id, params, maximumFrame);
  if (sameStyleColor(palette, id, params, rgba, maximumFrame))
    return styleJson(palette, id);
  auto animation = palette->getStyleAnimation(id);
  std::unique_ptr<TColorStyle> updated(style->clone());
  updated->setMainColor(rgba);
  if (params.contains("keyframe")) {
    const int frame = integer(params, "keyframe", 0, maximumFrame);
    auto found      = animation.find(frame);
    if (found == animation.end()) {
      if (animation.size() >= 4096)
        throw Error("resource_limit", "Style has too many keyframes");
      TPalette::StyleKey key;
      key.style = TColorStyleP(updated->clone());
      animation.emplace(frame, std::move(key));
    } else {
      std::unique_ptr<TColorStyle> key(found->second.style->clone());
      const auto* keyStyle = key.get();
      if (typeid(*keyStyle) != typeid(TSolidColorStyle))
        throw Error("unsupported_style",
                    "The selected keyframe is not a solid color style");
      key->setMainColor(rgba);
      found->second.style = TColorStyleP(key.release());
    }
  } else if (!animation.empty()) {
    invalid(
        "An animated style requires an explicit zero-based keyframe target");
  }
  context.markMutationStarted();
  palette->replaceStyleAnimation(id, animation, *updated);
  // As the editor does: a color edit marks a studio-palette copy as edited.
  if (!style->getOriginalName().empty()) style->setIsEditedFlag(true);
  style->invalidateIcon();
  palette->setDirtyFlag(true);
  level->setDirtyFlag(true);
  return styleJson(palette, id);
}

bool validPageName(const QString& name, bool vectorFirstPage) {
  return !name.isEmpty() && name.size() <= 128 && !name.contains(QChar::Null) &&
         !(vectorFirstPage && name.startsWith("refimage"));
}

QString pageName(const QJsonObject& params, bool vectorFirstPage) {
  const QString name = requiredString(params, "name");
  if (!validPageName(name, vectorFirstPage))
    invalid(
        "Page names must have 1..128 characters and no NUL; vector page "
        "zero cannot begin with the native refimage marker");
  return name;
}

QJsonObject pagesJson(TPalette* palette) {
  QJsonArray pages;
  for (int index = 0; index < palette->getPageCount(); ++index) {
    const auto* page = palette->getPage(index);
    QJsonArray ids;
    for (int position = 0; position < page->getStyleCount(); ++position)
      ids.append(page->getStyleId(position));
    pages.append(QJsonObject{{"page_index", index},
                             {"name", QString::fromStdWString(page->getName())},
                             {"style_ids", ids}});
  }
  return {{"pages", pages},
          {"page_count", palette->getPageCount()},
          {"style_count", palette->getStyleCount()},
          {"sharing", "whole_level"},
          {"indices", "zero_based_at_document_revision"}};
}

QJsonObject inspectPages(Context&, Document& document,
                         const QJsonObject& params) {
  return pagesJson(paletteFor(simpleLevel(document, params)));
}

}  // namespace

void publishPalette(Context& context, TXshSimpleLevel* level,
                    const TPaletteP& palette) {
  std::vector<TImageP> drawings;
  for (const auto& frame : level->getFids())
    drawings.push_back(imageFor(level, frame));
  context.markMutationStarted();
  level->setPalette(palette.getPointer());
  for (const auto& drawing : drawings)
    drawing->setPalette(palette.getPointer());
  palette->setDirtyFlag(true);
  level->setDirtyFlag(true);
}

namespace {

QJsonObject createPage(Context& context, Document& document,
                       const QJsonObject& params) {
  auto* level        = simpleLevel(document, params);
  auto* original     = paletteFor(level, true);
  const QString name = pageName(params, false);
  if (original->getPageCount() >= kMaxPages)
    throw Error("resource_limit", "Palette already contains 128 pages");
  requireAssetGrowth(*document.scene, AutomationPageBytes);
  const TPaletteP palette(original->clone());
  palette->addPage(name.toStdWString());
  publishPalette(context, level, palette);
  return pagesJson(palette.getPointer());
}

QJsonObject renamePage(Context& context, Document& document,
                       const QJsonObject& params) {
  auto* level    = simpleLevel(document, params);
  auto* original = paletteFor(level, true);
  const int index =
      integer(params, "page_index", 0, original->getPageCount() - 1);
  const QString name =
      pageName(params, index == 0 && level->getType() == PLI_XSHLEVEL);
  if (original->getPage(index)->getName() == name.toStdWString())
    return pagesJson(original);
  requireAssetGrowth(*document.scene, 0);
  const TPaletteP palette(original->clone());
  palette->getPage(index)->setName(name.toStdWString());
  publishPalette(context, level, palette);
  return pagesJson(palette.getPointer());
}

QJsonObject movePage(Context& context, Document& document,
                     const QJsonObject& params) {
  auto* level           = simpleLevel(document, params);
  auto* original        = paletteFor(level, true);
  const int last        = original->getPageCount() - 1;
  const int index       = integer(params, "page_index", 1, last);
  const int destination = integer(params, "to_index", 1, last);
  if (index == destination) return pagesJson(original);
  requireAssetGrowth(*document.scene, 0);
  const TPaletteP palette(original->clone());
  palette->movePage(palette->getPage(index), destination);
  publishPalette(context, level, palette);
  return pagesJson(palette.getPointer());
}

QJsonObject removePage(Context& context, Document& document,
                       const QJsonObject& params) {
  auto* level    = simpleLevel(document, params);
  auto* original = paletteFor(level, true);
  const int index =
      integer(params, "page_index", 1, original->getPageCount() - 1);
  if (original->getPage(index)->getStyleCount() != 0)
    throw Error("page_not_empty", "Move the page's styles before removing it");
  requireAssetGrowth(*document.scene, -AutomationPageBytes);
  const TPaletteP palette(original->clone());
  palette->erasePage(index);
  publishPalette(context, level, palette);
  return pagesJson(palette.getPointer());
}

QJsonObject moveStyle(Context& context, Document& document,
                      const QJsonObject& params) {
  auto* level    = simpleLevel(document, params);
  auto* original = paletteFor(level, true);
  const int id   = styleId(params, original);
  if (id == 0) invalid("The transparent style must remain first on page zero");
  const int destination =
      integer(params, "page_index", 0, original->getPageCount() - 1);
  auto* source = original->getStylePage(id);
  if (!source)
    throw Error("unsupported_palette", "The style has no native page");
  const auto* targetPage = original->getPage(destination);
  const int last = targetPage->getStyleCount() - (source == targetPage ? 1 : 0);
  const int position =
      integer(params, "position", destination == 0 ? 1 : 0, last);
  if (source == targetPage && source->search(id) == position)
    return pagesJson(original);
  requireAssetGrowth(*document.scene, 0);
  const TPaletteP palette(original->clone());
  auto* current = palette->getStylePage(id);
  current->removeStyle(current->search(id));
  palette->getPage(destination)->insertStyle(position, id);
  publishPalette(context, level, palette);
  return pagesJson(palette.getPointer());
}

TPalette::StyleAnimation namedAnimation(TPalette* palette, int id,
                                        const std::wstring& name) {
  auto animation = palette->getStyleAnimation(id);
  for (auto& entry : animation) {
    TColorStyleP style(entry.second.style->clone());
    style->setName(name);
    entry.second.style = style;
  }
  return animation;
}

QJsonObject renameStyle(Context& context, Document& document,
                        const QJsonObject& params) {
  auto* level        = simpleLevel(document, params);
  auto* original     = paletteFor(level, true);
  const int id       = styleId(params, original);
  const auto* source = copyableStyle(original, id);
  const auto name    = styleName(params).toStdWString();
  if (!source->getGlobalName().empty() && !name.empty() && name[0] == L'@')
    throw Error("unsupported_style",
                "A linked style's name cannot begin with @: the native file "
                "would read it as the original name",
                {{"style_id", id}});
  if (source->getName() == name) return styleJson(original, id);
  requireAssetGrowth(*document.scene, 0);
  const TPaletteP palette(original->clone());
  const auto animation = namedAnimation(palette.getPointer(), id, name);
  TColorStyleP renamed(source->clone());
  renamed->setName(name);
  palette->replaceStyleAnimation(id, animation, *renamed);
  palette->getStyle(id)->setName(name);
  publishPalette(context, level, palette);
  return styleJson(palette.getPointer(), id);
}

QJsonObject cloneStyle(Context& context, Document& document,
                       const QJsonObject& params) {
  auto* level        = simpleLevel(document, params);
  auto* original     = paletteFor(level, true);
  const int sourceId = styleId(params, original);
  const auto* source = copyableStyle(original, sourceId);
  const auto name    = styleName(params).toStdWString();
  const int page =
      integer(params, "page_index", 0, original->getPageCount() - 1);
  if (original->getStyleCount() >= kMaxStyles)
    throw Error("resource_limit", "Palette already contains 4096 styles");
  const qint64 snapshots = qint64(original->getKeyframeCount(sourceId)) + 1;
  requireAssetGrowth(*document.scene, snapshots * AutomationStyleBytes);
  const TPaletteP palette(original->clone());
  const auto animation = namedAnimation(original, sourceId, name);
  std::unique_ptr<TColorStyle> copied(source->clone());
  copied->setName(name);
  copied->setGlobalName(L"");
  copied->setOriginalName(L"");
  copied->setIsEditedFlag(false);
  const int id = palette->addStyle(copied.release());
  if (id < 0)
    throw Error("resource_limit", "Native palette refused the copied style");
  palette->getPage(page)->addStyle(id);
  TColorStyleP unkeyed(palette->getStyle(id)->clone());
  palette->replaceStyleAnimation(id, animation, *unkeyed);
  palette->getStyle(id)->setName(name);
  publishPalette(context, level, palette);
  return styleJson(palette.getPointer(), id);
}

void validateStyleProfile(const TColorStyle* style, bool vectorPalette,
                          int id) {
  const QString problem = PaletteTypes::admissionProblem(style, vectorPalette);
  // A linked style is admitted on the palette-link rules instead: a solid
  // style whose link names hold.
  if (problem.isEmpty() ||
      (problem == "linked" && typeid(*style) == typeid(TSolidColorStyle))) {
    validateStyleLinkProfile(*style);
    return;
  }
  throw Error("unsupported_style",
              "Persistence admits only styles of the styles-v1 profile, "
              "linked ones solid, with parameters inside their ranges: "
              "style " +
                  QString::number(id) + " is refused (" + problem + ")",
              {{"style_id", id}, {"reason", problem}});
}

void validateAnimatedStyleProfile(TPalette* palette, int id, int maximumFrame) {
  const bool vectorPalette = maximumFrame == kMaxVectorFrame;
  validateStyleProfile(palette->getStyle(id), vectorPalette, id);
  if (palette->getKeyframeCount(id) > 4096)
    throw Error("resource_limit", "A style has more than 4096 keyframes");
  const auto keys = palette->getStyleAnimation(id);
  for (const auto& key : keys) {
    if (key.first < 0 || key.first > maximumFrame)
      throw Error("unsupported_palette",
                  "A palette keyframe exceeds its native level format range");
    validateStyleProfile(key.second.style.getPointer(), vectorPalette, id);
    if (key.second.style->getTagId() != palette->getStyle(id)->getTagId())
      throw Error("unsupported_style",
                  "A style's keys must all be of the style's class");
  }
}

void validatePageStyles(TPalette* palette, const TPalette::Page* page,
                        std::set<int>& seen) {
  for (int index = 0; index < page->getStyleCount(); ++index) {
    const int id = page->getStyleId(index);
    if (id < 0 || id >= palette->getStyleCount() || !seen.insert(id).second ||
        palette->getStylePage(id) != page)
      throw Error("unsupported_palette",
                  "Palette page membership is inconsistent");
  }
}

void validatePalettePages(TPalette* palette, bool vectorPalette) {
  if (palette->getPageCount() < 1 || palette->getPageCount() > kMaxPages)
    throw Error("unsupported_palette",
                "Persistence admits 1..128 palette pages");
  if (palette->getPage(0)->getStyleId(0) != 0)
    throw Error("unsupported_palette",
                "Transparent style zero must be first on page zero");
  std::set<int> seen;
  for (int index = 0; index < palette->getPageCount(); ++index) {
    const auto* page = palette->getPage(index);
    if (!validPageName(QString::fromStdWString(page->getName()),
                       vectorPalette && index == 0))
      throw Error("unsupported_palette",
                  "A palette page name cannot be preserved natively");
    validatePageStyles(palette, page, seen);
  }
  for (int id = 0; id < palette->getStyleCount(); ++id)
    if (!seen.count(id) && (!PaletteTypes::isTombstone(*palette->getStyle(id)) ||
                            palette->getKeyframeCount(id) > 0))
      throw Error("unsupported_palette",
                  "Unpaged styles are outside the persistence profile unless "
                  "palette.style.remap removed them");
}

}  // namespace

void validatePaletteProfile(TPalette* palette, int maximumFrame) {
  if (!palette) return;
  if (palette->getStyleCount() > kMaxStyles || palette->getRefImg() ||
      !colorModelAdmitted(*palette) || !palette->getGlobalName().empty())
    throw Error("unsupported_palette",
                "Palette exceeds limits or refers to an external asset");
  validatePalettePages(palette, maximumFrame == kMaxVectorFrame);
  for (int id = 0; id < palette->getStyleCount(); ++id)
    validateAnimatedStyleProfile(palette, id, maximumFrame);
}

void paletteCatalog(QJsonArray& tools) {
  auto properties = target(false);
  properties.insert("offset", range(0, kMaxStyles));
  properties.insert("limit", range(1, 128));
  tools.append(
      operation("palette.inspect",
                "Read level palette styles with their class (kind, native tag, "
                "admission), typed parameters and colors, page membership and "
                "zero-based animation keys",
                properties, {"document_id", "level_id"}));
  properties = target(false);
  properties.insert("color", rgbaSchema());
  properties.insert(
      "name", QJsonObject{{"type", "string"},
                          {"minLength", 1},
                          {"maxLength", 128},
                          {"pattern", "^[^|\\x00][^\\x00]*$"},
                          {"description",
                           "Unicode style name without NUL or a leading |"}});
  const auto typed = PaletteTypes::createInputProperties();
  for (auto it = typed.begin(); it != typed.end(); ++it)
    properties.insert(it.key(), it.value());
  tools.append(operation(
      "palette.create_style",
      "Add a style to a page (default page zero). The kind is solid by "
      "default; a procedural kind of palette.style_types takes its "
      "parameters and further colors in params and colors, with color as "
      "its first color",
      properties, {"document_id", "level_id", "color", "name"}, true));
  properties.remove("name");
  for (const auto& key : typed.keys()) properties.remove(key);
  properties.insert("style_id", range(1, kMaxStyles - 1));
  auto keyframe = range(0, 999999);
  keyframe.insert("description",
                  "Zero-based palette frame: 0..65535 for vector PLI, "
                  "0..999999 for Toonz raster");
  properties.insert("keyframe", keyframe);
  tools.append(operation(
      "palette.update_style",
      "Edit a solid style for the whole level; animated "
      "styles require a zero-based keyframe and preserve other "
      "keys/interpolation",
      properties, {"document_id", "level_id", "style_id", "color"}, true));
}

void palettePageCatalog(QJsonArray& tools) {
  auto properties = target(false);
  const QJsonArray targetRequired{"document_id", "level_id"};
  tools.append(
      operation("palette.pages",
                "Inspect page order and membership; style IDs remain stable",
                properties, targetRequired));
  properties.insert("name", QJsonObject{{"type", "string"},
                                        {"minLength", 1},
                                        {"maxLength", 128},
                                        {"pattern", "^[^\\x00]+$"}});
  tools.append(operation("palette.page.create",
                         "Append an empty native palette page", properties,
                         {"document_id", "level_id", "name"}, true));
  properties.insert("page_index", range(0, kMaxPages - 1));
  tools.append(operation(
      "palette.page.rename",
      "Rename a page; vector page zero cannot begin with refimage", properties,
      {"document_id", "level_id", "page_index", "name"}, true));
  properties.remove("name");
  properties.insert("page_index", range(1, kMaxPages - 1));
  tools.append(operation(
      "palette.page.remove", "Remove an empty page other than pinned page zero",
      properties, {"document_id", "level_id", "page_index"}, true));
  properties.insert("to_index", range(1, kMaxPages - 1));
  tools.append(operation(
      "palette.page.move", "Move a page; page zero stays first", properties,
      {"document_id", "level_id", "page_index", "to_index"}, true));
  properties.remove("to_index");
  properties.insert("page_index", range(0, kMaxPages - 1));
  properties.insert("style_id", range(1, kMaxStyles - 1));
  properties.insert("position", range(0, kMaxStyles - 1));
  tools.append(operation(
      "palette.style.move",
      "Move a style without changing its ID or keys; position is its final "
      "zero-based position and transparent style zero stays first on page zero",
      properties,
      {"document_id", "level_id", "style_id", "page_index", "position"}, true));
}

void paletteStyleCatalog(QJsonArray& tools) {
  auto properties = target(false);
  properties.insert("style_id", range(1, kMaxStyles - 1));
  properties.insert("name", QJsonObject{{"type", "string"},
                                        {"minLength", 1},
                                        {"maxLength", 128},
                                        {"pattern", "^[^|\\x00][^\\x00]*$"}});
  tools.append(operation(
      "palette.rename_style",
      "Rename a solid or gradient style and every animation key snapshot",
      properties, {"document_id", "level_id", "style_id", "name"}, true));
  properties.insert("page_index", range(0, kMaxPages - 1));
  tools.append(operation(
      "palette.clone_style",
      "Append an independent solid or gradient style with all animation keys "
      "to a page; "
      "existing style IDs and artwork references stay unchanged",
      properties, {"document_id", "level_id", "style_id", "name", "page_index"},
      true));
}

void addPaletteHandlers(DrawingHandlers& handlers) {
  handlers.insert({{"palette.inspect", inspectPalette},
                   {"palette.create_style", createStyle},
                   {"palette.update_style", updateStyle},
                   {"palette.pages", inspectPages},
                   {"palette.page.create", createPage},
                   {"palette.page.rename", renamePage},
                   {"palette.page.move", movePage},
                   {"palette.page.remove", removePage},
                   {"palette.style.move", moveStyle},
                   {"palette.rename_style", renameStyle},
                   {"palette.clone_style", cloneStyle}});
}

}  // namespace DrawingCommon
}  // namespace GroundzeroAutomation
