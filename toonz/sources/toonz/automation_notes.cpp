#include "automation_notes.h"
#include "automation_annotations.h"
#include "automation_scene_host.h"
#include "automation_scene_shared.h"

#include "toonz/levelset.h"
#include "toonz/sceneproperties.h"
#include "toonz/toonzscene.h"
#include "toonz/txshchildlevel.h"
#include "toonz/txshcolumn.h"
#include "toonz/txshnoteset.h"
#include "toonz/txsheet.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QMap>
#include <QRegularExpression>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFragment>
#include <QUuid>

#include <cmath>
#include <map>

namespace GroundzeroAutomation {

// The note handles of one document: for each sheet the handle of each note,
// in note order. A sheet whose note count differs from its handle count (it
// was changed outside the note tools) gets fresh handles.
struct NoteHandleRegistry final {
  QHash<TXsheet*, QStringList> ids;
};

namespace {

using namespace SceneShared;

constexpr double MaxNoteOffset = 1e6;
constexpr int MaxPageBytes     = 700000;

[[noreturn]] void invalid(const QString& message, const QString& reason,
                          QJsonObject details = {}) {
  details.insert("reason", reason);
  throw Error("invalid_params", message, details);
}

// A document that refuses every resource the rich-text engine asks for
// (probe P-15), with a fixed default font so the HTML a note gets does not
// depend on the machine's interface font (probe P-16).
class ResourceFreeDocument final : public QTextDocument {
public:
  ResourceFreeDocument() {
    setUndoRedoEnabled(false);
    setDefaultFont(QFont("Sans Serif", 10));
  }

protected:
  QVariant loadResource(int, const QUrl&) override { return QVariant(); }
};

bool forbiddenPoint(uint point) {
  if (point < 0x20) return point != '\n' && point != '\t';
  return (point >= 0x7F && point <= 0x9F) || point == 0x2028 ||
         point == 0x2029 || point == 0xFFFC;
}

void requireNoteText(const QString& text, int maxChars, const QString& field) {
  const QVector<uint> points = text.toUcs4();
  if (points.size() > maxChars)
    invalid(field + " is too long.", "text_length",
            {{"field", field}, {"limit", maxChars}});
  for (uint point : points)
    if (forbiddenPoint(point))
      invalid(field +
                  " may hold only text, LF and TAB: no other control "
                  "character, line or paragraph separator.",
              "control_character", {{"field", field}});
}

QString finishedHtml(const QTextDocument& document) {
  const QString html = document.toHtml();
  const int bytes    = html.toUtf8().size();
  if (bytes > MaxNoteHtmlBytes)
    throw Error("resource_limit", "The note's HTML would exceed 64 KiB.",
                {{"html_bytes", bytes}, {"limit", MaxNoteHtmlBytes}});
  return html;
}

QTextCharFormat formatOf(const NoteRun& run) {
  QTextCharFormat format;
  if (run.bold) format.setFontWeight(QFont::Bold);
  if (run.italic) format.setFontItalic(true);
  if (run.underline) format.setFontUnderline(true);
  if (run.hasColor) format.setForeground(run.color);
  if (run.pointSize > 0) format.setFontPointSize(run.pointSize);
  return format;
}

// What the worker's own HTML looks like once parsed: the body's character
// format and the properties of a plain paragraph. A note is inside the run
// model when its formats differ from these only in what a run says.
struct Reference final {
  QTextCharFormat body;
  QMap<int, QVariant> block;
};

Reference referenceFor(const QString& html) {
  static const QRegularExpression bodyTag("<body\\b[^>]*>",
                                          QRegularExpression::
                                              CaseInsensitiveOption);
  ResourceFreeDocument canonical;
  QTextCursor(&canonical).insertText("x");
  ResourceFreeDocument parsed;
  parsed.setHtml(canonical.toHtml());
  Reference reference;
  reference.block = parsed.begin().blockFormat().properties();
  const QRegularExpressionMatch match = bodyTag.match(html);
  if (!match.hasMatch()) return reference;
  ResourceFreeDocument body;
  body.setHtml("<html>" + match.captured(0) + "<p>x</p></body></html>");
  const QTextBlock first = body.begin();
  if (first.isValid() && !first.begin().atEnd())
    reference.body = first.begin().fragment().charFormat();
  return reference;
}

bool insideRunModel(const QTextCharFormat& format,
                    const QTextCharFormat& body) {
  static const int runKeys[] = {QTextFormat::FontWeight,
                                QTextFormat::FontItalic,
                                QTextFormat::FontUnderline,
                                QTextFormat::TextUnderlineStyle,
                                QTextFormat::ForegroundBrush,
                                QTextFormat::FontPointSize};
  QMap<int, QVariant> own  = format.properties();
  QMap<int, QVariant> base = body.properties();
  for (int key : runKeys) {
    own.remove(key);
    base.remove(key);
  }
  if (own != base) return false;
  const int weight = format.fontWeight();
  if (weight != QFont::Normal && weight != QFont::Bold) return false;
  const auto underline = format.underlineStyle();
  return underline == QTextCharFormat::NoUnderline ||
         underline == QTextCharFormat::SingleUnderline;
}

// The run a fragment's format says; false when the point size is not one
// the model holds.
bool runOf(const QTextCharFormat& format, const QTextCharFormat& body,
           NoteRun& run) {
  run.bold      = format.fontWeight() == QFont::Bold;
  run.italic    = format.fontItalic();
  run.underline = format.fontUnderline();
  run.hasColor  = format.foreground().style() == Qt::SolidPattern &&
                 format.foreground() != body.foreground();
  if (run.hasColor) run.color = format.foreground().color();
  run.pointSize = 0;
  if (!format.hasProperty(QTextFormat::FontPointSize)) return true;
  const double size = format.fontPointSize();
  if (body.hasProperty(QTextFormat::FontPointSize) &&
      body.fontPointSize() == size)
    return true;
  const int whole = int(std::lround(size));
  if (whole < 6 || whole > 72 || std::abs(size - whole) > 1e-6) return false;
  run.pointSize = whole;
  return true;
}

QString readableText(QString text) {
  text.replace(QChar(0x2028), QLatin1Char('\n'));
  text.remove(QChar(0xFFFC));
  return text;
}

void appendRun(NoteText& text, const NoteRun& run) {
  if (!text.runs.empty() && text.runs.back().sameFormat(run))
    text.runs.back().text += run.text;
  else
    text.runs.push_back(run);
}

bool withinRunLimits(const NoteText& text) {
  if (text.runs.empty() || text.runs.size() > size_t(MaxNoteRuns))
    return false;
  int total = 0;
  for (const NoteRun& run : text.runs) {
    const int chars = run.text.toUcs4().size();
    if (chars > MaxNoteChars) return false;
    total += chars;
  }
  return total <= MaxNoteRichChars;
}

QString sha256Hex(const QString& html) {
  return QString::fromLatin1(
      QCryptographicHash::hash(html.toUtf8(), QCryptographicHash::Sha256)
          .toHex());
}

QJsonObject colorJson(const QColor& color) {
  return {{"r", color.red()}, {"g", color.green()}, {"b", color.blue()}};
}

QJsonValue richJson(const NoteText& text) {
  if (!text.rich) return QJsonValue();
  QJsonArray runs;
  for (const NoteRun& run : text.runs) {
    QJsonObject item{{"text", run.text}};
    if (run.bold) item.insert("bold", true);
    if (run.italic) item.insert("italic", true);
    if (run.underline) item.insert("underline", true);
    if (run.hasColor) item.insert("color", colorJson(run.color));
    if (run.pointSize > 0) item.insert("point_size", run.pointSize);
    runs.append(item);
  }
  return runs;
}

// ------------------------------------------------------------ handles

QString newNoteId() {
  return "note_" + QUuid::createUuid().toString(QUuid::WithoutBraces);
}

QStringList& noteIds(Document& document, TXsheet* sheet) {
  if (!document.noteHandles)
    document.noteHandles = std::make_shared<NoteHandleRegistry>();
  QStringList& ids  = document.noteHandles->ids[sheet];
  const int count   = sheet->getNotes()->getCount();
  if (ids.size() != count) {
    ids.clear();
    for (int index = 0; index < count; ++index) ids << newNoteId();
  }
  return ids;
}

int noteIndex(Document& document, TXsheet* sheet, const QString& id) {
  const int index = noteIds(document, sheet).indexOf(id);
  if (index < 0)
    throw Error("invalid_handle",
                "The note handle is unknown, deleted, or belongs to another "
                "sheet.",
                {{"note_id", id}});
  return index;
}

void requireRevision(Document& document, const QJsonObject& params) {
  if (requiredString(params, "expected_revision") != document.revisionText())
    throw Error(
        "stale_revision", "Refresh scene.summary before continuing.",
        {{"document_id", document.id}, {"revision", document.revisionText()}});
}

}  // namespace

bool NoteRun::sameFormat(const NoteRun& other) const {
  return bold == other.bold && italic == other.italic &&
         underline == other.underline && hasColor == other.hasColor &&
         (!hasColor || color == other.color) && pointSize == other.pointSize;
}

QString noteHtmlFromPlain(const QString& text) {
  requireNoteText(text, MaxNoteChars, "text");
  ResourceFreeDocument document;
  QTextCursor(&document).insertText(text);
  return finishedHtml(document);
}

QString noteHtmlFromRuns(const std::vector<NoteRun>& runs) {
  int total = 0;
  for (const NoteRun& run : runs) {
    requireNoteText(run.text, MaxNoteChars, "runs[].text");
    total += run.text.toUcs4().size();
  }
  if (total > MaxNoteRichChars)
    invalid("A note's runs hold at most 16384 characters together.",
            "text_length", {{"limit", MaxNoteRichChars}});
  ResourceFreeDocument document;
  QTextCursor cursor(&document);
  for (const NoteRun& run : runs) cursor.insertText(run.text, formatOf(run));
  return finishedHtml(document);
}

NoteText readNoteHtml(const QString& html) {
  ResourceFreeDocument document;
  document.setHtml(html);
  const Reference reference = referenceFor(html);
  NoteText text;
  bool model = document.rootFrame()->childFrames().isEmpty();
  QStringList lines;
  bool first = true;
  for (QTextBlock block = document.begin(); block.isValid();
       block = block.next()) {
    lines << readableText(block.text());
    model = model && !block.textList() &&
            block.blockFormat().properties() == reference.block;
    if (!first && !text.runs.empty()) text.runs.back().text += '\n';
    for (auto at = block.begin(); !at.atEnd(); ++at) {
      const QTextFragment fragment = at.fragment();
      NoteRun run;
      model = model && insideRunModel(fragment.charFormat(), reference.body) &&
              !fragment.text().contains(QChar(0xFFFC)) &&
              runOf(fragment.charFormat(), reference.body, run);
      run.text = readableText(fragment.text());
      appendRun(text, run);
    }
    first = false;
  }
  text.plain = lines.join('\n');
  text.rich  = model && withinRunLimits(text);
  if (!text.rich) text.runs.clear();
  return text;
}

QString noteProblem(int colorIndex, int row, int column, const QString& html) {
  if (colorIndex < 0 || colorIndex >= NoteColorCount) return "color_index";
  if (row < 0 || row > MaxNoteRow) return "row";
  if (column < 0 || column > MaxNoteColumn) return "column";
  const int bytes = html.toUtf8().size();
  if (bytes > MaxNoteHtmlBytes) return "html_size";
  if (bytes > MaxNoteRichChars &&
      readNoteHtml(html).plain.toUcs4().size() > MaxNoteRichChars)
    return "text_length";
  return QString();
}

void validateAutomationNotes(ToonzScene& scene) {
  if (scene.getProperties()->getNoteColors().size() != NoteColorCount)
    invalid("The scene must list exactly seven note colors.", "note_colors");
  const TXshNoteSet* notes = scene.getXsheet()->getNotes();
  if (notes->getCount() > MaxNotesPerSheet)
    throw Error("scene_limit", "A sheet holds at most 256 notes.");
  for (int index = 0; index < notes->getCount(); ++index) {
    const TXshNoteSet::Note& note = notes->m_notes.at(index);
    QString problem = noteProblem(note.m_colorIndex, note.m_row, note.m_col,
                                  note.m_text);
    if (problem.isEmpty() &&
        (!std::isfinite(note.m_pos.x) || !std::isfinite(note.m_pos.y) ||
         std::abs(note.m_pos.x) > MaxNoteOffset ||
         std::abs(note.m_pos.y) > MaxNoteOffset))
      problem = "offset";
    if (!problem.isEmpty())
      invalid("A note is outside the notes profile.", problem,
              {{"note_index", index}});
  }
}

namespace {

// ------------------------------------------------------------ records

QJsonObject noteRecord(Document& document, TXsheet* sheet, int index) {
  const TXshNoteSet* notes      = sheet->getNotes();
  const TXshNoteSet::Note& note = notes->m_notes.at(index);
  const QString problem =
      noteProblem(note.m_colorIndex, note.m_row, note.m_col, note.m_text);
  if (!problem.isEmpty())
    throw Error("unsupported_content",
                "A note is outside the notes profile (color 0 to 6, row, "
                "column, 64 KiB of HTML).",
                {{"note_index", index}, {"reason", problem}});
  const NoteText text = readNoteHtml(note.m_text);
  const TPixel32 shade =
      document.scene->getProperties()->getNoteColor(note.m_colorIndex);
  TXshColumn* column = note.m_col < sheet->getColumnCount()
                           ? sheet->getColumn(note.m_col)
                           : nullptr;
  return {{"note_id", noteIds(document, sheet).at(index)},
          {"index", index},
          {"color_index", note.m_colorIndex},
          {"color", QJsonObject{{"r", shade.r}, {"g", shade.g}, {"b", shade.b}}},
          {"anchor",
           QJsonObject{
               {"row", note.m_row},
               {"column_position", note.m_col},
               {"column_id",
                column ? QJsonValue(document.idForColumn(column))
                       : QJsonValue()},
               {"offset", QJsonObject{{"x", note.m_pos.x}, {"y", note.m_pos.y}}}}},
          {"plain_text", text.plain},
          {"rich", richJson(text)},
          {"html_bytes", int(note.m_text.toUtf8().size())},
          {"html_sha256", sha256Hex(note.m_text)}};
}

QJsonValue listNotes(Context& context, const QJsonObject& params) {
  Document& document = getDocument(context, params);
  requireRevision(document, params);
  TXsheet* sheet     = document.scene->getXsheet();
  const int total    = sheet->getNotes()->getCount();
  const int offset   = integerParam(params, "offset", 0, 255, 0);
  const int limit    = integerParam(params, "limit", 1, MaxNotesPerSheet, 64);
  if (offset > total)
    throw Error("invalid_params", "offset lies past the last note.",
                {{"reason", "offset"}, {"total", total}});
  QJsonArray page;
  int next = offset;
  qint64 bytes = 0;
  for (; next < total && page.size() < limit; ++next) {
    const QJsonObject record = noteRecord(document, sheet, next);
    bytes += QJsonDocument(record).toJson(QJsonDocument::Compact).size();
    if (bytes > MaxPageBytes && !page.isEmpty()) break;
    page.append(record);
  }
  QJsonArray colors;
  for (const TPixel32& shade : document.scene->getProperties()->getNoteColors())
    colors.append(QJsonObject{{"r", shade.r}, {"g", shade.g}, {"b", shade.b}});
  return QJsonObject{{"document_id", document.id},
                     {"revision", document.revisionText()},
                     {"notes", page},
                     {"note_colors", colors},
                     {"total", total},
                     {"next_offset",
                      next < total ? QJsonValue(next) : QJsonValue()}};
}

// -------------------------------------------------------------- inputs

struct Placement final {
  int row    = 0;
  int column = 0;
  TPointD offset{5, 5};
};

int columnPosition(Document& document, TXsheet* sheet,
                   const QJsonObject& column) {
  if (column.value("kind").toString() == "position")
    return column.value("index").toInt();
  TXshColumn* target = document.column(column.value("column_id").toString());
  for (int index = 0; index < sheet->getColumnCount(); ++index)
    if (sheet->getColumn(index) == target) return index;
  throw Error("invalid_handle", "The column is not in this sheet.",
              {{"reason", "not_in_sheet"}});
}

Placement readPlacement(Document& document, TXsheet* sheet,
                        const QJsonObject& anchor, Placement placement) {
  placement.row    = anchor.value("row").toInt();
  placement.column = columnPosition(document, sheet,
                                    anchor.value("column").toObject());
  if (anchor.contains("offset")) {
    const QJsonObject offset = anchor.value("offset").toObject();
    placement.offset = TPointD(offset.value("x").toDouble(),
                               offset.value("y").toDouble());
  }
  return placement;
}

NoteRun readRun(const QJsonObject& item) {
  NoteRun run;
  run.text      = item.value("text").toString();
  run.bold      = item.value("bold").toBool();
  run.italic    = item.value("italic").toBool();
  run.underline = item.value("underline").toBool();
  run.pointSize = item.value("point_size").toInt(0);
  if (item.contains("color")) {
    const QJsonObject color = item.value("color").toObject();
    run.hasColor            = true;
    run.color = QColor(color.value("r").toInt(), color.value("g").toInt(),
                       color.value("b").toInt());
  }
  return run;
}

QString contentHtml(const QJsonObject& content) {
  if (content.value("kind").toString() == "plain")
    return noteHtmlFromPlain(content.value("text").toString());
  std::vector<NoteRun> runs;
  for (const QJsonValue& item : content.value("runs").toArray())
    runs.push_back(readRun(item.toObject()));
  return noteHtmlFromRuns(runs);
}

void requireNoteRoom(TXsheet* sheet) {
  if (sheet->getNotes()->getCount() >= MaxNotesPerSheet)
    throw Error("resource_limit", "A sheet holds at most 256 notes.",
                {{"limit", MaxNotesPerSheet}});
}

void writeNote(TXshNoteSet* notes, int index, const TXshNoteSet::Note& note) {
  notes->setNoteColorIndex(index, note.m_colorIndex);
  notes->setNoteHtmlText(index, note.m_text);
  notes->setNoteRow(index, note.m_row);
  notes->setNoteCol(index, note.m_col);
  notes->setNotePos(index, note.m_pos);
}

bool sameNote(const TXshNoteSet::Note& left, const TXshNoteSet::Note& right) {
  return left.m_colorIndex == right.m_colorIndex && left.m_text == right.m_text &&
         left.m_row == right.m_row && left.m_col == right.m_col &&
         left.m_pos == right.m_pos;
}

QJsonObject noteResult(Document& document, TXsheet* sheet, int index) {
  return {{"note", noteRecord(document, sheet, index)}};
}

QJsonValue createNote(Context& context, const QJsonObject& params) {
  Document& document = getDocument(context, params);
  TXsheet* sheet     = document.scene->getXsheet();
  requireNoteRoom(sheet);
  TXshNoteSet::Note note;
  const Placement placement = readPlacement(
      document, sheet, params.value("anchor").toObject(), Placement());
  note.m_row        = placement.row;
  note.m_col        = placement.column;
  note.m_pos        = placement.offset;
  note.m_colorIndex = params.value("color_index").toInt();
  note.m_text       = contentHtml(params.value("content").toObject());
  QStringList& ids  = noteIds(document, sheet);
  context.markMutationStarted();
  const int index = sheet->getNotes()->addNote(note);
  ids << newNoteId();
  return noteResult(document, sheet, index);
}

QJsonValue updateNote(Context& context, const QJsonObject& params) {
  Document& document = getDocument(context, params);
  TXsheet* sheet     = document.scene->getXsheet();
  if (!params.contains("anchor") && !params.contains("color_index") &&
      !params.contains("content"))
    invalid("Give at least one of anchor, color_index or content.",
            "nothing_to_change");
  const int index = noteIndex(document, sheet, requiredString(params, "note_id"));
  TXshNoteSet* notes = sheet->getNotes();
  const TXshNoteSet::Note current = notes->m_notes.at(index);
  TXshNoteSet::Note next          = current;
  if (params.contains("anchor")) {
    Placement placement;
    placement.offset = current.m_pos;
    placement = readPlacement(document, sheet, params.value("anchor").toObject(),
                              placement);
    next.m_row = placement.row;
    next.m_col = placement.column;
    next.m_pos = placement.offset;
  }
  if (params.contains("color_index"))
    next.m_colorIndex = params.value("color_index").toInt();
  if (params.contains("content"))
    next.m_text = contentHtml(params.value("content").toObject());
  if (!sameNote(current, next)) {
    context.markMutationStarted();
    writeNote(notes, index, next);
  }
  return noteResult(document, sheet, index);
}

QJsonValue deleteNote(Context& context, const QJsonObject& params) {
  Document& document = getDocument(context, params);
  TXsheet* sheet     = document.scene->getXsheet();
  const QString id   = requiredString(params, "note_id");
  const int index    = noteIndex(document, sheet, id);
  context.markMutationStarted();
  noteIds(document, sheet).removeAt(index);
  sheet->getNotes()->removeNote(index);
  return QJsonObject{{"removed_note_id", id}};
}

// -------------------------------------------------------------- schemas

QJsonObject offsetSchema() {
  return annotationObject({{"x", numberSchema(0, 200)},
                           {"y", numberSchema(0, 200)}},
                          {"x", "y"});
}

QJsonObject anchorSchema() {
  const QJsonObject byColumn = annotationObject(
      {{"kind", QJsonObject{{"const", "column"}}},
       {"column_id", annotationId()}},
      {"kind", "column_id"});
  const QJsonObject byPosition = annotationObject(
      {{"kind", QJsonObject{{"const", "position"}}},
       {"index", integerSchema(0, MaxNoteColumn)}},
      {"kind", "index"});
  return annotationObject(
      {{"row", integerSchema(0, MaxNoteRow)},
       {"column", QJsonObject{{"oneOf", QJsonArray{byColumn, byPosition}}}},
       {"offset", offsetSchema()}},
      {"row", "column"});
}

QJsonObject runSchema() {
  return annotationObject(
      {{"text", annotationText(1, MaxNoteChars)},
       {"bold", QJsonObject{{"type", "boolean"}}},
       {"italic", QJsonObject{{"type", "boolean"}}},
       {"underline", QJsonObject{{"type", "boolean"}}},
       {"color", annotationColor()},
       {"point_size", integerSchema(6, 72)}},
      {"text"});
}

QJsonObject contentSchema() {
  const QJsonObject plain = annotationObject(
      {{"kind", QJsonObject{{"const", "plain"}}},
       {"text", annotationText(0, MaxNoteChars)}},
      {"kind", "text"});
  const QJsonObject rich = annotationObject(
      {{"kind", QJsonObject{{"const", "rich"}}},
       {"runs", QJsonObject{{"type", "array"},
                            {"items", runSchema()},
                            {"minItems", 1},
                            {"maxItems", MaxNoteRuns}}}},
      {"kind", "runs"});
  return {{"oneOf", QJsonArray{plain, rich}}};
}

}  // namespace

QJsonArray noteOperations() {
  const QJsonObject noteId = annotationId();
  return {
      annotationTool("note.list",
                     "List the sticky notes of a sheet with their anchors, "
                     "colors, plain text and typed runs.",
                     {{"offset", integerSchema(0, 255)},
                      {"limit", integerSchema(1, MaxNotesPerSheet)}},
                     {}, false),
      annotationTool("note.create",
                     "Add a sticky note at a row and column with a color and "
                     "plain or typed rich text.",
                     {{"anchor", anchorSchema()},
                      {"color_index", integerSchema(0, NoteColorCount - 1)},
                      {"content", contentSchema()}},
                     {"anchor", "color_index", "content"}, true),
      annotationTool("note.update",
                     "Move a note, change its color or replace its text.",
                     {{"note_id", noteId},
                      {"anchor", anchorSchema()},
                      {"color_index", integerSchema(0, NoteColorCount - 1)},
                      {"content", contentSchema()}},
                     {"note_id"}, true),
      annotationTool("note.delete",
                     "Remove a sticky note; the other notes keep their "
                     "handles.",
                     {{"note_id", noteId}}, {"note_id"}, true)};
}

QJsonValue executeNote(Context& context, const QString& method,
                       const QJsonObject& params) {
  static const std::map<QString, QJsonValue (*)(Context&, const QJsonObject&)>
      handlers{{"note.list", listNotes},
               {"note.create", createNote},
               {"note.update", updateNote},
               {"note.delete", deleteNote}};
  const auto found = handlers.find(method);
  if (found == handlers.end())
    throw Error("unknown_method", "Unknown detached note operation.");
  return found->second(context, params);
}

// ------------------------------------------------------------- following

struct NoteFollow::Remembered {
  TXsheetP sheet;
  std::vector<TXshColumnP> columns;
};

namespace {

// The top sheet and each sub-xsheet's sheet, each once.
std::vector<TXsheet*> sheetsOf(ToonzScene& scene) {
  std::vector<TXsheet*> sheets{scene.getTopXsheet()};
  const TLevelSet* cast = scene.getLevelSet();
  for (int index = 0; index < cast->getLevelCount(); ++index) {
    TXshChildLevel* child = cast->getLevel(index)->getChildLevel();
    TXsheet* sheet        = child ? child->getXsheet() : nullptr;
    if (sheet && std::find(sheets.begin(), sheets.end(), sheet) == sheets.end())
      sheets.push_back(sheet);
  }
  return sheets;
}

}  // namespace

NoteFollow::NoteFollow(Context& context, const QJsonObject& descriptor,
                       const QJsonObject& params) {
  const bool readOnly =
      descriptor.value("annotations").toObject().value("readOnlyHint").toBool();
  const QString documentId = params.value("document_id").toString();
  m_applied                = true;
  if (readOnly || documentId.isEmpty()) return;
  Document* document = nullptr;
  try {
    document = &context.document(documentId);
  } catch (const Error&) {
    return;
  }
  if (!document->scene || document->readOnly) return;
  for (TXsheet* sheet : sheetsOf(*document->scene)) {
    if (sheet->getNotes()->getCount() == 0) continue;
    Remembered kept;
    kept.sheet = sheet;
    for (int index = 0; index < sheet->getColumnCount(); ++index)
      kept.columns.push_back(TXshColumnP(sheet->getColumn(index)));
    m_sheets.push_back(std::move(kept));
    m_applied = false;
  }
}

NoteFollow::~NoteFollow() {
  try {
    apply();
  } catch (...) {  // the notes keep their positions; nothing to report
  }
}

int NoteFollow::apply() {
  if (m_applied) return m_moved;
  m_applied = true;
  for (const Remembered& kept : m_sheets) {
    TXsheet& sheet = *kept.sheet;
    std::map<TXshColumn*, int> now;
    for (int index = 0; index < sheet.getColumnCount(); ++index)
      if (TXshColumn* column = sheet.getColumn(index)) now[column] = index;
    TXshNoteSet* notes = sheet.getNotes();
    for (TXshNoteSet::Note& note : notes->m_notes) {
      if (note.m_col < 0 || note.m_col >= int(kept.columns.size())) continue;
      TXshColumn* column = kept.columns[note.m_col].getPointer();
      if (!column) continue;
      const auto found = now.find(column);
      if (found == now.end()) {
        ++m_moved;
      } else if (found->second != note.m_col) {
        note.m_col = found->second;
        ++m_moved;
      }
    }
  }
  return m_moved;
}

void NoteFollow::report(QJsonValue& result) {
  const int moved = apply();
  if (!result.isObject()) return;
  QJsonObject object = result.toObject();
  if (!object.contains("notes_reanchored")) return;
  object.insert("notes_reanchored", moved);
  result = object;
}

}  // namespace GroundzeroAutomation
