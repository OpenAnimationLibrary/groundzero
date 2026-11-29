#include "automation_text.h"
#include "automation_drawing_digest.h"
#include "automation_vector_regions.h"
#include "typetoolvector.h"

#include "timage_io.h"
#include "tlevel_io.h"
#include "tlevel.h"
#include "tpalette.h"
#include "tregion.h"
#include "tstroke.h"
#include "toonz/toonzscene.h"
#include "toonz/txshsimplelevel.h"

#include <QDir>
#include <QFontDatabase>
#include <QJsonDocument>

#include <functional>
#include <memory>
#include <stdexcept>

namespace GroundzeroAutomation {
namespace {

void require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}

QJsonObject nativeFont() {
  const QFontDatabase database;
  for (const auto& family : {"Arial", "DejaVu Sans", "Liberation Sans"}) {
    if (!database.families().contains(family)) continue;
    const auto styles = database.styles(family);
    for (const auto& style : {"Regular", "Book"})
      if (styles.contains(style))
        return {{"family", family}, {"style", style}, {"size_points", 32}};
  }
  throw std::runtime_error(
      "Native text fixtures require Arial, DejaVu Sans or Liberation Sans");
}

QJsonObject target(Context& context, Document& document) {
  const auto level =
      executeScene(
          context, "level.create",
          {{"document_id", document.id},
           {"name", QString("Text fixture %1").arg(document.levels.size())},
           {"format", "vector"}})
          .toObject();
  return {{"document_id", document.id},
          {"expected_revision", document.revisionText()},
          {"operation_id", "native-text"},
          {"level_id", level.value("level_id")},
          {"drawing_id", QJsonObject{{"number", 1}, {"suffix", ""}}},
          {"text", "OB"},
          {"font", nativeFont()},
          {"baseline", QJsonObject{{"x", 0}, {"y", 0}}},
          {"style_id", 1}};
}

TXshSimpleLevel* levelFor(Document& document, const QJsonObject& params) {
  return document.level(params.value("level_id").toString())->getSimpleLevel();
}

Error rejects(Context& context, Document& document, const QJsonObject& params,
              const QString& code) {
  auto* level         = levelFor(document, params);
  const int before    = level->getFrameCount();
  const auto revision = document.revisionText();
  const auto palette  = level->getPalette()->getStyle(1)->getMainColor();
  context.resetMutationStarted();
  try {
    executeText(context, "vector.text.create", params);
  } catch (const Error& error) {
    require(error.code == code,
            qPrintable("Wrong text error: " + error.code + " expected " + code +
                       " message " + error.message));
    require(!context.mutationStarted(),
            "Rejected text crossed the publication boundary");
    require(before == level->getFrameCount(),
            "Rejected text published a frame");
    require(revision == document.revisionText(),
            "Rejected text changed document revision");
    require(palette == level->getPalette()->getStyle(1)->getMainColor(),
            "Rejected text changed style");
    return error;
  }
  throw std::runtime_error("Invalid text unexpectedly succeeded");
}

void fontDiscovery(Context& context) {
  const auto result =
      executeText(context, "text.fonts",
                  {{"family_prefix", ""}, {"offset", 0}, {"limit", 64}})
          .toObject();
  require(result.value("scope") == "worker_host",
          "Font discovery scope differs");
  const auto fonts = result.value("families").toArray();
  require(!fonts.isEmpty() && fonts.size() <= 64,
          "Font discovery page is empty or oversized");
  QString previous;
  for (const auto& value : fonts) {
    const auto family = value.toObject().value("family").toString();
    require(previous.isEmpty() || previous < family,
            "Fonts are not sorted uniquely");
    previous = family;
  }
  const auto empty = executeText(context, "text.fonts",
                                 {{"family_prefix", "MCP-no-such-font-012345"},
                                  {"offset", 0},
                                  {"limit", 1}})
                         .toObject();
  require(empty.value("families").toArray().isEmpty(),
          "Missing prefix returned fonts");
  require(empty.value("next_offset").isNull(),
          "Empty fonts page has a next offset");
}

void inputRejections(Context& context, Document& document) {
  const auto params = target(context, document);
  auto changed      = params;
  changed.insert("text", QString(1025, 'A'));
  rejects(context, document, changed, "resource_limit");
  changed.insert("text", QString(32, '\n'));
  rejects(context, document, changed, "resource_limit");
  for (const auto& text :
       {QString(QChar(0xd800)), QString(QChar(0xdc00)), QString(QChar(0)),
        QString(QChar(0x2028)), QString("a\rb")}) {
    changed.insert("text", text);
    rejects(context, document, changed, "invalid_params");
  }
  changed.insert("text", " \t\n ");
  rejects(context, document, changed, "unsupported_outline");
  changed   = params;
  auto font = changed.value("font").toObject();
  font.insert("family", "MCP font must not silently substitute");
  changed.insert("font", font);
  rejects(context, document, changed, "font_not_found");
  font = params.value("font").toObject();
  font.insert("style", "MCP absent style");
  changed.insert("font", font);
  rejects(context, document, changed, "font_not_found");
}

void nativeRejections(Context& context, Document& document) {
  auto params = target(context, document);
  auto* level = levelFor(document, params);
  level->getPalette()->setIsLocked(true);
  rejects(context, document, params, "locked");
  level->getPalette()->setIsLocked(false);
  level->setIsReadOnly(true);
  rejects(context, document, params, "locked");
  level->setIsReadOnly(false);
  params.insert("style_id", 4095);
  rejects(context, document, params, "invalid_params");
  params.insert("style_id", 1);
  params.insert("baseline", QJsonObject{{"x", 32768}, {"y", 0}});
  rejects(context, document, params, "resource_limit");
  params.insert("baseline", QJsonObject{{"x", 0}, {"y", 0}});
  const uint unassigned[] = {0x10ffff};
  params.insert("text", QString::fromUcs4(unassigned, 1));
  rejects(context, document, params, "missing_glyph");
}

void shapingAndGeometryBounds(Context& context, Document& document) {
  const QStringList textCases{"OB",
                              "ffi",
                              QString::fromUtf8("Oé\nBΩ"),
                              QString::fromUtf8("é"),
                              "A B",
                              "A\tB",
                              QString("A") + QChar(0x200d) + "B",
                              QString(QChar(0x200e)) + "AB"};
  for (const auto& text : textCases) {
    auto params = target(context, document);
    params.insert("text", text);
    const auto result =
        executeText(context, "vector.text.create", params).toObject();
    require(!result.value("stroke_indices").toArray().isEmpty(),
            "Shaped text lost native geometry");
  }
  auto params = target(context, document);
  params.insert("text", QString(1024, 'O'));
  rejects(context, document, params, "resource_limit");
}

void classificationRejection(Context& context, Document& document) {
  const QFontDatabase database;
  if (database.families().contains("Apple Color Emoji")) {
    auto emoji = target(context, document);
    emoji.insert("font", QJsonObject{{"family", "Apple Color Emoji"},
                                     {"style", "Regular"},
                                     {"size_points", 32}});
    emoji.insert("text", QString::fromUtf8("🙂"));
    rejects(context, document, emoji, "unsupported_outline");
  }
  if (!database.families().contains("PingFang SC")) return;
  if (nativeFont().value("family") == "Arial") {
    auto fallback = target(context, document);
    fallback.insert("text", QString::fromUtf8("中"));
    rejects(context, document, fallback, "font_fallback");
  }
  auto params = target(context, document);
  params.insert("font", QJsonObject{{"family", "PingFang SC"},
                                    {"style", "Regular"},
                                    {"size_points", 32}});
  params.insert("text", QString::fromUtf8("中"));
  rejects(context, document, params, "unsupported_outline");
}

void assetAndFrameLimits(Context& context) {
  auto& document = context.addDocument(std::make_unique<ToonzScene>());
  auto params    = target(context, document);
  auto* level    = levelFor(document, params);
  for (int number = 1; number <= 4095; ++number) {
    TVectorImageP image = new TVectorImage;
    image->setPalette(level->getPalette());
    level->setFrame(TFrameId(number), image);
  }
  params.insert("drawing_id", QJsonObject{{"number", 4096}, {"suffix", ""}});
  rejects(context, document, params, "resource_limit");
  TVectorImageP image = new TVectorImage;
  image->setPalette(level->getPalette());
  level->setFrame(TFrameId(4096), image);
  params.insert("drawing_id", QJsonObject{{"number", 4097}, {"suffix", ""}});
  rejects(context, document, params, "resource_limit");
  context.removeDocument(document.id);
}

void sharedInspectionPrecedesPainting() {
  TypeToolText::TypeToolTextEntry entry;
  const auto font = nativeFont();
  entry.source    = "OB";
  entry.font = {font.value("family").toString(), font.value("style").toString(),
                "32"};
  const auto ordinary  = TypeToolText::buildOutlineLayout(entry);
  bool observed        = false;
  const auto inspected = TypeToolText::inspectOutlineLayout(
      entry, [&](const QTextDocument&) { observed = true; });
  require(observed, "Native layout inspection was not called");
  require(
      ordinary.paths == inspected.paths && ordinary.bounds == inspected.bounds,
      "Inspection changed the existing Type Tool layout");
  struct CancelInspection {};
  bool cancelled = false;
  try {
    TypeToolText::vectorizeOutlineLayout(
        inspected, 1, 1, [&](const TVectorImageP& image) {
          require(image->getRegionCount() > 0,
                  "Inspection precedes region discovery");
          for (UINT index = 0; index < image->getRegionCount(); ++index)
            require(image->getRegion(index)->getStyle() == 0,
                    "Native fill painting ran before bounded inspection");
          throw CancelInspection();
        });
  } catch (const CancelInspection&) {
    cancelled = true;
  }
  require(cancelled, "Converter ignored pre-paint inspection refusal");
}

void saveReopenAndEdit(Context& context, Document& document) {
  const auto params = target(context, document);
  context.resetMutationStarted();
  const auto result =
      executeText(context, "vector.text.create", params).toObject();
  require(context.mutationStarted(),
          "Text publication omitted its mutation marker");
  auto* level         = levelFor(document, params);
  TVectorImageP image = level->getFrame(TFrameId(1), false);
  require(image && image->getStrokeCount() > 1,
          "Text did not create editable contours");
  require(result.value("geometry_revision").isString(),
          "Geometry revision is not a string");
  require(result.value("group_index") == 0,
          "Text contours lack a flat native group");
  require(result.value("font_runs").toArray().size() > 0,
          "Text omitted resolved font evidence");
  const TFilePath path(
      QDir(context.workspace()).filePath("native-text.pli").toStdWString());
  {
    TLevelWriterP writer(path);
    writer->setPalette(level->getPalette());
    writer->getFrameWriter(TFrameId(1))->save(image);
  }
  TLevelReaderP reader(path);
  auto loaded            = reader->loadInfo();
  TVectorImageP reopened = reader->getFrameReader(TFrameId(1))->load();
  reopened->setPalette(loaded->getPalette());
  require(reopened->getStrokeCount() == image->getStrokeCount(),
          "PLI lost text contours");
  for (UINT index = 0; index < image->getStrokeCount(); ++index) {
    require(reopened->getStroke(index)->isSelfLoop(),
            "PLI text contour is not closed");
    require(reopened->getStroke(index)->getStyle() == 1,
            "PLI changed text contour style");
  }
  level->setFrame(TFrameId(1), reopened);
  auto edit = params;
  edit.insert("coordinate_space", "drawing_native");
  edit.insert("sharing", "all_exposures");
  // The outer contour of a glyph bounds its paint; which index it has
  // depends on the font's outline order, so it is the largest one.
  int outer = 0;
  for (int index = 1; index < int(reopened->getStrokeCount()); ++index) {
    const TRectD box  = reopened->getStroke(index)->getBBox();
    const TRectD best = reopened->getStroke(outer)->getBBox();
    if (box.getLx() * box.getLy() > best.getLx() * best.getLy()) outer = index;
  }
  edit.insert("edits",
              QJsonArray{QJsonObject{{"action", "delete"}, {"index", outer}}});
  const auto count = reopened->getStrokeCount();
  auto preview     = edit;
  preview.insert("dry_run", true);
  const auto plan = executeDrawing(context, "vector.edit", preview).toObject();
  require(plan.value("plan")
              .toObject()
              .value("unrequested")
              .toArray()
              .contains("painted_region_lost"),
          "Deleting a filled glyph contour did not report its paint loss");
  edit.insert("plan_digest", plan.value("plan_digest"));
  edit.insert("accept_losses",
              plan.value("plan").toObject().value("unrequested"));
  executeDrawing(context, "vector.edit", edit);
  TVectorImageP edited = level->getFrame(TFrameId(1), false);
  require(edited->getStrokeCount() == count - 1,
          "Reopened text is not editable vector geometry");
  rejects(context, document, params, "already_exists");
}

QJsonObject create(Context& context, const QJsonObject& params) {
  return executeText(context, "vector.text.create", params).toObject();
}

QJsonObject withFields(QJsonObject base, const QJsonObject& fields) {
  for (auto it = fields.begin(); it != fields.end(); ++it)
    base.insert(it.key(), it.value());
  return base;
}

QJsonObject boundsOf(const QJsonObject& result) {
  return result.value("bounds").toObject();
}

double widthOf(const QJsonObject& result) {
  const auto box = boundsOf(result);
  return box.value("x1").toDouble() - box.value("x0").toDouble();
}

double heightOf(const QJsonObject& result) {
  const auto box = boundsOf(result);
  return box.value("y1").toDouble() - box.value("y0").toDouble();
}

QStringList elementNames(const QJsonObject& result) {
  QStringList names;
  for (const auto& value : result.value("markdown_elements").toArray())
    names.append(value.toObject().value("element").toString());
  return names;
}

// Markdown goes through the application's own layout: its faces stay in the
// selected family, its structure is reported, and code and images are
// refused by name.
void markdownLayout(Context& context, Document& document) {
  auto params = target(context, document);
  params.insert("format", "markdown");
  params.insert("text",
                "# Title\n\nSome **bold** and *italic* words\n\n- one\n- two");
  const auto result = create(context, params);
  const auto names  = elementNames(result);
  for (const char* name :
       {"heading", "strong", "emphasis", "list", "list_item"})
    require(names.contains(name), "A Markdown element was not reported");
  for (const auto& value : result.value("font_runs").toArray())
    require(value.toObject().value("family") == nativeFont().value("family"),
            "A Markdown run left the selected family");
  require(result.value("format") == "markdown", "The format is not reported");

  auto plain = target(context, document);
  plain.insert("preserve_line_breaks", true);
  rejects(context, document, plain, "invalid_params");

  auto code = target(context, document);
  code.insert("format", "markdown");
  code.insert("text", "a `code` span");
  auto error = rejects(context, document, code, "font_fallback");
  require(error.details.value("reason") == "code_font",
          "A code span was not refused as code_font");
  code.insert("text", "```\ncode\n```");
  error = rejects(context, document, code, "font_fallback");
  require(error.details.value("reason") == "code_font",
          "A fenced code block was not refused as code_font");

  auto image = target(context, document);
  image.insert("format", "markdown");
  image.insert("text", "![alt](missing.png)\n\ntext");
  error = rejects(context, document, image, "unsupported_outline");
  require(error.details.value("reason") == "markdown_image",
          "A Markdown image was not refused as markdown_image");

  auto joined = target(context, document);
  joined.insert("format", "markdown");
  joined.insert("text", "one\ntwo");
  auto kept =
      create(context, withFields(joined, {{"preserve_line_breaks", true}}));
  auto merged = target(context, document);
  merged.insert("format", "markdown");
  merged.insert("text", "one\ntwo");
  merged.insert("preserve_line_breaks", false);
  const auto flowed = create(context, merged);
  require(heightOf(kept) > heightOf(flowed) * 1.5,
          "preserve_line_breaks did not keep the source line breaks");
}

// Vertical text is the formatted layout's lines rotated a quarter turn; the
// Y conversion is stated with its matrix.
void verticalAndYAxis(Context& context, Document& document) {
  auto horizontal = target(context, document);
  horizontal.insert("baseline", QJsonObject{{"x", 10}, {"y", 20}});
  horizontal.insert("text", "OB\nBO");
  const auto across = create(context, horizontal);
  const auto matrix =
      across.value("y_axis").toObject().value("matrix").toArray();
  const double scale = across.value("native_units_per_qt_pixel").toDouble();
  require(
      across.value("y_axis").toObject().value("source") == "qt_down" &&
          across.value("y_axis").toObject().value("target") == "drawing_up" &&
          matrix.size() == 6 && matrix[0].toDouble() == scale &&
          matrix[3].toDouble() == -scale && matrix[4].toDouble() == 10 &&
          matrix[5].toDouble() == 20,
      "The Y-axis conversion is not stated with its matrix");
  require(!across.contains("vertical_layout"),
          "Horizontal text reports a vertical layout");
  auto rotated = target(context, document);
  rotated.insert("baseline", QJsonObject{{"x", 10}, {"y", 20}});
  rotated.insert("text", "OB\nBO");
  rotated.insert("orientation", "vertical");
  const auto down = create(context, rotated);
  require(down.value("vertical_layout") == "rotated_lines",
          "Vertical text does not name its layout");
  require(
      std::abs(widthOf(down) - heightOf(across)) < 0.05 * heightOf(across) &&
          std::abs(heightOf(down) - widthOf(across)) < 0.05 * widthOf(across),
      "Vertical text is not the horizontal layout turned a quarter");
}

// The text appended to an existing drawing is one flat group on top that
// changes nothing else; it is regenerated only against the caller's digests.
void appendedAndRegeneratedText(Context& context, Document& document) {
  auto params      = target(context, document);
  const auto first = create(context, params);
  auto* level      = levelFor(document, params);
  const auto image = [&] {
    return TVectorImageP(level->getFrame(TFrameId(1), false));
  };
  const int before   = int(image()->getStrokeCount());
  const QString kept = vectorStrokesDigest(*image(), 0, before, 0);
  require(first.value("owned").toObject().value("first_index").isNull(),
          "A new drawing's owned result is not the whole drawing");

  auto append =
      withFields(params, {{"text", "I"},
                          {"placement", "append_group"},
                          {"operation_id", "native-text-append"},
                          {"baseline", QJsonObject{{"x", 200}, {"y", 0}}}});
  context.resetMutationStarted();
  const auto dry = create(context, withFields(append, {{"dry_run", true}}));
  require(!context.mutationStarted() && !dry.value("changed").toBool() &&
              int(image()->getStrokeCount()) == before,
          "A text dry run changed the drawing");
  const auto added = create(context, append);
  const auto owned = added.value("owned").toObject();
  require(owned.value("first_index").toInt() == before &&
              owned.value("count").toInt() == 1 &&
              !added.value("group_index").isNull() &&
              added.value("plan")
                  .toObject()
                  .value("unrequested")
                  .toArray()
                  .isEmpty() &&
              added.value("plan_digest") == dry.value("plan_digest"),
          "The appended text is not one previewed group on top");
  require(int(image()->getStrokeCount()) == before + 1 &&
              vectorStrokesDigest(*image(), 0, before, 0) == kept &&
              vectorStrokesDigest(*image(), before, 1, 0) ==
                  owned.value("content_digest").toString(),
          "Appending text changed the strokes under it");

  const auto digest = owned.value("content_digest").toString();
  const auto proof  = [&](const QString& current, const QString& generated,
                          const char* policy) {
    return QJsonObject{{"first_index", before},
                       {"count", 1},
                       {"current_content_digest", current},
                       {"generated_content_digest", generated},
                       {"modification_policy", policy}};
  };
  auto again = withFields(
      append, {{"text", "T"}, {"operation_id", "native-text-regenerate"}});
  const auto regenerated = create(
      context,
      withFields(again,
                 {{"replace", proof(digest, digest, "refuse_if_modified")}}));
  require(
      !regenerated.value("replaced_modified_content").toBool() &&
          regenerated.value("owned").toObject().value("first_index").toInt() ==
              before &&
          vectorStrokesDigest(*image(), 0, before, 0) == kept,
      "Regenerating an unmodified group failed or touched the art under it");

  const QString current =
      regenerated.value("owned").toObject().value("content_digest").toString();
  image()->getStroke(before)->setOpacity(0.5);
  const QString modified = vectorStrokesDigest(*image(), before, 1, 0);
  again.insert("operation_id", "native-text-stale");
  auto stale = rejects(
      context, document,
      withFields(again,
                 {{"replace", proof(current, current, "replace_modified")}}),
      "stale_target");
  require(stale.details.value("reason") == "content_changed",
          "A stale digest is not content_changed");
  auto refused = rejects(
      context, document,
      withFields(again,
                 {{"replace", proof(modified, current, "refuse_if_modified")}}),
      "unsupported_target");
  require(refused.details.value("reason") == "modified_since_generated",
          "A modified result was replaced without saying so");
  const auto forced = create(
      context,
      withFields(again,
                 {{"replace", proof(modified, current, "replace_modified")}}));
  require(forced.value("replaced_modified_content").toBool(),
          "An explicit replacement did not report the modified content");

  auto whole = withFields(
      params,
      {{"operation_id", "native-text-whole"},
       {"text", "BO"},
       {"replace",
        QJsonObject{{"first_index", QJsonValue()},
                    {"count", QJsonValue()},
                    {"current_content_digest",
                     drawingContentDigest(TImageP(image().getPointer()))},
                    {"generated_content_digest",
                     drawingContentDigest(TImageP(image().getPointer()))},
                    {"modification_policy", "refuse_if_modified"}}}});
  const auto all = create(context, whole);
  require(all.value("changed").toBool() &&
              int(image()->getStrokeCount()) == before &&
              all.value("owned").toObject().value("first_index").isNull(),
          "Regenerating a whole drawing failed");
}

void fontCapabilities(Context& context) {
  const auto result =
      executeText(context, "text.fonts",
                  {{"family_prefix", ""}, {"offset", 0}, {"limit", 1}})
          .toObject();
  const auto capabilities = result.value("capabilities").toObject();
  const auto targets      = capabilities.value("targets").toObject();
  require(capabilities.value("type_tool_parity") == false &&
              targets.value("vector") == "outlines" &&
              targets.value("full_colour") ==
                  "separate_raster_composite_capability_not_offered" &&
              capabilities.value("vertical_layout") == "rotated_lines",
          "Text capabilities do not state what is offered");
}

}  // namespace

void runAutomationTextTests(Context& context) {
  auto& document = context.addDocument(std::make_unique<ToonzScene>());
  assetAndFrameLimits(context);
  sharedInspectionPrecedesPainting();
  fontDiscovery(context);
  inputRejections(context, document);
  nativeRejections(context, document);
  shapingAndGeometryBounds(context, document);
  classificationRejection(context, document);
  saveReopenAndEdit(context, document);
  markdownLayout(context, document);
  verticalAndYAxis(context, document);
  appendedAndRegeneratedText(context, document);
  fontCapabilities(context);
  context.removeDocument(document.id);
}

}  // namespace GroundzeroAutomation
