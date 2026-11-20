#include "automation_palette_types.h"

#include "automation_consequences.h"
#include "automation_drawing.h"
#include "automation_drawing_common.h"

#include "tcolorstyles.h"
#include "tpalette.h"
#include "toonz/toonzscene.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <set>

namespace GroundzeroAutomation {
namespace PaletteTypes {
namespace {

using namespace DrawingCommon;

constexpr int kReported = 64;

// Every entry a request names is checked before anything changes; a refusal
// names the first 64 offending entries (DRW-09 F3).
class Problems final {
public:
  void add(const QString& where, int index, const QString& reason) {
    if (m_entries.size() < kReported)
      m_entries.append(
          QJsonObject{{"where", where}, {"index", index}, {"reason", reason}});
    if (m_first.isEmpty()) m_first = reason;
    ++m_count;
  }

  void throwIfAny(const QString& what) const {
    if (m_count == 0) return;
    throw Error("invalid_params",
                QString("%1: %2 entries refused (first: %3); nothing changed")
                    .arg(what)
                    .arg(m_count)
                    .arg(m_first),
                {{"reason", m_first},
                 {"entries", m_entries},
                 {"refused", m_count}});
  }

private:
  QJsonArray m_entries;
  QString m_first;
  int m_count = 0;
};

QString paramNameOf(const TColorStyle& style, int index) {
  const QString name = style.getParamNames(index);
  return name.isEmpty() ? QString("parameter_%1").arg(index) : name;
}

bool wholeNumber(const QJsonValue& value) {
  if (!value.isDouble()) return false;
  const double number = value.toDouble();
  return std::isfinite(number) && number == std::floor(number) &&
         std::abs(number) <= std::numeric_limits<int>::max();
}

void checkInt(const TColorStyle& style, int index, const QJsonValue& value,
              Problems& problems) {
  if (!wholeNumber(value)) return problems.add("param", index, "wrong_type");
  int low = 0, high = 0;
  style.getParamRange(index, low, high);
  const int number = value.toInt();
  if (number < low || number > high)
    problems.add("param", index, "out_of_range");
}

void checkDouble(const TColorStyle& style, int index, const QJsonValue& value,
                 Problems& problems) {
  if (!value.isDouble() || !std::isfinite(value.toDouble()))
    return problems.add("param", index, "wrong_type");
  double low = 0, high = 0;
  style.getParamRange(index, low, high);
  if (value.toDouble() < low || value.toDouble() > high)
    problems.add("param", index, "out_of_range");
}

void checkEnum(const TColorStyle& style, int index, const QJsonValue& value,
               Problems& problems) {
  QStringList items;
  style.getParamRange(index, items);
  if (!value.isString()) return problems.add("param", index, "wrong_type");
  if (!items.contains(value.toString()))
    problems.add("param", index, "out_of_range");
}

void checkParam(const TColorStyle& style, int index, const QJsonValue& value,
                Problems& problems) {
  switch (style.getParamType(index)) {
  case TColorStyle::BOOL:
    if (!value.isBool()) problems.add("param", index, "wrong_type");
    return;
  case TColorStyle::INT:
    return checkInt(style, index, value, problems);
  case TColorStyle::ENUM:
    return checkEnum(style, index, value, problems);
  case TColorStyle::DOUBLE:
    return checkDouble(style, index, value, problems);
  case TColorStyle::FILEPATH:
    return problems.add("param", index, "file_param_reserved");
  }
}

void checkParams(const TColorStyle& style, const QJsonArray& params,
                 Problems& problems) {
  std::set<int> seen;
  for (const QJsonValue& value : params) {
    const QJsonObject entry = value.toObject();
    const int index         = entry.value("index").toInt(-1);
    if (index < 0 || index >= style.getParamCount()) {
      problems.add("param", index, "index_out_of_range");
      continue;
    }
    if (!seen.insert(index).second) {
      problems.add("param", index, "duplicate_index");
      continue;
    }
    if (entry.value("native_name").toString() != paramNameOf(style, index)) {
      problems.add("param", index, "param_name_mismatch");
      continue;
    }
    checkParam(style, index, entry.value("value"), problems);
  }
}

void checkColors(const TColorStyle& style, const QJsonArray& colors,
                 Problems& problems) {
  std::set<int> seen;
  for (const QJsonValue& value : colors) {
    const int index = value.toObject().value("index").toInt(-1);
    if (index < 0 || index >= style.getColorParamCount())
      problems.add("color", index, "index_out_of_range");
    else if (!seen.insert(index).second)
      problems.add("color", index, "duplicate_index");
  }
}

void applyParam(TColorStyle& style, int index, const QJsonValue& value) {
  switch (style.getParamType(index)) {
  case TColorStyle::BOOL:
    style.setParamValue(index, value.toBool());
    return;
  case TColorStyle::INT:
    style.setParamValue(index, value.toInt());
    return;
  case TColorStyle::ENUM: {
    QStringList items;
    style.getParamRange(index, items);
    style.setParamValue(index, int(items.indexOf(value.toString())));
    return;
  }
  case TColorStyle::DOUBLE:
    style.setParamValue(index, value.toDouble());
    return;
  case TColorStyle::FILEPATH:
    return;
  }
}

// Check every entry, then apply them all: a style is never half edited.
void applyEdits(TColorStyle& style, const QJsonArray& params,
                const QJsonArray& colors, const QString& what) {
  Problems problems;
  checkParams(style, params, problems);
  checkColors(style, colors, problems);
  problems.throwIfAny(what);
  for (const QJsonValue& value : params) {
    const QJsonObject entry = value.toObject();
    applyParam(style, entry.value("index").toInt(), entry.value("value"));
  }
  for (const QJsonValue& value : colors) {
    const QJsonObject entry = value.toObject();
    style.setColorParamValue(entry.value("index").toInt(),
                             color(entry.value("color").toObject(), false));
  }
}

// The style as a saved package reopens it, with the name it had.
std::unique_ptr<TColorStyle> canonical(const Context& context,
                                       const TColorStyle& style,
                                       bool vectorPalette) {
  auto styles = canonicalStyles(context, {&style}, vectorPalette);
  return std::move(styles.front());
}

[[noreturn]] void refuseStyle(int id, const TColorStyle& style,
                              const QString& reason, const QString& owner) {
  const Kind* row = kindOfTag(style.getTagId());
  QJsonObject details{{"style_id", id},
                      {"native_tag", style.getTagId()},
                      {"kind", row ? row->name : "unregistered"},
                      {"reason", reason}};
  if (!owner.isEmpty()) details.insert("owner_tool", owner);
  throw Error("unsupported_style",
              "The style is not an editable procedural style: " + reason,
              details);
}

// The class of a style a tool of this file may edit.
const Kind& editableKind(TPalette* palette, int id, bool vectorPalette) {
  const TColorStyle& style = *palette->getStyle(id);
  if (!style.getGlobalName().empty() || !style.getOriginalName().empty())
    refuseStyle(id, style, "linked", "");
  const Kind* row = kindOfTag(style.getTagId());
  if (!row) refuseStyle(id, style, "not_in_profile", "");
  const QString category = row->category;
  if (category == "solid")
    refuseStyle(id, style, "solid", "palette.update_style");
  if (category == "gradient")
    refuseStyle(id, style, "gradient", "palette.gradient.set");
  if (row->refusal) refuseStyle(id, style, row->refusal, "");
  if (!(row->palettes & (vectorPalette ? Vector : Raster)))
    refuseStyle(id, style, "palette_kind", "");
  return *row;
}

const Kind& creatableKind(const QString& name, bool vectorPalette) {
  const Kind* row = kindOfName(name);
  if (!row)
    throw Error("invalid_params", "Unknown style kind: " + name,
                {{"kind", name}});
  const auto refuse = [&](const QString& reason) {
    throw Error("unsupported_style",
                "Style kind " + name + " cannot be created: " + reason,
                {{"kind", name},
                 {"native_tag", row->tag},
                 {"reason", reason}});
  };
  if (row->refusal) refuse(row->refusal);
  if (!isProcedural(*row) && QString(row->category) != "solid")
    refuse("not_creatable");
  if (!(row->palettes & (vectorPalette ? Vector : Raster)))
    refuse("palette_kind");
  return *row;
}

QJsonObject styleResult(TPalette* palette, int id, bool changed) {
  const TColorStyle& style = *palette->getStyle(id);
  const Kind* row          = kindOfTag(style.getTagId());
  QJsonArray keyframes;
  for (const auto& key : palette->getStyleAnimation(id))
    keyframes.append(key.first);
  const auto* page = palette->getStylePage(id);
  return {{"changed", changed},
          {"style_id", id},
          {"kind", row ? row->name : "unregistered"},
          {"params", styleParams(style)},
          {"colors", styleColors(style)},
          {"page_index", page ? QJsonValue(page->getIndex()) : QJsonValue()},
          {"keyframes", keyframes},
          {"palette_digest", paletteDigest(palette)}};
}

// The value schemas stay loose on purpose: ranges, names and types are
// checked by the handler against the style itself, and the whole listing of
// tool schemas is held to a byte budget.
QJsonObject paramEntrySchema() {
  const QJsonObject value{
      {"oneOf", QJsonArray{QJsonObject{{"type", "boolean"}},
                           QJsonObject{{"type", "number"}},
                           QJsonObject{{"type", "string"}}}}};
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties", QJsonObject{{"index", range(0, 63)},
                                     {"native_name", typed("string")},
                                     {"value", value}}},
          {"required", QJsonArray{"index", "native_name", "value"}}};
}

// Channel ranges are checked by the handler (color()), not repeated here.
QJsonObject looseColorSchema() {
  const QJsonObject channel = typed("integer");
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties", QJsonObject{{"r", channel},
                                     {"g", channel},
                                     {"b", channel},
                                     {"a", channel}}},
          {"required", QJsonArray{"r", "g", "b", "a"}}};
}

QJsonObject colorEntrySchema() {
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties",
           QJsonObject{{"index", range(0, 7)}, {"color", looseColorSchema()}}},
          {"required", QJsonArray{"index", "color"}}};
}

QJsonObject paramsSchema() { return boundedArray(paramEntrySchema(), 0, 64); }

QJsonObject colorsSchema() { return boundedArray(colorEntrySchema(), 0, 8); }

bool vectorLevel(const TXshSimpleLevel* level) {
  return level->getType() == PLI_XSHLEVEL;
}

QJsonObject setParams(Context& context, Document& document,
                      const QJsonObject& params) {
  auto* level       = simpleLevel(document, params);
  auto* original    = paletteFor(level, true);
  const bool vector = vectorLevel(level);
  const int id      = styleId(params, original);
  if (id == 0) invalid("The transparent style at index zero cannot be changed");
  const Kind& row = editableKind(original, id, vector);
  const auto target = params.value("target").toObject();
  auto animation    = original->getStyleAnimation(id);
  const bool keyed  = target.value("kind").toString() == "key";
  if (keyed != target.contains("frame"))
    invalid("target {kind: key} needs a frame and {kind: static} takes none");
  if (!keyed && !animation.empty())
    invalid("An animated style requires target {kind: key, frame}");
  const TColorStyle* base = original->getStyle(id);
  const int frame         = target.value("frame").toInt();
  if (keyed) {
    const auto key = animation.find(frame);
    if (key == animation.end())
      throw Error("missing_key", "The style has no key at that frame",
                  {{"style_id", id}, {"frame", frame}});
    base = key->second.style.getPointer();
    if (base->getTagId() != row.tag)
      refuseStyle(id, *base, "key_class_differs", "");
  }
  std::unique_ptr<TColorStyle> edited(base->clone());
  applyEdits(*edited, params.value("params").toArray(),
             params.value("colors").toArray(), "palette.style.set_params");
  edited = canonical(context, *edited, vector);
  if (styleRecord(*edited) == styleRecord(*base))
    return styleResult(original, id, false);
  requireAssetGrowth(*document.scene, 0);
  const TPaletteP palette(original->clone());
  if (keyed) {
    animation[frame].style = TColorStyleP(edited->clone());
    palette->replaceStyleAnimation(id, animation, *edited);
  } else {
    palette->setStyle(id, edited.release());
  }
  publishPalette(context, level, palette);
  return styleResult(palette.getPointer(), id, true);
}


const QStringList& styleLossKinds() {
  static const QStringList kinds{"discarded_keys", "removed_style"};
  return kinds;
}

// The new style a type replacement makes: the new class keeps the old style's
// name and main color (recoloring is not type replacement), then takes the
// request's parameters and colors.
std::unique_ptr<TColorStyle> replacement(Context& context,
                                         const TColorStyle& old,
                                         const Kind& row,
                                         const QJsonObject& params,
                                         bool vectorPalette) {
  std::unique_ptr<TColorStyle> style(TColorStyle::create(row.tag));
  style->setName(old.getName());
  if (style->getColorParamCount() > 0 && old.hasMainColor())
    style->setColorParamValue(0, old.getMainColor());
  applyEdits(*style, params.value("params").toArray(),
             params.value("colors").toArray(), "palette.style.replace_type");
  return canonical(context, *style, vectorPalette);
}

QJsonArray keyFrames(const TPalette::StyleAnimation& animation) {
  QJsonArray frames;
  for (const auto& key : animation) frames.append(key.first);
  return frames;
}

Plan typeReplacementPlan(TPalette* palette, int id, const Kind& from,
                         const Kind& to, const TColorStyle& style,
                         const QJsonArray& discarded) {
  QJsonObject reported{{"style_id", id},
                       {"previous_kind", from.name},
                       {"kind", to.name},
                       {"params", styleParams(style)},
                       {"colors", styleColors(style)},
                       {"discarded_keys", discarded}};
  QJsonObject full = reported;
  full.insert("palette_digest", paletteDigest(palette));
  Plan plan;
  plan.reported = reported;
  plan.digest   = planDigest(full);
  if (!discarded.isEmpty()) plan.unrequested.append("discarded_keys");
  return plan;
}

QJsonObject replaceType(Context& context, Document& document,
                        const QJsonObject& params) {
  const auto request = consequenceRequest(params, styleLossKinds());
  auto* level        = simpleLevel(document, params);
  auto* original     = paletteFor(level, true);
  const bool vector  = vectorLevel(level);
  const int id       = styleId(params, original);
  if (id == 0) invalid("The transparent style at index zero cannot be changed");
  const TColorStyle& old = *original->getStyle(id);
  if (!old.getGlobalName().empty() || !old.getOriginalName().empty())
    refuseStyle(id, old, "linked", "");
  const Kind& target = creatableKind(params.value("kind").toString(), vector);
  const Kind* from   = kindOfTag(old.getTagId());
  if (!from) refuseStyle(id, old, "not_in_profile", "");
  if (from->tag == target.tag)
    invalid("The style already has this kind; use palette.style.set_params");
  const auto fresh      = replacement(context, old, target, params, vector);
  const auto animation  = original->getStyleAnimation(id);
  const Plan plan       = typeReplacementPlan(original, id, *from, target,
                                              *fresh, keyFrames(animation));
  QJsonObject result    = styleResult(original, id, false);
  result.insert("dry_run", request.dryRun);
  result.insert("plan_digest", plan.digest);
  result.insert("losses", QJsonArray::fromStringList(plan.unrequested));
  result.insert("previous_kind", from->name);
  result.insert("discarded_keys", plan.reported.value("discarded_keys"));
  if (request.dryRun) {
    result.insert("kind", target.name);
    result.insert("params", plan.reported.value("params"));
    result.insert("colors", plan.reported.value("colors"));
    return result;
  }
  requireAcceptedPlan(plan, request);
  requireAssetGrowth(*document.scene, 0);
  const TPaletteP palette(original->clone());
  palette->setStyle(id, fresh->clone());
  publishPalette(context, level, palette);
  QJsonObject done = styleResult(palette.getPointer(), id, true);
  for (const char* key :
       {"dry_run", "plan_digest", "losses", "previous_kind", "discarded_keys"})
    done.insert(key, result.value(key));
  return done;
}

}  // namespace

void editStyle(TColorStyle& style, const QJsonArray& params,
               const QJsonArray& colors, const QString& what) {
  applyEdits(style, params, colors, what);
}

std::unique_ptr<TColorStyle> canonicalCopy(const Context& context,
                                           const TColorStyle& style,
                                           bool vectorPalette) {
  return canonical(context, style, vectorPalette);
}

QJsonObject describeStyle(TPalette* palette, int id, bool changed) {
  return styleResult(palette, id, changed);
}

QJsonObject createProcedural(Context& context, Document& document,
                             const QJsonObject& params, const QString& name,
                             const TPixel32& main) {
  auto* level       = simpleLevel(document, params);
  auto* original    = paletteFor(level, true);
  const bool vector = vectorLevel(level);
  const Kind& row   = creatableKind(params.value("kind").toString(), vector);
  const int page = params.contains("page_index")
                       ? integer(params, "page_index", 0,
                                 original->getPageCount() - 1)
                       : 0;
  if (original->getStyleCount() >= kMaxStyles)
    throw Error("resource_limit", "Palette already contains 4096 styles");
  requireAssetGrowth(*document.scene, AutomationStyleBytes);
  std::unique_ptr<TColorStyle> style(TColorStyle::create(row.tag));
  style->setName(name.toStdWString());
  QJsonArray colors = params.value("colors").toArray();
  for (const QJsonValue& value : colors)
    if (value.toObject().value("index").toInt() == 0)
      invalid("Color index 0 is the color field; do not repeat it in colors");
  if (style->getColorParamCount() > 0)
    colors.append(QJsonObject{{"index", 0}, {"color", colorJson(main)}});
  applyEdits(*style, params.value("params").toArray(), colors,
             "palette.create_style");
  style = canonical(context, *style, vector);
  const TPaletteP palette(original->clone());
  const int id = palette->addStyle(style.release());
  if (id < 0)
    throw Error("resource_limit", "Native palette refused the style");
  palette->getPage(page)->addStyle(id);
  publishPalette(context, level, palette);
  return styleJson(palette.getPointer(), id);
}

QJsonObject createInputProperties() {
  return {{"kind", typed("string")},
          {"params", paramsSchema()},
          {"colors", colorsSchema()},
          {"page_index", range(0, kMaxPages - 1)}};
}

void editCatalog(QJsonArray& tools) {
  auto replace = target(false);
  replace.insert("style_id", range(1, kMaxStyles - 1));
  replace.insert("kind", typed("string"));
  replace.insert("params", paramsSchema());
  replace.insert("colors", colorsSchema());
  const auto consequences = consequenceInputProperties(styleLossKinds());
  for (auto it = consequences.begin(); it != consequences.end(); ++it)
    replace.insert(it.key(), it.value());
  tools.append(operation(
      "palette.style.replace_type",
      "Replace the class of one style, keeping its id, name, page and main "
      "color. This is not a recolor: a style with animation keys loses them, "
      "the plan lists them as discarded_keys, and dry_run returns the plan "
      "and changes nothing; a commit quotes plan_digest and lists each kind "
      "of the plan in accept_losses",
      replace,
      {"document_id", "level_id", "style_id", "kind", "params", "colors",
       "dry_run"},
      true));
  tools.append(operation(
      "palette.style.remap",
      "Move every use of the source styles to one target style, then "
      "optionally remove the sources. Deleting an unused style and merging "
      "two are the same call; it needs a complete style_usage "
      "drawing.analysis.submit job of this revision, and a dry_run plan "
      "quoted when a source is removed",
      remapInputProperties(),
      {"document_id", "level_id", "style_ids", "to_style_id", "remove_sources",
       "usage_job_id", "dry_run"},
      true));
  auto texture = target(false);
  texture.insert("name", boundedNameSchema(128));
  texture.insert("page_index", range(0, kMaxPages - 1));
  texture.insert("path", QJsonObject{{"type", "string"},
                                     {"minLength", 1},
                                     {"maxLength", 4096}});
  texture.insert("color", looseColorSchema());
  texture.insert("params", boundedArray(paramEntrySchema(), 0, 10));
  tools.append(operation(
      "palette.texture_style.create",
      "Copy a PNG from an input root into the document and append a texture "
      "style that refers to the copy, pinned by its SHA-256. At most 8 bits "
      "per channel; color is the pattern color and params set the texture's "
      "own parameters, never the file (index 7). Library textures and other "
      "image formats are refused, not converted",
      texture,
      {"document_id", "level_id", "name", "page_index", "path", "color"},
      true));
  auto properties = target(false);
  properties.insert("style_id", range(1, kMaxStyles - 1));
  properties.insert(
      "target",
      QJsonObject{{"type", "object"},
                  {"additionalProperties", false},
                  {"properties", QJsonObject{{"kind", choice({"static", "key"})},
                                             {"frame", range(0, 999999)}}},
                  {"required", QJsonArray{"kind"}}});
  properties.insert("params", paramsSchema());
  properties.insert("colors", colorsSchema());
  tools.append(operation(
      "palette.style.set_params",
      "Set typed parameters and colors of one procedural style, all or "
      "nothing. Statically or at an existing key: an entry with the wrong "
      "type, name, index or range refuses the whole call and nothing is "
      "clamped. Solid styles stay with palette.update_style",
      properties,
      {"document_id", "level_id", "style_id", "target", "params", "colors"},
      true));
}

QJsonValue executeEdit(Context& context, const QString& method,
                       const QJsonObject& params) {
  using Handler = QJsonObject (*)(Context&, Document&, const QJsonObject&);
  static const std::map<QString, Handler> handlers{
      {"palette.style.set_params", setParams},
      {"palette.style.replace_type", replaceType},
      {"palette.texture_style.create", createTextureStyle},
      {"palette.style.remap", remapStyles}};
  const auto found = handlers.find(method);
  if (found == handlers.end())
    throw Error("method_not_found", "Unknown style operation: " + method);
  auto& document = context.document(requiredString(params, "document_id"));
  const SceneScope scope(document.scene.get());
  return found->second(context, document, params);
}

}  // namespace PaletteTypes
}  // namespace GroundzeroAutomation
