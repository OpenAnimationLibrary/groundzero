// SVG conversion (contract conversion-production, slice V4): the bounded
// pre-scan the worker runs on a copied SVG file before the native reader
// sees it in a conversion helper.

#include "automation_svg.h"

#include <QFile>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QXmlStreamReader>

namespace GroundzeroAutomation {
namespace {

constexpr qint64 MaxSvgBytes = 8 * 1024 * 1024;
constexpr int MaxSvgElements = 100000;
constexpr int MaxSvgDepth    = 64;
// The native reader's buffers: element ids, unit tokens and the colour
// separators of rgb() hold 49, 7 and 31 characters.
constexpr int MaxSvgId       = 49;
constexpr int MaxSvgUnit     = 7;
constexpr int MaxSvgColorGap = 31;

[[noreturn]] void refuse(const QString& reason, const QString& message) {
  throw Error("invalid_asset", message, {{"reason", reason}});
}

QString elementLoss(const QString& name) {
  static const QHash<QString, QString> losses{
      {"linearGradient", "gradients"},
      {"radialGradient", "gradients"},
      {"text", "text"},
      {"tspan", "text"},
      {"textPath", "text"},
      {"image", "images"},
      {"mask", "masks"},
      {"clipPath", "clip_paths"},
      {"pattern", "patterns"},
      {"style", "style_sheets"},
      {"g", "group_hierarchy"},
      {"use", "references"},
      {"symbol", "references"},
      {"filter", "filters"},
      {"foreignObject", "foreign_objects"}};
  return losses.value(name);
}

bool hidden(const QXmlStreamAttributes& attributes) {
  const QString style = attributes.value("style").toString().remove(' ');
  return attributes.value("display") == QLatin1String("none") ||
         attributes.value("visibility") == QLatin1String("hidden") ||
         style.contains("display:none") || style.contains("visibility:hidden");
}

void requireTokens(const QXmlStreamAttribute& attribute) {
  const QString name  = attribute.name().toString();
  const QString value = attribute.value().toString();
  if (name == "id" && value.size() > MaxSvgId)
    refuse("id_too_long", "An element id is longer than the SVG reader holds.");
  if (name == "width" || name == "height") {
    static const QRegularExpression unit("^\\s*[-+0-9.eE]*\\s*(\\S*)");
    if (unit.match(value).captured(1).size() > MaxSvgUnit)
      refuse("unit_too_long", "A unit is longer than the SVG reader holds.");
  }
  static const QRegularExpression gap(
      QString("[%, \\t]{%1,}").arg(MaxSvgColorGap + 1));
  if (value.contains("rgb(") && gap.match(value).hasMatch())
    refuse("color_too_long",
           "An rgb() colour is longer than the SVG reader holds.");
}

void attributeLosses(const QXmlStreamAttributes& attributes,
                     QSet<QString>& losses) {
  for (const QXmlStreamAttribute& attribute : attributes) {
    requireTokens(attribute);
    const QString name  = attribute.name().toString();
    const QString value = attribute.value().toString();
    if (value.contains("url(")) losses.insert("paint_servers");
    if (name == "clip-path") losses.insert("clip_paths");
    if (name == "mask") losses.insert("masks");
    if (name == "class") losses.insert("style_sheets");
    if (value.trimmed().endsWith('%')) losses.insert("percentages");
  }
  if (hidden(attributes)) losses.insert("hidden_elements");
}

}  // namespace

SvgScan scanSvg(const QString& path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly))
    throw Error("io_error", "An SVG copy cannot be read.");
  if (file.size() > MaxSvgBytes)
    throw Error("resource_limit", "An SVG file exceeds 8 MiB.",
                {{"limit", "svg_bytes"}});
  QXmlStreamReader xml(&file);
  QSet<QString> losses;
  SvgScan scan;
  int depth = 0;
  while (!xml.atEnd()) {
    const QXmlStreamReader::TokenType token = xml.readNext();
    if (token == QXmlStreamReader::EndElement) --depth;
    if (token == QXmlStreamReader::DTD)
      refuse("dtd", "An SVG with a document type declaration is refused.");
    if (token != QXmlStreamReader::StartElement) continue;
    if (++scan.elements > MaxSvgElements || ++depth > MaxSvgDepth)
      throw Error("resource_limit",
                  "An SVG exceeds 100,000 elements or 64 levels of nesting.",
                  {{"limit", "svg_elements"}});
    const QString name = xml.name().toString();
    if (scan.elements == 1 && name != "svg")
      refuse("not_svg", "The file's root element is not svg.");
    const QString loss = elementLoss(name);
    if (!loss.isEmpty()) losses.insert(loss);
    attributeLosses(xml.attributes(), losses);
  }
  if (xml.hasError() || scan.elements == 0)
    refuse("malformed", "The SVG is not well-formed XML.");
  scan.losses = QStringList(losses.begin(), losses.end());
  scan.losses.sort();
  return scan;
}

}  // namespace GroundzeroAutomation
