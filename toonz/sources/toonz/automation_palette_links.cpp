#include "automation_palette_links.h"

#include "automation_drawing.h"
#include "automation_drawing_common.h"
#include "automation_shared.h"

#include "tcolorstyles.h"
#include "tpalette.h"
#include "tsimplecolorstyles.h"
#include "toonz/toonzscene.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <map>
#include <memory>
#include <typeinfo>
#include <vector>

namespace GroundzeroAutomation {
using namespace DrawingCommon;
namespace {

constexpr int LinkPage    = 128;
constexpr int ResolvedIds = 16;
constexpr int MaxSources  = 16;

QString text(const std::wstring& value) {
  return QString::fromStdWString(value);
}

// The parsed native global name of one style.
struct Link final {
  // none, on, off, source or malformed.
  QString state;
  QString paletteId;
  int sourceStyle = -1;
};

Link parseLink(const TColorStyle& style, const TPalette& palette) {
  static const QRegularExpression grammar(QRegularExpression::anchoredPattern(
      "([+-])([0-9A-Za-z_]{1,64})-([0-9]{1,4})"));
  const QString global = text(style.getGlobalName());
  if (global.isEmpty()) return {"none", {}, -1};
  const auto match = grammar.match(global);
  if (!match.hasMatch() || match.captured(3).toInt() > 4095)
    return {"malformed", {}, -1};
  const QString id = match.captured(2);
  const bool on    = match.captured(1) == "+";
  const bool own   = !on && id == text(palette.getGlobalName());
  return {on ? "on" : own ? "source" : "off", id, match.captured(3).toInt()};
}

QJsonValue nullable(const QString& value) {
  return value.isEmpty() ? QJsonValue() : QJsonValue(value);
}

QJsonValue linkJson(const TColorStyle& style, const Link& link) {
  if (link.state == "none") return QJsonValue();
  const bool parsed = link.state != "malformed";
  return QJsonObject{
      {"global_name", text(style.getGlobalName())},
      {"state", link.state},
      {"palette_id", parsed ? QJsonValue(link.paletteId) : QJsonValue()},
      {"source_style_id", parsed ? QJsonValue(link.sourceStyle) : QJsonValue()},
      {"original_name", nullable(text(style.getOriginalName()))},
      {"edited", style.getIsEditedFlag()}};
}

QJsonValue styleColor(const TColorStyle& style) {
  return style.hasMainColor() ? QJsonValue(colorJson(style.getMainColor()))
                              : QJsonValue();
}

// The level palette a tool reads or writes, with its document.
struct Target final {
  Document& document;
  TXshSimpleLevel* level;
  TPalette* palette;
  QString levelId;
};

Target levelTarget(Context& context, const QJsonObject& params, bool write) {
  Document& document = context.document(requiredString(params, "document_id"));
  auto* level        = simpleLevel(document, params);
  return {document, level, paletteFor(level, write),
          requiredString(params, "level_id")};
}

QJsonObject effects(const Target& target, bool changed, const QString& change) {
  const QJsonValue document =
      changed ? QJsonValue(QJsonObject{
                    {"level_ids", QJsonArray{target.levelId}},
                    {"change", change},
                    {"exposures", "all_exposures_of_listed_levels"}})
              : QJsonValue();
  return {{"document", document},
          {"shared_files", QJsonArray()},
          {"recovery", QJsonArray()},
          {"native_undo", "none"}};
}

[[noreturn]] void refuseStyle(int id, const QString& reason,
                              const QString& message) {
  throw Error("unsupported_style", message,
              {{"style_id", id}, {"reason", reason}});
}

// ---------------------------------------------------------------------------
// Resolving palette ids against the palette roots

struct Resolved final {
  // resolved, missing, duplicate, root_unavailable, scan_incomplete or
  // unreadable.
  QString status;
  QString role, path, revision;
  QJsonArray styles;
};

Resolved resolvedMatch(Context& context, const QString& id,
                       const StudioPaletteMatch& match, bool complete) {
  Resolved resolved{complete ? "resolved" : "scan_incomplete",
                    match.role,
                    match.path,
                    {},
                    {}};
  try {
    const StudioPaletteSource source =
        readStudioPalette(context, match.role, match.path, QString());
    if (source.summary.value("global_name").toString() != id)
      return {"unreadable", match.role, match.path, source.revision, {}};
    resolved.revision = source.revision;
    resolved.styles   = source.summary.value("styles").toArray();
  } catch (const Error&) {
    resolved.status = "unreadable";
  }
  return resolved;
}

QHash<QString, Resolved> resolveIds(Context& context,
                                    const QSet<QString>& ids) {
  QHash<QString, Resolved> resolved;
  if (ids.isEmpty()) return resolved;
  StudioPaletteSearch search;
  try {
    search = findStudioPalettes(context, ids);
  } catch (const Error& error) {
    if (error.code != "root_unavailable") throw;
    for (const QString& id : ids) resolved.insert(id, {"root_unavailable"});
    return resolved;
  }
  for (const QString& id : ids) {
    const QVector<StudioPaletteMatch> matches = search.matches.value(id);
    if (matches.size() > 1)
      resolved.insert(id, {"duplicate"});
    else if (matches.isEmpty())
      resolved.insert(id, {search.complete() ? "missing" : "scan_incomplete"});
    else
      resolved.insert(
          id, resolvedMatch(context, id, matches.first(), search.complete()));
  }
  return resolved;
}

QJsonObject sourceRow(const Resolved& resolved, const Link& link,
                      const TColorStyle& style) {
  QJsonObject row{{"status", resolved.status},
                  {"root", nullable(resolved.role)},
                  {"path", nullable(resolved.path)},
                  {"file_revision", nullable(resolved.revision)},
                  {"source_name", QJsonValue()},
                  {"source_color", QJsonValue()},
                  {"differs", QJsonValue()}};
  if (resolved.styles.isEmpty()) return row;
  if (link.sourceStyle >= resolved.styles.size()) {
    row.insert("status", "style_missing");
    return row;
  }
  const QJsonObject source = resolved.styles[link.sourceStyle].toObject();
  if (!source.value("rebuildable").toBool()) {
    row.insert("status", "source_not_solid");
    return row;
  }
  row.insert("source_name", source.value("name"));
  row.insert("source_color", source.value("color"));
  row.insert("differs", source.value("color") != styleColor(style));
  return row;
}

bool resolvable(const Link& link) {
  return link.state == "on" || link.state == "off";
}

QJsonObject paletteLinks(Context& context, const QJsonObject& params) {
  const Target target = levelTarget(context, params, false);
  if (requiredString(params, "expected_revision") !=
      target.document.revisionText())
    throw Error("revision_conflict",
                "The document changed; inspect it before reading links.",
                {{"document_id", target.document.id},
                 {"revision", target.document.revisionText()}});
  TPalette* palette = target.palette;
  const int total   = palette->getStyleCount();
  const int offset  = integerParam(params, "offset", 0, kMaxStyles, 0);
  const int limit   = integerParam(params, "limit", 1, LinkPage, LinkPage);
  const int end     = std::min(total, offset + limit);
  int linked        = 0;
  QSet<QString> ids;
  std::vector<Link> links(total);
  for (int id = 0; id < total; ++id) {
    links[id] = parseLink(*palette->getStyle(id), *palette);
    if (links[id].state != "none") ++linked;
    if (id >= offset && id < end && resolvable(links[id]) &&
        ids.size() < ResolvedIds)
      ids.insert(links[id].paletteId);
  }
  const QHash<QString, Resolved> resolved = resolveIds(context, ids);
  QJsonArray styles;
  for (int id = offset; id < end; ++id) {
    const TColorStyle& style = *palette->getStyle(id);
    const Link& link         = links[id];
    QJsonValue source;
    if (resolvable(link))
      source = sourceRow(resolved.value(link.paletteId, {"scan_incomplete"}),
                         link, style);
    styles.append(QJsonObject{{"style_id", id},
                              {"name", text(style.getName())},
                              {"color", styleColor(style)},
                              {"keyframe_count", palette->getKeyframeCount(id)},
                              {"link", linkJson(style, link)},
                              {"source", source}});
  }
  return {{"document_id", target.document.id},
          {"revision", target.document.revisionText()},
          {"level_id", target.levelId},
          {"locked", palette->isLocked()},
          {"style_count", total},
          {"linked_style_count", linked},
          {"styles", styles},
          {"next_offset", end < total ? QJsonValue(end) : QJsonValue()},
          {"editor_load_behavior",
           "on_links_refresh_from_source_when_editor_loads_level"}};
}

// ---------------------------------------------------------------------------
// Rebuilding a studio palette from the helper's summary

TPixel32 summaryColor(const QJsonObject& style) {
  const QJsonObject color = style.value("color").toObject();
  return TPixel32(color.value("r").toInt(), color.value("g").toInt(),
                  color.value("b").toInt(), color.value("a").toInt());
}

TColorStyle* rebuiltStyle(const QJsonObject& summary) {
  auto* style = new TSolidColorStyle(summaryColor(summary));
  style->setName(summary.value("name").toString().toStdWString());
  style->setGlobalName(summary.value("global_name").toString().toStdWString());
  style->setOriginalName(
      summary.value("original_name").toString().toStdWString());
  style->setIsEditedFlag(summary.value("edited").toBool());
  style->setFlags(unsigned(summary.value("flags").toDouble()));
  const QJsonArray picked = summary.value("picked").toArray();
  style->setPickedPosition(TPoint(picked.at(0).toInt(), picked.at(1).toInt()),
                           picked.at(2).toInt());
  return style;
}

}  // namespace

TPaletteP rebuildStudioPalette(const QJsonObject& summary,
                               const QString& name) {
  TPaletteP palette(new TPalette);
  while (palette->getPageCount() > 0) palette->erasePage(0);
  const QJsonArray styles = summary.value("styles").toArray();
  for (int id = 0; id < styles.size(); ++id) {
    TColorStyle* style = rebuiltStyle(styles[id].toObject());
    if (id < 2)
      palette->setStyle(id, style);
    else
      palette->addStyle(style);
  }
  for (const QJsonValue& value : summary.value("pages").toArray()) {
    const QJsonObject page = value.toObject();
    auto* added =
        palette->addPage(page.value("name").toString().toStdWString());
    for (const QJsonValue& id : page.value("style_ids").toArray())
      added->addStyle(id.toInt());
  }
  palette->setGlobalName(
      summary.value("global_name").toString().toStdWString());
  palette->setPaletteName(name.toStdWString());
  return palette;
}

namespace {

// The native state of one style that a load or link change can alter.
QJsonObject styleState(const TColorStyle& style, int keys) {
  return {{"name", text(style.getName())},
          {"tag", style.getTagId()},
          {"color", styleColor(style)},
          {"global", text(style.getGlobalName())},
          {"original", text(style.getOriginalName())},
          {"edited", style.getIsEditedFlag()},
          {"flags", double(style.getFlags())},
          {"keys", keys}};
}

QJsonObject styleState(TPalette& palette, int id) {
  return styleState(*palette.getStyle(id), palette.getKeyframeCount(id));
}

QJsonObject paletteState(TPalette& palette) {
  QJsonArray styles, pages;
  for (int id = 0; id < palette.getStyleCount(); ++id)
    styles.append(styleState(palette, id));
  for (int index = 0; index < palette.getPageCount(); ++index) {
    const TPalette::Page* page = palette.getPage(index);
    QJsonArray ids;
    for (int slot = 0; slot < page->getStyleCount(); ++slot)
      ids.append(page->getStyleId(slot));
    pages.append(QJsonArray{text(page->getName()), ids});
  }
  return {{"styles", styles}, {"pages", pages}};
}

// ---------------------------------------------------------------------------
// Admission of a studio palette source

bool documentStyleName(const QString& name) {
  return name.size() <= 128 && !name.startsWith('|') &&
         !name.contains(QChar::Null);
}

}  // namespace

void requireSourceStyles(const QJsonArray& styles, const QString& link) {
  if (styles.size() < 2)
    throw Error("unsupported_palette",
                "The studio palette has no style beyond style zero.",
                {{"reason", "no_styles"}});
  for (int id = 0; id < styles.size(); ++id) {
    const QJsonObject style = styles[id].toObject();
    const QString name      = style.value("name").toString();
    if (!style.value("rebuildable").toBool())
      refuseStyle(id, "not_solid",
                  "Only native solid styles are loaded from studio palettes.");
    if (!documentStyleName(name))
      refuseStyle(id, "name",
                  "A source style name cannot be kept in a level palette.");
    if (link != "none" && name.startsWith('@'))
      refuseStyle(id, "name",
                  "A linked style's original name cannot begin with @.");
  }
}

namespace {

void requirePageNames(const QJsonArray& pages) {
  for (const QJsonValue& value : pages) {
    const QString name = value.toObject().value("name").toString();
    if (name.isEmpty() || name.size() > 128 || name.contains(QChar::Null))
      throw Error("unsupported_palette",
                  "A source page name cannot be kept in a level palette.",
                  {{"reason", "page_name"}});
  }
}

// Require the palette id to name exactly the pinned file in a complete scan
// of the palette roots.
void requireUniqueSource(Context& context, const QString& id,
                         const QString& role, const QString& path) {
  const StudioPaletteSearch search       = findStudioPalettes(context, {id});
  const QVector<StudioPaletteMatch> rows = search.matches.value(id);
  QJsonArray matches;
  for (const StudioPaletteMatch& row : rows)
    matches.append(QJsonObject{{"root", row.role}, {"path", row.path}});
  const bool pinned = rows.size() == 1 && rows.first().role == role &&
                      rows.first().path == path;
  if (!pinned || !search.complete())
    throw Error("duplicate_identity",
                "The palette id does not name exactly this file in a complete "
                "scan of the palette roots.",
                {{"palette_id", id},
                 {"matches", matches},
                 {"completeness", search.completeness()}});
}

QString paletteIdOf(const QJsonObject& summary, const QString& link) {
  const QString id = summary.value("global_name").toString();
  if (link != "none" && !validPaletteId(id))
    throw Error("unsupported_palette",
                "Linking needs a studio palette with a native palette id.",
                {{"reason", "no_palette_id"}});
  return id;
}

// ---------------------------------------------------------------------------
// palette.studio.load

// Set the link names of a style copied from source style `sourceId`.
void applyLinkMode(TColorStyle& style, const QString& link,
                   const QString& paletteId, int sourceId,
                   const QString& sourceName) {
  if (link == "none") {
    style.setGlobalName(L"");
    style.setOriginalName(L"");
  } else {
    const QString prefix = link == "on" ? "+" : "-";
    style.setGlobalName(
        (prefix + paletteId + '-' + QString::number(sourceId)).toStdWString());
    style.setOriginalName(sourceName.toStdWString());
  }
  style.setIsEditedFlag(false);
}

struct LoadPlan final {
  TPaletteP palette;
  std::vector<std::pair<int, int>> styleMap;
  QJsonArray addedPages;
};

LoadPlan mergePlan(TPalette* current, const TPaletteP& source) {
  LoadPlan plan{TPaletteP(current->clone()), {}, {}};
  const int styles = current->getStyleCount();
  const int pages  = current->getPageCount();
  plan.palette->merge(source.getPointer(), true);
  for (int id = 1; id < source->getStyleCount(); ++id)
    plan.styleMap.emplace_back(id, styles + id - 1);
  for (int index = pages; index < plan.palette->getPageCount(); ++index)
    plan.addedPages.append(index);
  return plan;
}

LoadPlan replacePlan(TPalette* current, const TPaletteP& source) {
  if (current->getStyleCount() > source->getStyleCount())
    throw Error("unsupported_palette",
                "Replace would leave level styles on no page; the level "
                "palette has more styles than the studio palette.",
                {{"reason", "target_has_more_styles"},
                 {"style_count", current->getStyleCount()},
                 {"source_style_count", source->getStyleCount()}});
  if (current->isAnimated() || source->isAnimated())
    throw Error("unsupported_palette",
                "Replace would drop or replace palette animation.",
                {{"reason", "animated"}});
  LoadPlan plan{TPaletteP(current->clone()), {}, {}};
  const std::wstring global = current->getGlobalName();
  const TFilePath reference = current->getRefImgPath();
  const int pages           = current->getPageCount();
  plan.palette->assign(source.getPointer(), true);
  plan.palette->setGlobalName(global);
  plan.palette->setRefImgPath(reference);
  for (int id = 0; id < source->getStyleCount(); ++id)
    plan.styleMap.emplace_back(id, id);
  for (int index = pages; index < plan.palette->getPageCount(); ++index)
    plan.addedPages.append(index);
  return plan;
}

void publishLevelPalette(Context& context, TXshSimpleLevel* level,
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

int maximumFrame(const TXshSimpleLevel* level) {
  return level->getType() == PLI_XSHLEVEL ? kMaxVectorFrame : 999999;
}

void requirePlanBounds(Target& target, const LoadPlan& plan) {
  TPalette* result = plan.palette.getPointer();
  if (result->getStyleCount() > kMaxStyles ||
      result->getPageCount() > kMaxPages)
    throw Error("resource_limit",
                "The level palette would exceed 4096 styles or 128 pages.");
  validatePaletteProfile(result, maximumFrame(target.level));
  requireAssetGrowth(
      *target.document.scene,
      qint64(result->getStyleCount() - target.palette->getStyleCount()) *
              AutomationStyleBytes +
          qint64(result->getPageCount() - target.palette->getPageCount()) *
              AutomationPageBytes);
}

QJsonArray changedStyles(TPalette& before, TPalette& after) {
  QJsonArray changed;
  for (int id = 0; id < after.getStyleCount(); ++id)
    if (id >= before.getStyleCount() ||
        styleState(before, id) != styleState(after, id))
      changed.append(id);
  return changed;
}

QJsonObject loadStudioPalette(Context& context, const QJsonObject& params) {
  Target target                    = levelTarget(context, params, true);
  const QString mode               = requiredString(params, "mode");
  const QString link               = requiredString(params, "link");
  const QJsonObject pin            = params.value("source").toObject();
  const StudioPaletteSource source = readStudioPalette(
      context, requiredString(pin, "root"), requiredString(pin, "path"),
      requiredString(pin, "expected_file_revision"));
  const QJsonObject& summary = source.summary;
  if (summary.value("cleanup_palette").toBool())
    throw Error("unsupported_palette", "Cleanup palettes are not loaded.",
                {{"reason", "cleanup_palette"}});
  const QJsonArray styles = summary.value("styles").toArray();
  requireSourceStyles(styles, link);
  requirePageNames(summary.value("pages").toArray());
  const QString paletteId = paletteIdOf(summary, link);
  if (link == "on")
    requireUniqueSource(context, paletteId, source.role, source.path);
  const QString stem      = source.path.section('/', -1).chopped(4);
  const TPaletteP rebuilt = rebuildStudioPalette(summary, stem);
  LoadPlan plan = mode == "merge" ? mergePlan(target.palette, rebuilt)
                                  : replacePlan(target.palette, rebuilt);
  QJsonArray styleMap;
  for (const auto& [sourceId, styleId] : plan.styleMap) {
    applyLinkMode(*plan.palette->getStyle(styleId), link, paletteId, sourceId,
                  styles[sourceId].toObject().value("name").toString());
    styleMap.append(
        QJsonObject{{"source_style_id", sourceId}, {"style_id", styleId}});
  }
  requirePlanBounds(target, plan);
  const QJsonArray changed = changedStyles(*target.palette, *plan.palette);
  const bool differs =
      paletteState(*target.palette) != paletteState(*plan.palette);
  if (differs) publishLevelPalette(context, target.level, plan.palette);
  return {{"level_id", target.levelId},
          {"source", QJsonObject{{"root", source.role},
                                 {"path", source.path},
                                 {"palette_id", nullable(paletteId)},
                                 {"file_revision", source.revision}}},
          {"mode", mode},
          {"link", link},
          {"style_map", styleMap},
          {"added_page_indices", plan.addedPages},
          {"changed_style_ids", changed},
          {"changed", differs},
          {"effects", effects(target, differs, "palette_styles")}};
}

// ---------------------------------------------------------------------------
// palette.link.set

QString linkStateName(const Link& link) {
  return link.state == "none" ? "none" : link.state == "on" ? "on" : "off";
}

std::vector<int> uniqueStyleIds(const QJsonObject& params, TPalette* palette,
                                const QString& key) {
  std::vector<int> ids;
  QSet<int> seen;
  for (const QJsonValue& value : params.value(key).toArray()) {
    const int id = value.toInt(-1);
    if (id < 1 || id >= palette->getStyleCount())
      throw Error("invalid_params", "A style id is outside the palette.",
                  {{"style_id", value}});
    if (seen.contains(id))
      throw Error("invalid_params", "A style id is listed twice.",
                  {{"style_id", id}});
    seen.insert(id);
    ids.push_back(id);
  }
  return ids;
}

void requireLinkable(TPalette* palette, int id, const QString& state) {
  const TColorStyle& style = *palette->getStyle(id);
  const Link link          = parseLink(style, *palette);
  if (state == "none") return;
  if (link.state == "malformed" || link.state == "source")
    refuseStyle(id, "link_metadata",
                "The style's global name is not a level link.");
  if (link.state == "none" || style.getOriginalName().empty())
    refuseStyle(id, "no_link",
                "The style has no studio palette link to switch.");
  if (state == "on" && palette->getKeyframeCount(id) > 0)
    refuseStyle(id, "animated",
                "An animated style cannot be linked: loading the level "
                "would replace its keys.");
  if (text(style.getOriginalName()).startsWith('@') ||
      text(style.getName()).startsWith('@'))
    refuseStyle(id, "name", "A linked style's names cannot begin with @.");
}

void setLinkState(TColorStyle& style, const QString& state) {
  if (state == "none") {
    style.setGlobalName(L"");
    style.setOriginalName(L"");
    style.setIsEditedFlag(false);
    return;
  }
  std::wstring global = style.getGlobalName();
  global[0]           = state == "on" ? L'+' : L'-';
  style.setGlobalName(global);
}

QJsonObject setLinks(Context& context, const QJsonObject& params) {
  Target target              = levelTarget(context, params, true);
  TPalette* palette          = target.palette;
  const QString state        = requiredString(params, "state");
  const std::vector<int> ids = uniqueStyleIds(params, palette, "style_ids");
  for (int id : ids) requireLinkable(palette, id, state);
  QJsonArray rows;
  bool changed = false;
  for (int id : ids) {
    const QString previous =
        linkStateName(parseLink(*palette->getStyle(id), *palette));
    changed = changed || previous != state;
    rows.append(QJsonObject{
        {"style_id", id}, {"previous_state", previous}, {"state", state}});
  }
  if (changed) {
    requireAssetGrowth(*target.document.scene, 0);
    context.markMutationStarted();
    for (int id : ids) {
      TColorStyle& style = *palette->getStyle(id);
      if (linkStateName(parseLink(style, *palette)) == state) continue;
      setLinkState(style, state);
      style.invalidateIcon();
    }
    palette->setDirtyFlag(true);
    target.level->setDirtyFlag(true);
  }
  return {{"level_id", target.levelId},
          {"styles", rows},
          {"changed", changed},
          {"effects", effects(target, changed, "palette_links")}};
}

// ---------------------------------------------------------------------------
// palette.link.update

struct PinnedSource final {
  StudioPaletteSource source;
  QString paletteId;
};

QHash<QString, PinnedSource> pinnedSources(Context& context,
                                           const QJsonArray& pins) {
  QHash<QString, PinnedSource> sources;
  for (const QJsonValue& value : pins) {
    const QJsonObject pin = value.toObject();
    PinnedSource pinned{
        readStudioPalette(context, requiredString(pin, "root"),
                          requiredString(pin, "path"),
                          requiredString(pin, "expected_file_revision")),
        {}};
    pinned.paletteId = paletteIdOf(pinned.source.summary, "on");
    if (sources.contains(pinned.paletteId))
      throw Error("duplicate_identity",
                  "Two pinned sources carry the same palette id.",
                  {{"palette_id", pinned.paletteId}});
    requireUniqueSource(context, pinned.paletteId, pinned.source.role,
                        pinned.source.path);
    sources.insert(pinned.paletteId, pinned);
  }
  return sources;
}

// The style a link update writes: the source style with the target's own name
// and global name, the source name as original name, and no edited flag.
TColorStyle* updatedStyle(const TColorStyle& current,
                          const QJsonObject& source) {
  TColorStyle* style = rebuiltStyle(source);
  style->setGlobalName(current.getGlobalName());
  style->setOriginalName(source.value("name").toString().toStdWString());
  style->setName(current.getName());
  style->setIsEditedFlag(false);
  return style;
}

bool takesUpdate(TPalette* palette, int id, const Link& link, bool includeOff) {
  if (link.state == "none" || link.state == "malformed" ||
      link.state == "source")
    refuseStyle(id, "no_link", "The style has no studio palette link.");
  const TColorStyle* style = palette->getStyle(id);
  if (typeid(*style) != typeid(TSolidColorStyle))
    refuseStyle(id, "not_solid", "Only native solid styles take link updates.");
  if (palette->getKeyframeCount(id) > 0)
    refuseStyle(id, "animated", "An animated style cannot take a link update.");
  if (link.state == "on") return true;
  return includeOff && !palette->getStyle(id)->getOriginalName().empty();
}

QJsonObject sourceStyle(const PinnedSource& pinned, int id, const Link& link) {
  const QJsonArray styles = pinned.source.summary.value("styles").toArray();
  if (link.sourceStyle >= styles.size())
    refuseStyle(
        id, "style_missing",
        "The linked source style does not exist in the studio palette.");
  const QJsonObject source = styles[link.sourceStyle].toObject();
  if (!source.value("rebuildable").toBool())
    refuseStyle(id, "source_not_solid",
                "The linked source style is not a native solid style.");
  if (!documentStyleName(source.value("name").toString()) ||
      source.value("name").toString().startsWith('@'))
    refuseStyle(id, "name",
                "The source style name cannot be an original name.");
  return source;
}

QSet<QString> referencedIds(TPalette* palette, const std::vector<int>& ids) {
  QSet<QString> referenced;
  for (int id : ids) {
    const Link link = parseLink(*palette->getStyle(id), *palette);
    if (resolvable(link)) referenced.insert(link.paletteId);
  }
  return referenced;
}

void requireExactPins(const QSet<QString>& referenced,
                      const QHash<QString, PinnedSource>& sources) {
  QStringList missing, unused;
  for (const QString& id : referenced)
    if (!sources.contains(id)) missing.append(id);
  for (auto it = sources.constBegin(); it != sources.constEnd(); ++it)
    if (!referenced.contains(it.key())) unused.append(it.key());
  if (missing.isEmpty() && unused.isEmpty()) return;
  missing.sort();
  unused.sort();
  throw Error("invalid_params",
              "Pin every linked palette id exactly once, and only those.",
              {{"missing_palette_ids", QJsonArray::fromStringList(missing)},
               {"unused_palette_ids", QJsonArray::fromStringList(unused)}});
}

QJsonArray sourceRows(const QHash<QString, PinnedSource>& sources) {
  QStringList ids = sources.keys();
  ids.sort();
  QJsonArray rows;
  for (const QString& id : ids) {
    const StudioPaletteSource& source = sources.value(id).source;
    rows.append(QJsonObject{{"palette_id", id},
                            {"root", source.role},
                            {"path", source.path},
                            {"file_revision", source.revision}});
  }
  return rows;
}

QJsonObject updateLinks(Context& context, const QJsonObject& params) {
  Target target              = levelTarget(context, params, true);
  TPalette* palette          = target.palette;
  const bool includeOff      = params.value("include_off_links").toBool(false);
  const std::vector<int> ids = uniqueStyleIds(params, palette, "style_ids");
  if (params.value("sources").toArray().size() > MaxSources)
    throw Error("invalid_params", "Pin at most 16 studio palettes.");
  std::map<int, std::unique_ptr<TColorStyle>> updates;
  QJsonArray updated, unchanged;
  std::vector<std::pair<int, Link>> candidates;
  for (int id : ids) {
    const Link link = parseLink(*palette->getStyle(id), *palette);
    if (takesUpdate(palette, id, link, includeOff))
      candidates.emplace_back(id, link);
    else
      unchanged.append(id);
  }
  std::vector<int> linkedIds;
  for (const auto& candidate : candidates) linkedIds.push_back(candidate.first);
  const QHash<QString, PinnedSource> sources =
      pinnedSources(context, params.value("sources").toArray());
  requireExactPins(referencedIds(palette, linkedIds), sources);
  for (const auto& [id, link] : candidates) {
    const TColorStyle& current = *palette->getStyle(id);
    const QJsonObject source =
        sourceStyle(sources.value(link.paletteId), id, link);
    std::unique_ptr<TColorStyle> next(updatedStyle(current, source));
    if (styleState(*next, 0) == styleState(current, 0)) {
      unchanged.append(id);
      continue;
    }
    updated.append(QJsonObject{{"style_id", id},
                               {"palette_id", link.paletteId},
                               {"source_style_id", link.sourceStyle},
                               {"before", styleColor(current)},
                               {"after", styleColor(*next)}});
    updates.emplace(id, std::move(next));
  }
  const bool changed = !updates.empty();
  if (changed) {
    requireAssetGrowth(*target.document.scene, 0);
    context.markMutationStarted();
    for (auto& [id, style] : updates) palette->setStyle(id, style.release());
    palette->setDirtyFlag(true);
    target.level->setDirtyFlag(true);
  }
  return {{"level_id", target.levelId},
          {"updated", updated},
          {"unchanged_style_ids", unchanged},
          {"sources", sourceRows(sources)},
          {"changed", changed},
          {"effects", effects(target, changed, "palette_styles")}};
}

// ---------------------------------------------------------------------------
// palette.reference_colors.apply

QJsonObject applyReferenceColors(Context& context, const QJsonObject& params) {
  Target target     = levelTarget(context, params, true);
  TPalette* palette = target.palette;
  if (palette->isAnimated())
    throw Error("unsupported_palette",
                "Reference colors are not applied to an animated palette.",
                {{"reason", "animated"}});
  std::vector<std::pair<int, TPixel32>> changes;
  QJsonArray changed, unchanged;
  QSet<int> seen;
  for (const QJsonValue& value : params.value("colors").toArray()) {
    const QJsonObject entry = value.toObject();
    const int id            = entry.value("style_id").toInt(-1);
    if (id < 1 || id >= palette->getStyleCount() || seen.contains(id))
      throw Error("invalid_params",
                  "Each style id must name a palette style once, not style 0.",
                  {{"style_id", entry.value("style_id")}});
    seen.insert(id);
    const TColorStyle& style = *palette->getStyle(id);
    if (typeid(style) != typeid(TSolidColorStyle) || style.getTagId() != 3)
      refuseStyle(id, "not_solid", "Only native solid styles take colors.");
    if (!style.getGlobalName().empty())
      refuseStyle(id, "linked",
                  "A linked style takes its color from its studio palette.");
    const QJsonObject rgb = entry.value("color").toObject();
    const TPixel32 color(rgb.value("r").toInt(), rgb.value("g").toInt(),
                         rgb.value("b").toInt(), style.getMainColor().m);
    if (color == style.getMainColor()) {
      unchanged.append(id);
      continue;
    }
    changes.emplace_back(id, color);
    changed.append(id);
  }
  if (!changes.empty()) {
    requireAssetGrowth(*target.document.scene, 0);
    context.markMutationStarted();
    for (const auto& [id, color] : changes) {
      palette->getStyle(id)->setMainColor(color);
      palette->getStyle(id)->invalidateIcon();
    }
    palette->setDirtyFlag(true);
    target.level->setDirtyFlag(true);
  }
  return {{"level_id", target.levelId},
          {"changed_style_ids", changed},
          {"unchanged_style_ids", unchanged},
          {"changed", !changes.empty()},
          {"effects", effects(target, !changes.empty(), "palette_styles")}};
}

// ---------------------------------------------------------------------------
// Descriptors

QJsonObject identifier() {
  return {{"type", "string"}, {"minLength", 1}, {"maxLength", 128}};
}

QJsonObject documentTarget() {
  return {{"document_id", identifier()},
          {"expected_revision", identifier()},
          {"level_id", identifier()}};
}

QJsonObject pinSchema() {
  const QString segment = sharedSegmentPattern();
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties",
           QJsonObject{
               {"root", choice({"studio_palettes", "project_palettes"})},
               {"path", QJsonObject{{"type", "string"},
                                    {"minLength", 5},
                                    {"maxLength", 1024},
                                    {"pattern", "^(?:" + segment + "/){0,15}" +
                                                    segment + "\\.tpl$"}}},
               {"expected_file_revision", sharedRevisionSchema("sha256")}}},
          {"required", QJsonArray{"root", "path", "expected_file_revision"}}};
}

QJsonObject styleIds(int maximum) {
  return boundedArray(range(1, kMaxStyles - 1), 1, maximum);
}

QJsonObject referenceColor() {
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties",
           QJsonObject{
               {"style_id", range(1, kMaxStyles - 1)},
               {"color",
                QJsonObject{{"type", "object"},
                            {"additionalProperties", false},
                            {"properties", QJsonObject{{"r", range(0, 255)},
                                                       {"g", range(0, 255)},
                                                       {"b", range(0, 255)}}},
                            {"required", QJsonArray{"r", "g", "b"}}}}}},
          {"required", QJsonArray{"style_id", "color"}}};
}

}  // namespace

QJsonArray paletteLinkOperations() {
  QJsonObject links = documentTarget();
  links.insert("offset", range(0, kMaxStyles));
  links.insert("limit", range(1, LinkPage));
  QJsonObject load = documentTarget();
  load.insert("source", pinSchema());
  load.insert("mode", choice({"merge", "replace"}));
  load.insert("link", choice({"on", "off", "none"}));
  QJsonObject set = documentTarget();
  set.insert("style_ids", styleIds(128));
  set.insert("state", choice({"on", "off", "none"}));
  QJsonObject update = documentTarget();
  update.insert("style_ids", styleIds(1024));
  update.insert("sources", boundedArray(pinSchema(), 1, MaxSources));
  update.insert("include_off_links", typed("boolean"));
  QJsonObject colors = documentTarget();
  colors.insert("colors", boundedArray(referenceColor(), 1, 1024));
  return {
      operation("palette.links",
                "Read each level style's studio-palette link and its source. "
                "Read a level palette's studio-palette link state per style "
                "and resolve each linked palette id (up to 16 per page) "
                "against the palette roots. Paged; changes nothing.",
                links, {"document_id", "expected_revision", "level_id"}),
      operation(
          "palette.studio.load",
          "Merge or load a pinned studio palette into a level palette. "
          "Bring a pinned studio palette into a level palette: merge appends "
          "its styles and pages; replace assigns it by style id. link on (+) "
          "or off (-) binds every copied style to that palette id; none makes "
          "an isolated copy without link names. Returns the style mapping.",
          load,
          {"document_id", "expected_revision", "level_id", "source", "mode",
           "link"},
          true),
      operation(
          "palette.link.set",
          "Switch level styles' studio-palette links on, off or none. "
          "Switch the studio-palette link of level styles: on (+, refreshed "
          "by the editor when it loads the level), off (-) or none (link "
          "names removed). Colors are untouched.",
          set,
          {"document_id", "expected_revision", "level_id", "style_ids",
           "state"},
          true),
      operation(
          "palette.link.update",
          "Copy linked styles' colors from pinned studio palettes. "
          "Copy linked styles' colors from pinned studio palettes, as the "
          "editor does for on (+) links and, with include_off_links, for off "
          "links. Every linked palette id is pinned once. All or nothing.",
          update,
          {"document_id", "expected_revision", "level_id", "style_ids",
           "sources"},
          true),
      operation(
          "palette.reference_colors.apply",
          "Set the RGB of unlinked solid styles, keeping ids and alpha. "
          "Set the RGB of unlinked solid styles in one step, keeping each "
          "style's id and alpha; refuses locked or animated palettes and "
          "linked styles.",
          colors, {"document_id", "expected_revision", "level_id", "colors"},
          true)};
}

QJsonValue executePaletteLinks(Context& context, const QString& method,
                               const QJsonObject& params) {
  if (method == "palette.links") return paletteLinks(context, params);
  if (method == "palette.studio.load")
    return loadStudioPalette(context, params);
  if (method == "palette.link.set") return setLinks(context, params);
  if (method == "palette.link.update") return updateLinks(context, params);
  if (method == "palette.reference_colors.apply")
    return applyReferenceColors(context, params);
  throw Error("method_not_found",
              "The palette link operation is not available.");
}

void validateStyleLinkProfile(const TColorStyle& style) {
  static const QRegularExpression grammar(
      QRegularExpression::anchoredPattern("[+-][0-9A-Za-z_]{1,64}-[0-9]{1,4}"));
  const QString global   = text(style.getGlobalName());
  const QString original = text(style.getOriginalName());
  const bool linked      = !global.isEmpty();
  const bool named       = !original.isEmpty();
  if ((linked && !grammar.match(global).hasMatch()) || (!linked && named) ||
      (named && (original.size() > 128 || original.startsWith('@') ||
                 original.contains(QChar::Null))) ||
      (style.getIsEditedFlag() && !named) ||
      (linked && text(style.getName()).startsWith('@') && !named))
    throw Error("unsupported_style",
                "A style's studio-palette link names cannot be preserved "
                "natively");
}

QJsonObject withStyleLinkManifest(const TColorStyle& style, QJsonObject entry) {
  if (style.getGlobalName().empty()) return entry;
  entry.insert("global_name", text(style.getGlobalName()));
  entry.insert("original_name", text(style.getOriginalName()));
  entry.insert("edited", style.getIsEditedFlag());
  return entry;
}

}  // namespace GroundzeroAutomation
