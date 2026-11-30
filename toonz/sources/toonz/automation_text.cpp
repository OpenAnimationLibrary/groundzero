#include "automation_text.h"
#include "automation_drawing.h"
#include "automation_drawing_common.h"
#include "automation_drawing_digest.h"
#include "automation_vector_groups.h"
#include "typetoolvector.h"

#include "tpalette.h"
#include "tregion.h"
#include "tsimplecolorstyles.h"
#include "tstroke.h"
#include "toonz/stageunits.h"
#include "toonz/toonzscene.h"
#include "toonz/txshleveltypes.h"
#include "toonz/txshsimplelevel.h"

#include <QCryptographicHash>
#include <QFontDatabase>
#include <QGlyphRun>
#include <QJsonDocument>
#include <QRawFont>
#include <QRegularExpression>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextFrame>
#include <QTextLayout>
#include <QTextList>
#include <QTextTable>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <utility>
#include <vector>

namespace GroundzeroAutomation {
namespace {

constexpr char TextSchemas[] = R"json(
[
  {
    "name": "text.fonts",
    "inputSchema": {
      "type": "object",
      "additionalProperties": false,
      "properties": {
        "family_prefix": {
          "type": "string",
          "maxLength": 128
        },
        "offset": {
          "type": "integer",
          "minimum": 0,
          "maximum": 4096
        },
        "limit": {
          "type": "integer",
          "minimum": 1,
          "maximum": 64
        }
      },
      "required": [
        "family_prefix",
        "offset",
        "limit"
      ]
    },
    "writes": false
  },
  {
    "name": "vector.text.create",
    "inputSchema": {
      "type": "object",
      "additionalProperties": false,
      "properties": {
        "document_id": {
          "type": "string",
          "minLength": 1,
          "maxLength": 128
        },
        "expected_revision": {
          "type": "string",
          "minLength": 1,
          "maxLength": 20
        },
        "operation_id": {
          "type": "string",
          "minLength": 1,
          "maxLength": 128
        },
        "level_id": {
          "type": "string",
          "minLength": 1,
          "maxLength": 128
        },
        "drawing_id": {
          "type": "object",
          "additionalProperties": false,
          "properties": {
            "number": {
              "type": "integer",
              "minimum": 1,
              "maximum": 65535
            },
            "suffix": {
              "type": "string",
              "pattern": "^[a-z]{0,8}$"
            }
          },
          "required": [
            "number",
            "suffix"
          ]
        },
        "text": {
          "type": "string",
          "minLength": 1,
          "maxLength": 1024
        },
        "font": {
          "type": "object",
          "additionalProperties": false,
          "properties": {
            "family": {
              "type": "string",
              "minLength": 1,
              "maxLength": 256
            },
            "style": {
              "type": "string",
              "minLength": 1,
              "maxLength": 256
            },
            "size_points": {
              "type": "integer",
              "minimum": 1,
              "maximum": 256
            }
          },
          "required": [
            "family",
            "style",
            "size_points"
          ]
        },
        "baseline": {
          "type": "object",
          "additionalProperties": false,
          "properties": {
            "x": {
              "type": "number",
              "minimum": -32768,
              "maximum": 32768
            },
            "y": {
              "type": "number",
              "minimum": -32768,
              "maximum": 32768
            }
          },
          "required": [
            "x",
            "y"
          ]
        },
        "style_id": {
          "type": "integer",
          "minimum": 1,
          "maximum": 4095
        }
      },
      "required": [
        "document_id",
        "expected_revision",
        "operation_id",
        "level_id",
        "drawing_id",
        "text",
        "font",
        "baseline",
        "style_id"
      ]
    },
    "writes": true
  }
]
)json";

constexpr int MaxResponse = 1048576;
constexpr int MaxNames    = 4096;
constexpr int MaxGlyphs   = 4096;
constexpr int MaxRuns     = 1024;
constexpr int MaxPoints   = 32768;

void require(bool condition, const QString& code, const QString& message) {
  if (!condition) throw Error(code, message);
}

void boundedName(const QString& name) {
  require(!name.isEmpty(), "resource_limit",
          "Native font metadata contains an empty name.");
  require(name.size() <= 512, "resource_limit",
          "Native font name exceeds 256 scalars.");
  require(name.toUcs4().size() <= 256, "resource_limit",
          "Native font name exceeds 256 scalars.");
}

QJsonObject boundedResult(const QJsonObject& value) {
  require(QJsonDocument(value).toJson(QJsonDocument::Compact).size() + 1 <=
              MaxResponse,
          "resource_limit",
          "Text result exceeds 1 MiB; shorten the requested text.");
  return value;
}

QStringList sortedNames(QStringList names, int maximum) {
  require(names.size() <= maximum, "resource_limit",
          "Native font enumeration exceeds its bound.");
  for (const auto& name : names) boundedName(name);
  names.removeDuplicates();
  std::sort(names.begin(), names.end());
  return names;
}

QJsonObject capabilities() {
  QJsonArray formats{"plain"};
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
  formats.append("markdown");
#endif
  return {{"formats", formats},
          {"markdown_dialect", "github_no_html"},
          {"orientations", QJsonArray{"horizontal", "vertical"}},
          {"vertical_layout", "rotated_lines"},
          {"targets", QJsonObject{{"vector", "outlines"},
                                  {"toonz_raster", "not_offered"},
                                  {"full_colour",
                                   "separate_raster_composite_capability_not_"
                                   "offered"}}},
          {"type_tool_parity", false}};
}

QJsonObject fonts(const QJsonObject& params) {
  const auto prefix = params.value("family_prefix").toString();
  const int offset  = integerParam(params, "offset", 0, MaxNames, 0);
  const int limit   = integerParam(params, "limit", 1, 64, 32);
  const QFontDatabase database;
  const auto all = sortedNames(database.families(), MaxNames);
  QStringList matching;
  for (const auto& family : all)
    if (family.startsWith(prefix, Qt::CaseSensitive)) matching.append(family);
  require(offset <= matching.size(), "invalid_params",
          "Font offset exceeds the matching count.");
  const int end = std::min(offset + limit, int(matching.size()));
  QJsonArray rows;
  for (int index = offset; index < end; ++index) {
    const auto& family = matching[index];
    const auto styles  = sortedNames(database.styles(family), 128);
    rows.append(QJsonObject{{"family", family},
                            {"styles", QJsonArray::fromStringList(styles)}});
  }
  return boundedResult(
      {{"scope", "worker_host"},
       {"capabilities", capabilities()},
       {"families", rows},
       {"next_offset",
        end == matching.size() ? QJsonValue() : QJsonValue(end)}});
}

void validateText(const QString& text) {
  require(!text.isEmpty(), "invalid_params", "Text must not be empty.");
  require(text.size() <= 1024, "resource_limit",
          "Text exceeds 1024 UTF-16 code units.");
  require(text.count('\n') < 32, "resource_limit", "Text exceeds 32 lines.");
  for (int index = 0; index < text.size(); ++index) {
    const QChar character = text[index];
    if (character.isHighSurrogate()) {
      require(index + 1 < text.size() && text[index + 1].isLowSurrogate(),
              "invalid_params", "Text contains an unpaired high surrogate.");
      ++index;
      continue;
    }
    require(!character.isLowSurrogate(), "invalid_params",
            "Text contains an unpaired surrogate.");
    const bool permitted = character == '\n' || character == '\t';
    require(permitted || character.category() != QChar::Other_Control,
            "invalid_params",
            "Text contains a control character other than LF or TAB.");
    require(character != QChar(0x2028) && character != QChar(0x2029),
            "invalid_params", "Use LF for explicit text line breaks.");
  }
}

TypeToolText::TypeToolTextEntry entryFor(const QJsonObject& params) {
  const auto font = params.value("font").toObject();
  TypeToolText::TypeToolTextEntry entry;
  entry.source      = requiredString(params, "text");
  entry.font.family = requiredString(font, "family");
  entry.font.style  = requiredString(font, "style");
  entry.font.size =
      QString::number(integerParam(font, "size_points", 1, 256, 32));
  validateText(entry.source);
  const QString missing =
      automationFontUnavailable(entry.font.family, entry.font.style);
  if (!missing.isEmpty())
    throw Error("font_not_found",
                "Requested font " + missing +
                    " is not installed; inspect text.fonts.",
                {{"family", entry.font.family}, {"style", entry.font.style}});
  return entry;
}

QByteArray fontHash(const QRawFont& font) {
  return QCryptographicHash::hash(font.fontTable("name"),
                                  QCryptographicHash::Sha256)
      .toHex();
}

bool ignorableCluster(const QString& text) {
  for (const auto scalar : text.toUcs4()) {
    if (QChar::isSpace(scalar)) continue;
    if (QChar::category(scalar) == QChar::Other_Format) continue;
    return false;
  }
  return true;
}

bool hasOutline(const QGlyphRun& run) {
  bool visible = false;
  for (const auto glyph : run.glyphIndexes()) {
    require(glyph != 0, "missing_glyph",
            "A visible text cluster contains a missing glyph.");
    visible |= !run.rawFont().pathForGlyph(glyph).isEmpty();
  }
  return visible;
}

// How strictly a laid-out run must match the selected font: plain text uses
// that face only; Markdown may use any face of its family (bold, italic).
struct FacePolicy final {
  bool anyStyle = false;
};

using Ranges = std::vector<std::pair<int, int>>;

bool inRanges(const Ranges& ranges, int position) {
  for (const auto& [first, length] : ranges)
    if (position >= first && position < first + length) return true;
  return false;
}

void requireFace(const QRawFont& font, const QRawFont& selected,
                 const FacePolicy& policy, bool code) {
  const bool sameFamily = font.familyName() == selected.familyName();
  const bool same       = policy.anyStyle
                              ? sameFamily
                              : sameFamily &&
                                    font.styleName() == selected.styleName() &&
                                    fontHash(font) == fontHash(selected);
  if (same) return;
  // The face the layout chose instead, so a refusal says what it fell back to.
  QJsonObject details{{"family", font.familyName()},
                      {"style", font.styleName()}};
  if (code) details.insert("reason", "code_font");
  throw Error("font_fallback",
              code ? "A code run uses a fixed-pitch font of another family; "
                     "Markdown code is not offered."
                   : "A visible text cluster uses a different font face.",
              details);
}

void visibleCluster(const QTextLayout& layout, int first, int end,
                    const QRawFont& selected, const FacePolicy& policy,
                    bool code) {
  const auto runs = layout.glyphRuns(first, end - first);
  bool outline    = false;
  for (const auto& run : runs) {
    requireFace(run.rawFont(), selected, policy, code);
    outline |= hasOutline(run);
  }
  require(outline, "unsupported_outline",
          "A visible text cluster has no vector outline.");
}

void inspectClusters(const QTextLayout& layout, const QString& text,
                     const QRawFont& selected, const FacePolicy& policy,
                     const Ranges& fixedPitch) {
  int first = 0;
  for (int end = 1; end <= text.size(); ++end) {
    if (end != text.size() && !layout.isValidCursorPosition(end)) continue;
    if (!ignorableCluster(text.mid(first, end - first)))
      visibleCluster(layout, first, end, selected, policy,
                     inRanges(fixedPitch, first));
    first = end;
  }
}

// Markdown code: the importer gives code spans and code blocks the system's
// fixed font (QFontDatabase::FixedFont), and later Qt 5.15 releases and Qt 6
// also mark spans fixed-pitch. Qt 5.15.2 only sets the font, and no
// platform's fixed font requests fixed pitch (Windows' is Courier New), so a
// format that names that font's family is code as well. Other Markdown never
// names a family.
bool codeFormat(const QTextCharFormat& format) {
  if (format.fontFixedPitch()) return true;
  bool namesFamily = format.hasProperty(QTextFormat::FontFamilies);
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
  namesFamily |= format.hasProperty(QTextFormat::FontFamily);
#endif
  if (!namesFamily) return false;
  return format.font().family() ==
         QFontDatabase::systemFont(QFontDatabase::FixedFont).family();
}

bool codeBlock(const QTextBlock& block) {
  if (codeFormat(block.charFormat())) return true;
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
  return block.blockFormat().hasProperty(QTextFormat::BlockCodeFence);
#else
  return false;
#endif
}

Ranges fixedPitchRanges(const QTextBlock& block) {
  Ranges ranges;
  if (codeBlock(block)) ranges.emplace_back(0, block.length());
  for (auto it = block.begin(); !it.atEnd(); ++it) {
    const auto fragment = it.fragment();
    if (codeFormat(fragment.charFormat()))
      ranges.emplace_back(fragment.position() - block.position(),
                          fragment.length());
  }
  return ranges;
}

// Images are never loaded: an image in Markdown has no outline to place.
void refuseImages(const QTextBlock& block) {
  for (auto it = block.begin(); !it.atEnd(); ++it)
    if (it.fragment().charFormat().isImageFormat())
      throw Error("unsupported_outline",
                  "Markdown images are not loaded and have no outline.",
                  {{"reason", "markdown_image"}});
}

QJsonArray countedElements(const std::map<QString, int>& counts) {
  QJsonArray result;
  for (const auto& [name, count] : counts)
    if (count > 0)
      result.append(QJsonObject{{"element", name}, {"count", count}});
  return result;
}

// What the Markdown became in the laid-out document.
QJsonArray markdownElements(const QTextDocument& document) {
  std::map<QString, int> counts;
  std::set<const QTextList*> lists;
  for (auto block = document.begin(); block.isValid(); block = block.next()) {
    const auto format = block.blockFormat();
    if (format.headingLevel() > 0) ++counts["heading"];
    if (const auto* list = block.textList()) {
      ++counts["list_item"];
      lists.insert(list);
    }
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    if (format.hasProperty(QTextFormat::BlockQuoteLevel)) ++counts["quote"];
#endif
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const auto fragment = it.fragment().charFormat();
      if (fragment.fontWeight() >= QFont::Bold && format.headingLevel() == 0)
        ++counts["strong"];
      if (fragment.fontItalic()) ++counts["emphasis"];
      if (fragment.fontStrikeOut()) ++counts["strikethrough"];
      if (fragment.isAnchor()) ++counts["link"];
    }
  }
  counts["list"] = int(lists.size());
  for (const auto* frame : document.rootFrame()->childFrames())
    if (qobject_cast<const QTextTable*>(frame)) ++counts["table"];
  return countedElements(counts);
}

struct FontInspection final {
  QRawFont selected;
  FacePolicy policy;
  bool markdown = false;
  QJsonArray runs;
  QJsonArray elements;
  int glyphs = 0;

  FontInspection(const TypeToolText::TypeToolFontSettings& settings,
                 bool markdownSource)
      : selected(QRawFont::fromFont(QFontDatabase().font(
            settings.family, settings.style, settings.size.toInt())))
      , markdown(markdownSource) {
    require(selected.isValid(), "font_not_found",
            "Native selected font face is unavailable.");
    policy.anyStyle = markdownSource;
  }

  void append(const QGlyphRun& run, int block) {
    const auto indexes = run.glyphIndexes();
    if (indexes.isEmpty()) return;
    require(runs.size() < MaxRuns, "resource_limit",
            "Text exceeds 1024 native font runs.");
    require(indexes.size() <= MaxGlyphs - glyphs, "resource_limit",
            "Text exceeds 4096 native glyphs.");
    glyphs += indexes.size();
    const auto font = run.rawFont();
    boundedName(font.familyName());
    boundedName(font.styleName());
    require(std::isfinite(font.pixelSize()) && font.pixelSize() > 0 &&
                font.pixelSize() <= 1024,
            "resource_limit",
            "Native text pixel size exceeds the admitted bounds.");
    QJsonArray ids;
    for (const auto id : indexes) {
      require(id != 0, "missing_glyph",
              "Native text run contains a missing glyph.");
      ids.append(static_cast<double>(id));
    }
    runs.append(QJsonObject{
        {"block", block},
        {"family", font.familyName()},
        {"style", font.styleName()},
        {"pixel_size", font.pixelSize()},
        {"right_to_left", run.isRightToLeft()},
        {"glyph_ids", ids},
        {"name_table_sha256", QString::fromLatin1(fontHash(font))}});
  }

  void inspect(const QTextDocument& document) {
    int blockIndex = 0;
    for (auto block = document.begin(); block.isValid();
         block      = block.next(), ++blockIndex) {
      if (markdown) refuseImages(block);
      const auto* layout = block.layout();
      inspectClusters(*layout, block.text(), selected, policy,
                      markdown ? fixedPitchRanges(block) : Ranges());
      for (int line = 0; line < layout->lineCount(); ++line)
        for (const auto& run : layout->lineAt(line).glyphRuns())
          append(run, blockIndex);
    }
    if (markdown) elements = markdownElements(document);
  }
};

TPointD baselineFor(const QJsonObject& params) {
  const auto baseline = params.value("baseline").toObject();
  const TPointD point(baseline.value("x").toDouble(),
                      baseline.value("y").toDouble());
  require(baseline.value("x").isDouble() && baseline.value("y").isDouble(),
          "invalid_params", "Text baseline requires numeric x and y.");
  require(std::isfinite(point.x) && std::isfinite(point.y), "invalid_params",
          "Text baseline coordinates must be finite.");
  require(std::abs(point.x) <= 32768 && std::abs(point.y) <= 32768,
          "invalid_params", "Text baseline coordinates exceed native bounds.");
  return point;
}

void boundedCoordinate(double coordinate) {
  require(std::isfinite(coordinate) && std::abs(coordinate) <= 32768,
          "resource_limit",
          "Text outline exceeds native coordinate bounds; reduce size or "
          "baseline.");
}

void inspectPaths(const TypeToolText::OutlineLayout& layout, double scale,
                  const TPointD& baseline) {
  int elements = 0;
  for (const auto& path : layout.paths) {
    require(path.elementCount() <= MaxPoints - elements, "resource_limit",
            "Text layout exceeds 32768 outline elements.");
    elements += path.elementCount();
    for (int index = 0; index < path.elementCount(); ++index) {
      const auto element = path.elementAt(index);
      boundedCoordinate(baseline.x + scale * element.x);
      boundedCoordinate(baseline.y - scale * element.y);
    }
  }
  require(elements != 0, "unsupported_outline",
          "Text contains no drawable vector outlines.");
}

void inspectStrokes(const TVectorImageP& image) {
  const auto count = image->getStrokeCount();
  require(count != 0, "unsupported_outline",
          "Native text conversion produced no strokes.");
  require(count <= 4096, "resource_limit",
          "Native text conversion exceeds 4096 strokes.");
  int points = 0;
  for (UINT index = 0; index < count; ++index) {
    const auto* stroke = image->getStroke(index);
    const int size     = stroke->getControlPointCount();
    require(size <= 1025 && size <= MaxPoints - points, "resource_limit",
            "Native text conversion exceeds control point bounds.");
    points += size;
    for (int point = 0; point < size; ++point) {
      const auto control = stroke->getControlPoint(point);
      boundedCoordinate(control.x);
      boundedCoordinate(control.y);
    }
  }
}

void inspectRegions(const TVectorImageP& image) {
  require(image->getRegionCount() <= 4096, "resource_limit",
          "Text exceeds 4096 native regions.");
  std::vector<std::pair<TRegion*, int>> pending;
  for (UINT index = 0; index < image->getRegionCount(); ++index)
    pending.emplace_back(image->getRegion(index), 0);
  int edges = 0;
  for (size_t index = 0; index < pending.size(); ++index) {
    auto* region    = pending[index].first;
    const int depth = pending[index].second;
    require(depth <= 16, "resource_limit",
            "Text region nesting exceeds depth 16.");
    require(region->getEdgeCount() <= UINT(65536 - edges), "resource_limit",
            "Text exceeds 65536 native region edges.");
    edges += region->getEdgeCount();
    TPointD point;
    require(region->getInternalPoint(point), "unsupported_outline",
            "Native outline classification failed to find a region interior "
            "point.");
    require(pending.size() + region->getSubregionCount() <= 4096,
            "resource_limit",
            "Text exceeds 4096 native regions including children.");
    for (UINT child = 0; child < region->getSubregionCount(); ++child)
      pending.emplace_back(region->getSubregion(child), depth + 1);
  }
}

TXshSimpleLevel* targetLevel(Document& document, const QJsonObject& params,
                             bool newDrawing) {
  auto* level =
      document.level(requiredString(params, "level_id"))->getSimpleLevel();
  require(level && level->getType() == PLI_XSHLEVEL, "unsupported_type",
          "Text creation requires an owned vector level.");
  require(!level->isReadOnly(), "locked", "Text level is read-only.");
  require(level->getPalette(), "unsupported_type",
          "Text level has no native palette.");
  require(!level->getPalette()->isLocked(), "locked",
          "Text level palette is locked.");
  require(!newDrawing || level->getFrameCount() < 4096, "resource_limit",
          "Text level already has 4096 drawings.");
  validateDrawingProfile(level);
  return level;
}

TFrameId newFrame(TXshSimpleLevel* level, const QJsonObject& params) {
  const auto drawing = params.value("drawing_id").toObject();
  const int number   = integerParam(drawing, "number", 1, 65535, 1);
  const auto suffix  = drawing.value("suffix").toString();
  const QRegularExpression pattern(
      QRegularExpression::anchoredPattern(QStringLiteral("[a-z]{0,8}")));
  require(pattern.match(suffix).hasMatch(), "invalid_params",
          "Text drawing suffix is invalid.");
  const TFrameId frame(number, suffix);
  require(!level->isFid(frame), "already_exists",
          "Text drawing already exists; choose a new ID.");
  return frame;
}

int selectedStyle(TXshSimpleLevel* level, const QJsonObject& params) {
  const int id        = integerParam(params, "style_id", 1, 4095, 1);
  const auto* palette = level->getPalette();
  require(id < palette->getStyleCount(), "invalid_params",
          "Text style index does not exist.");
  const auto* style = palette->getStyle(id);
  require(style && typeid(*style) == typeid(TSolidColorStyle),
          "unsupported_style",
          "Text creation requires an existing solid palette style.");
  return id;
}

// ---- Options of one call
// ------------------------------------------------------

// A drawing's strokes [first, first + count) that an earlier result owns, and
// what the caller proved about them (D-DT-5).
struct ReplaceRequest final {
  bool present = false;
  int first    = -1;
  int count    = -1;
  QString currentDigest;
  QString generatedDigest;
  QString policy;
};

struct TextOptions final {
  TypeToolText::TypeToolTextEntry entry;
  bool vertical = false;
  bool append   = false;
  ReplaceRequest replace;
};

QString optionString(const QJsonObject& params, const QString& key,
                     const QString& fallback, const QStringList& allowed) {
  if (!params.contains(key)) return fallback;
  const QString value = params.value(key).toString();
  require(allowed.contains(value), "invalid_params",
          key + " is " + allowed.join(", ") + ".");
  return value;
}

ReplaceRequest parseReplace(const QJsonObject& params, bool append) {
  ReplaceRequest replace;
  if (!params.contains("replace")) return replace;
  const auto object       = params.value("replace").toObject();
  replace.present         = true;
  replace.currentDigest   = requiredString(object, "current_content_digest");
  replace.generatedDigest = requiredString(object, "generated_content_digest");
  replace.policy = optionString(object, "modification_policy", "",
                                {"refuse_if_modified", "replace_modified"});
  const bool whole =
      object.value("first_index").isNull() && object.value("count").isNull();
  const bool span = object.value("first_index").isDouble() &&
                    object.value("count").isDouble();
  require(append ? span : whole, "invalid_params",
          append ? "Replacing an appended group names its first_index and "
                   "count."
                 : "Replacing a new drawing's content takes null first_index "
                   "and count.");
  if (span) {
    replace.first = integerParam(object, "first_index", 0, 4095, 0);
    replace.count = integerParam(object, "count", 1, 4096, 1);
  }
  return replace;
}

TextOptions parseOptions(const QJsonObject& params) {
  TextOptions options;
  options.entry = entryFor(params);
  const QString format =
      optionString(params, "format", "plain", {"plain", "markdown"});
  const QString orientation = optionString(params, "orientation", "horizontal",
                                           {"horizontal", "vertical"});
  const QString placement   = optionString(params, "placement", "new_drawing",
                                           {"new_drawing", "append_group"});
  const bool markdown       = format == "markdown";
  require(markdown || !params.contains("preserve_line_breaks"),
          "invalid_params", "preserve_line_breaks goes with Markdown text.");
#if QT_VERSION < QT_VERSION_CHECK(5, 14, 0)
  require(!markdown, "unsupported_format",
          "Markdown needs Qt 5.14 or later in this build.");
#endif
  if (markdown)
    options.entry.format = TypeToolText::TypeToolTextFormat::Markdown;
  options.entry.preserveSourceLineBreaks =
      !params.contains("preserve_line_breaks") ||
      params.value("preserve_line_breaks").toBool();
  options.vertical = orientation == "vertical";
  options.append   = placement == "append_group";
  options.replace  = parseReplace(params, options.append);
  return options;
}

// ---- The text as strokes
// ------------------------------------------------------

struct TextGeometry final {
  TVectorImageP image;
  // The outlines as the drawing sees them, for painting regions.
  QList<QPainterPath> paths;
  QJsonArray runs;
  QJsonArray elements;
  double scale = 1;
};

TextGeometry buildGeometry(const TextOptions& options, TXshSimpleLevel* level,
                           int style, const TPointD& baseline) {
  TextGeometry geometry;
  FontInspection inspection(
      options.entry.font,
      options.entry.format == TypeToolText::TypeToolTextFormat::Markdown);
  const auto layout = TypeToolText::buildOutlineLayout(
      options.entry, options.vertical,
      [&](const QTextDocument& value) { inspection.inspect(value); });
  require(layout.supported, "unsupported_format",
          "Markdown needs Qt 5.14 or later in this build.");
  geometry.scale = Stage::inch / Stage::standardDpi;
  inspectPaths(layout, geometry.scale, baseline);
  geometry.image = TypeToolText::vectorizeOutlineLayout(
      layout, geometry.scale, style, [](const TVectorImageP& value) {
        inspectStrokes(value);
        inspectRegions(value);
      });
  geometry.image->setPalette(level->getPalette());
  geometry.image->transform(TTranslation(baseline));
  inspectStrokes(geometry.image);
  inspectRegions(geometry.image);
  const QTransform toDrawing(geometry.scale, 0, 0, -geometry.scale, baseline.x,
                             baseline.y);
  for (const QPainterPath& path : layout.paths)
    geometry.paths.append(toDrawing.map(path));
  geometry.runs     = inspection.runs;
  geometry.elements = inspection.elements;
  return geometry;
}

// ---- Where the strokes go
// -------------------------------------------------------

// The drawing a call publishes, with what it owns and what it asked for.
struct Candidate final {
  TVectorImageP before;
  TVectorImageP after;
  // The strokes the generated text owns: [first, first + count), or -1 for the
  // whole drawing.
  int first = -1;
  int count = 0;
  VectorBase::PlanRequest request;
  bool replacedModified = false;
};

std::set<int> idsOf(const TVectorImage& image, int first, int count) {
  std::set<int> ids;
  for (int index = first; index < first + count; ++index)
    ids.insert(image.getStroke(index)->getId());
  return ids;
}

QString ownedDigest(const TVectorImageP& image, int first, int count) {
  if (first < 0) return drawingContentDigest(TImageP(image.getPointer()));
  return vectorStrokesDigest(*image, first, count, 0);
}

// What the caller proved about the target; true when it differs from what
// the earlier call generated and the caller said to replace it anyway.
bool authorizeReplace(const ReplaceRequest& replace,
                      const TVectorImageP& existing) {
  if (replace.first >= 0) {
    const auto structure = DrawingCommon::groupStructure(existing);
    bool owned           = !structure.nested && structure.entered == 0;
    bool found           = false;
    for (const auto& group : structure.groups)
      found |= group.first == replace.first && group.count == replace.count &&
               group.depth == 1;
    require(owned && found, "unsupported_target",
            "replace names strokes that are not one flat group.");
  }
  const QString now = ownedDigest(existing, replace.first, replace.count);
  if (now != replace.currentDigest)
    throw Error("stale_target", "The text changed since it was read.",
                {{"reason", "content_changed"}, {"content_digest", now}});
  const bool modified = now != replace.generatedDigest;
  if (modified && replace.policy == "refuse_if_modified")
    throw Error(
        "unsupported_target",
        "The text was changed after it was generated; replace it "
        "explicitly with replace_modified.",
        {{"reason", "modified_since_generated"}, {"content_digest", now}});
  return modified;
}

TStroke* copyOf(const TStroke& stroke) {
  std::vector<TThickPoint> points;
  for (int index = 0; index < stroke.getControlPointCount(); ++index)
    points.push_back(stroke.getControlPoint(index));
  auto* result = new TStroke(points);
  result->setStyle(stroke.getStyle());
  result->setSelfLoop(stroke.isSelfLoop());
  return result;
}

// The editor's rule (vectorizeOutlineLayout): a region is painted when its
// internal point lies inside an outline.
void paintGlyphRegion(TRegion* region, const QList<QPainterPath>& paths,
                      int style) {
  TPointD point;
  bool inside = false;
  if (region->getInternalPoint(point))
    for (const QPainterPath& path : paths)
      inside |= path.contains(QPointF(point.x, point.y));
  region->setStyle(inside ? style : 0);
  for (UINT index = 0; index < region->getSubregionCount(); ++index)
    paintGlyphRegion(region->getSubregion(index), paths, style);
}

void paintGroupRegions(TVectorImage& image, int first, int count,
                       const QList<QPainterPath>& paths, int style) {
  image.findRegions();
  for (UINT index = 0; index < image.getRegionCount(); ++index) {
    TRegion* region = image.getRegion(index);
    const int owner = region->getEdgeCount() ? region->getEdge(0)->m_index : -1;
    if (owner >= first && owner < first + count)
      paintGlyphRegion(region, paths, style);
  }
}

// The existing drawing with the text as one flat group on top, or in place of
// the group it regenerates.
Candidate appendCandidate(const TVectorImageP& existing,
                          const TextGeometry& text, int style,
                          const ReplaceRequest& replace) {
  Candidate candidate;
  candidate.before = existing;
  TVectorImageP image(existing->cloneImage());
  const auto structure = DrawingCommon::groupStructure(existing);
  require(!structure.nested && structure.entered == 0, "unsupported_grouping",
          "Text is appended to flat drawings only.");
  if (replace.present) {
    candidate.replacedModified = authorizeReplace(replace, existing);
    candidate.request.touchedIds =
        idsOf(*existing, replace.first, replace.count);
    candidate.request.strokesRemoved = replace.count;
    std::vector<int> removed;
    for (int index = replace.first; index < replace.first + replace.count;
         ++index)
      removed.push_back(index);
    image->removeStrokes(removed, true, true);
  }
  const int added = int(text.image->getStrokeCount());
  const int start = int(image->getStrokeCount());
  for (int index = 0; index < added; ++index) {
    TStroke* stroke = copyOf(*text.image->getStroke(index));
    candidate.request.touchedIds.insert(stroke->getId());
    candidate.request.roleRequestedIds.insert(stroke->getId());
    image->addStroke(stroke, false);
  }
  image->group(start, added);
  candidate.first = start;
  if (replace.present && replace.first < start) {
    require(image->canMoveStrokes(start, added, replace.first),
            "unsupported_grouping",
            "The regenerated group cannot take the old group's place.");
    image->moveStrokes(start, added, replace.first);
    candidate.first = replace.first;
  }
  paintGroupRegions(*image, candidate.first, added, text.paths, style);
  candidate.count                = added;
  candidate.after                = image;
  candidate.request.strokesAdded = added;
  return candidate;
}

Candidate drawingCandidate(const TVectorImageP& existing,
                           const TextGeometry& text,
                           const ReplaceRequest& replace,
                           TXshSimpleLevel* level) {
  Candidate candidate;
  candidate.after                = text.image;
  candidate.request.strokesAdded = int(text.image->getStrokeCount());
  candidate.request.touchedIds =
      idsOf(*text.image, 0, candidate.request.strokesAdded);
  candidate.request.roleRequestedIds = candidate.request.touchedIds;
  if (replace.present) {
    candidate.replacedModified = authorizeReplace(replace, existing);
    const int removed          = int(existing->getStrokeCount());
    const auto old             = idsOf(*existing, 0, removed);
    candidate.request.touchedIds.insert(old.begin(), old.end());
    candidate.request.strokesRemoved = removed;
    candidate.before                 = existing;
    return candidate;
  }
  candidate.before = new TVectorImage;
  candidate.before->setPalette(level->getPalette());
  return candidate;
}

// Replacing generated text regenerates its paint: the caller's digests are the
// consent for the owned strokes' regions, so those two kinds are not asked
// for again (AM-VT-4).
void ownedReplacement(Plan& plan) {
  QStringList kept;
  for (const QString& kind : plan.unrequested)
    if (kind != "painted_region_lost" && kind != "painted_region_restyled")
      kept.append(kind);
  if (kept.size() == plan.unrequested.size()) return;
  plan.unrequested = kept;
  plan.reported.insert("unrequested", QJsonArray::fromStringList(kept));
  plan.digest = planDigest(plan.reported);
}

// ---- The result
// ---------------------------------------------------------------

QJsonObject boundsOf(const TVectorImage& image, int first, int count) {
  TRectD box;
  bool any = false;
  for (int index = first; index < first + count; ++index) {
    const TRectD one = image.getStroke(index)->getBBox();
    box              = any ? box + one : one;
    any              = true;
  }
  return {{"x0", box.x0}, {"y0", box.y0}, {"x1", box.x1}, {"y1", box.y1}};
}

QJsonValue groupIndexOf(const TVectorImageP& image, int first, int count) {
  if (first < 0) return count == 1 ? QJsonValue() : QJsonValue(0);
  const auto structure = DrawingCommon::groupStructure(image);
  for (size_t index = 0; index < structure.groups.size(); ++index)
    if (structure.groups[index].first == first) return int(index);
  return QJsonValue();
}

struct Outcome final {
  bool changed = false;
  bool dryRun  = false;
  TVectorImageP image;
  VectorBase::VectorPlan plan;
};

QJsonObject resultFor(Document& document, const QJsonObject& params,
                      const TextOptions& options, const TextGeometry& text,
                      const Candidate& candidate, const Outcome& outcome) {
  const TVectorImageP& image = outcome.image;
  const int first            = candidate.first < 0 ? 0 : candidate.first;
  const int count =
      candidate.first < 0 ? int(image->getStrokeCount()) : candidate.count;
  QJsonArray indices;
  for (int index = first; index < first + count; ++index) indices.append(index);
  const QString revision =
      QString::number(document.revision + (outcome.changed ? 1 : 0));
  const double scale = text.scale;
  const QJsonValue ownedFirst =
      candidate.first < 0 ? QJsonValue() : QJsonValue(candidate.first);
  const QJsonValue ownedCount =
      candidate.first < 0 ? QJsonValue() : QJsonValue(candidate.count);
  QJsonObject result{
      {"changed", outcome.changed},
      {"dry_run", outcome.dryRun},
      {"document_id", document.id},
      {"operation_id", params.value("operation_id")},
      {"revision", revision},
      {"level_id", params.value("level_id")},
      {"drawing_id", params.value("drawing_id")},
      {"geometry_revision", revision},
      {"geometry_units", "native_vector"},
      {"native_units_per_qt_pixel", Stage::inch / Stage::standardDpi},
      {"baseline", params.value("baseline")},
      {"bounds", candidate.first < 0 ? boundsOf(*image, 0, count)
                                     : boundsOf(*image, first, count)},
      {"stroke_indices", indices},
      {"group_index", groupIndexOf(image, candidate.first, count)},
      {"style_id", params.value("style_id")},
      {"source_recipe", QJsonObject{{"text", params.value("text")},
                                    {"font", params.value("font")}}},
      {"font_runs", text.runs},
      {"editable_as", "native_vector_strokes"},
      {"semantic_text_persisted", false},
      {"undo_available", false},
      {"format",
       options.entry.format == TypeToolText::TypeToolTextFormat::Markdown
           ? "markdown"
           : "plain"},
      {"orientation", options.vertical ? "vertical" : "horizontal"},
      {"y_axis",
       QJsonObject{
           {"source", "qt_down"},
           {"target", "drawing_up"},
           {"matrix",
            QJsonArray{scale, 0, 0, -scale,
                       params.value("baseline").toObject().value("x"),
                       params.value("baseline").toObject().value("y")}}}},
      {"markdown_elements", text.elements},
      {"owned",
       QJsonObject{{"first_index", ownedFirst},
                   {"count", ownedCount},
                   {"content_digest",
                    ownedDigest(image, candidate.first, candidate.count)}}},
      {"replaced_modified_content", candidate.replacedModified},
      {"content_digest", drawingContentDigest(TImageP(image.getPointer()))},
      {"topology_digest", outcome.changed ? outcome.plan.topologyAfter
                                          : outcome.plan.topologyBefore},
      {"plan", outcome.plan.plan.reported},
      {"plan_digest", outcome.plan.plan.digest}};
  if (options.vertical) result.insert("vertical_layout", "rotated_lines");
  return result;
}

QJsonObject createText(Context& context, const QJsonObject& params) {
  auto& document      = context.document(requiredString(params, "document_id"));
  const auto options  = parseOptions(params);
  const auto request =
      consequenceRequest(params, VectorBase::vectorLossKinds());
  const bool existing = options.append || options.replace.present;
  auto* level         = targetLevel(document, params, !existing);
  const auto frame =
      existing ? DrawingCommon::frameId(params) : newFrame(level, params);
  const int style     = selectedStyle(level, params);
  const auto baseline = baselineFor(params);
  TVectorImageP current;
  if (existing) {
    current = DrawingCommon::vectorFor(level, frame);
    require(!level->isFrameReadOnly(frame), "locked",
            "The text drawing is read-only.");
  }
  const auto text = buildGeometry(options, level, style, baseline);
  auto candidate =
      options.append ? appendCandidate(current, text, style, options.replace)
                     : drawingCandidate(current, text, options.replace, level);
  requireAssetGrowth(*document.scene, automationImageBytes(candidate.after),
                     existing ? 0 : 1);
  const auto canonical = VectorBase::canonicalVector(
      context, candidate.after, level->getPalette(), frame);
  inspectStrokes(canonical.image);
  inspectRegions(canonical.image);
  Outcome outcome;
  outcome.image = canonical.image;
  outcome.plan  = VectorBase::vectorPlan(*candidate.before, *canonical.image,
                                         candidate.request);
  if (options.replace.present) ownedReplacement(outcome.plan.plan);
  outcome.dryRun = request.dryRun;
  outcome.changed =
      !request.dryRun &&
      (!existing ||
       drawingContentDigest(TImageP(current.getPointer())) !=
           drawingContentDigest(TImageP(canonical.image.getPointer())));
  const auto result = boundedResult(
      resultFor(document, params, options, text, candidate, outcome));
  if (request.dryRun) return result;
  requireAcceptedPlan(outcome.plan.plan, request);
  if (outcome.changed) DrawingCommon::publish(context, level, frame, canonical);
  return result;
}

}  // namespace

namespace {

QJsonObject digestSchema() {
  return {{"type", "string"},
          {"minLength", 71},
          {"maxLength", 71},
          {"pattern", "^sha256:[0-9a-f]{64}$"}};
}

QJsonObject nullable(const QJsonObject& schema) {
  return {{"oneOf", QJsonArray{schema, QJsonObject{{"type", "null"}}}}};
}

QJsonObject enumOf(const QStringList& values) {
  return {{"type", "string"}, {"enum", QJsonArray::fromStringList(values)}};
}

QJsonObject replaceSchema() {
  const auto bounded = [](int minimum, int maximum) {
    return QJsonObject{
        {"type", "integer"}, {"minimum", minimum}, {"maximum", maximum}};
  };
  const QJsonObject properties{
      {"first_index", nullable(bounded(0, 4095))},
      {"count", nullable(bounded(1, 4096))},
      {"current_content_digest", digestSchema()},
      {"generated_content_digest", digestSchema()},
      {"modification_policy",
       enumOf({"refuse_if_modified", "replace_modified"})}};
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties", properties},
          {"required",
           QJsonArray{"first_index", "count", "current_content_digest",
                      "generated_content_digest", "modification_policy"}}};
}

// The options and the consequence protocol of vector.text.create (w5-vector
// slice VT) on top of the plain-text schema above.
QJsonObject createProperties(QJsonObject properties) {
  properties.insert("format", enumOf({"plain", "markdown"}));
  properties.insert("preserve_line_breaks", QJsonObject{{"type", "boolean"}});
  properties.insert("orientation", enumOf({"horizontal", "vertical"}));
  properties.insert("placement", enumOf({"new_drawing", "append_group"}));
  properties.insert("replace", replaceSchema());
  const auto consequences =
      consequenceInputProperties(VectorBase::vectorLossKinds());
  for (auto it = consequences.begin(); it != consequences.end(); ++it)
    properties.insert(it.key(), it.value());
  return properties;
}

}  // namespace

QJsonArray textOperations() {
  const auto schemas = QJsonDocument::fromJson(TextSchemas).array();
  const QStringList descriptions{
      "List bounded installed native font families/styles on this worker host, "
      "with what text creation offers (formats, orientations, targets).",
      "Create editable vector outlines from native text. Uses the "
      "application's own layout: plain text, or GitHub-flavoured Markdown in "
      "the faces of "
      "the selected family (code and images are refused by name), horizontal "
      "or vertical (rotated lines). placement new_drawing makes a drawing; "
      "append_group adds one flat group on top of an existing drawing. "
      "replace regenerates an owned result after the caller proves its "
      "digest. Every call returns its plan; dry_run returns it and changes "
      "nothing. Fallback fonts, missing glyphs and unclassifiable regions are "
      "refused before publication."};
  QJsonArray result;
  for (int index = 0; index < schemas.size(); ++index) {
    const auto definition = schemas[index].toObject();
    auto schema           = definition.value("inputSchema").toObject();
    if (definition.value("name").toString() == "vector.text.create")
      schema.insert("properties",
                    createProperties(schema.value("properties").toObject()));
    auto descriptor =
        operation(definition.value("name").toString(), descriptions[index],
                  schema.value("properties").toObject(),
                  schema.value("required").toArray(),
                  definition.value("writes").toBool());
    descriptor.insert("inputSchema", schema);
    result.append(descriptor);
  }
  return result;
}

QJsonValue executeText(Context& context, const QString& method,
                       const QJsonObject& params) {
  if (method == "text.fonts") return fonts(params);
  if (method == "vector.text.create") return createText(context, params);
  throw Error("method_not_found", "Unknown text operation: " + method);
}

QString automationFontUnavailable(const QString& family, const QString& style) {
  const QFontDatabase database;
  if (!sortedNames(database.families(), MaxNames).contains(family))
    return "family";
  if (!sortedNames(database.styles(family), 128).contains(style))
    return "style";
  return QString();
}

}  // namespace GroundzeroAutomation
